// Reads one instrument (preset) of a SoundFont 2 file as sampler sounds. Header-only, no ImGui (tested on its own).
//
//   sf2r::list(path, presets, err)            the presets of the file (name, bank, program)
//   sf2r::extract(path, index, dir, stem, out, err)
//        writes the sounds of preset `index` as 16 bit .wav files into `dir` (one for each sample the preset uses, stereo when
//        the soundfont has a left / right pair) and fills `out` with what the sampler needs: the zones and the envelope.
//
// Memory: the headers (a few MB at most) are read, the sample data is read one sample at a time (at most 120 s of it), never the whole file.
// .sf3 (Ogg Vorbis compressed samples) is read too: each compressed sample is decoded when a sound needs it (stb_vorbis).
// Not supported: ROM samples, modulators, preset level generators other than the key and velocity ranges.
#pragma once

#include "samplefolder.h"

#define STB_VORBIS_HEADER_ONLY                          // (declarations only: the decoder is built as its own library)
#include "stb_vorbis.c"
#undef STB_VORBIS_HEADER_ONLY

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace sf2r {

struct Preset { std::string name;  int bank = 0, program = 0, index = 0; };

struct OutZone {
    std::string file;                                   // in the samples folder
    int   root = 60;  float fine = 0.0f;                // as the sampler has them
    bool  loop = false;  float loop_start = 0.0f, loop_end = 0.0f;       // seconds in the file
    float gain = 1.0f;
    float scale = 100.0f;                               // cents per key (scaleTuning)
    int   lo = 0, hi = 127, vlo = 1, vhi = 127;
};

struct Result {
    std::vector<OutZone> zones;
    bool  gaps = false;                                 // key ranges had to be left out (the sounds that are left should share the keyboard again)
    int   found = 0;                                    // zones in the preset (more than kept when the sampler's limit cut it)
    float attack = 0.005f, decay = 0.3f, sustain = 1.0f, release = 0.25f;
    float cutoff = 20000.0f, reso = 0.0f, fenv = 0.0f, fdec = 0.5f, penv = 0.0f, pdec = 0.1f;
    std::string name;
    std::string report;                                 // a text for bug reports: what the file said about each sound and what the sampler got
};

namespace detail {

inline uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
inline int      le16(const uint8_t* p) { return p[0] | (p[1] << 8); }
inline int      s16(const uint8_t* p)  { return (int16_t)(p[0] | (p[1] << 8)); }
inline std::string cstr(const uint8_t* p, size_t n) { size_t k = 0;  while (k < n && p[k]) ++k;  return std::string((const char*)p, k); }

struct Gen { int op, amt; };
struct Hdr { std::string name;  int a, b, c, d;  int bag; };                    // phdr / inst: bag index
struct Smp { std::string name;  uint32_t start, end, sloop, eloop, rate;  int key, corr, link, type; };

struct Bank {
    std::vector<uint8_t> phdr, pbag, pgen, inst, ibag, igen, shdr;
    long long smpl_off = -1;  uint32_t smpl_bytes = 0;
    int major = 2;
};

inline bool read_bank(const std::string& path, Bank& b, std::string& err) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { err = "Could not open the file";  return false; }
    struct Close { FILE* f; ~Close() { std::fclose(f); } } closer{ f };
    uint8_t h[12];
    if (std::fread(h, 1, 12, f) != 12 || std::memcmp(h, "RIFF", 4) || std::memcmp(h + 8, "sfbk", 4)) { err = "This is not a SoundFont (.sf2) file";  return false; }
    long long pos = 12;
    for (;;) {
        uint8_t c[8];
        if (fseeko(f, pos, SEEK_SET) || std::fread(c, 1, 8, f) != 8) break;
        const uint32_t sz = le32(c + 4);
        long long next = pos + 8 + (long long)sz + (sz & 1);
        if (!std::memcmp(c, "LIST", 4)) {
            uint8_t t[4];
            if (std::fread(t, 1, 4, f) != 4) break;
            long long q = pos + 12, endq = pos + 8 + (long long)sz;
            while (q + 8 <= endq) {
                uint8_t s[8];
                if (fseeko(f, q, SEEK_SET) || std::fread(s, 1, 8, f) != 8) break;
                const uint32_t ssz = le32(s + 4);
                std::vector<uint8_t>* dst = nullptr;
                if (!std::memcmp(t, "sdta", 4) && !std::memcmp(s, "smpl", 4)) { b.smpl_off = q + 8;  b.smpl_bytes = ssz; }
                else if (!std::memcmp(t, "sdta", 4) && !std::memcmp(s, "sm24", 4)) { /* 24 bit extension: the 16 bit part is used */ }
                else if (!std::memcmp(t, "INFO", 4) && !std::memcmp(s, "ifil", 4) && ssz >= 2) { uint8_t v[2];  if (std::fread(v, 1, 2, f) == 2) b.major = le16(v); }
                else if (!std::memcmp(t, "pdta", 4)) {
                    if (!std::memcmp(s, "phdr", 4)) dst = &b.phdr;  else if (!std::memcmp(s, "pbag", 4)) dst = &b.pbag;  else if (!std::memcmp(s, "pgen", 4)) dst = &b.pgen;
                    else if (!std::memcmp(s, "inst", 4)) dst = &b.inst;  else if (!std::memcmp(s, "ibag", 4)) dst = &b.ibag;  else if (!std::memcmp(s, "igen", 4)) dst = &b.igen;
                    else if (!std::memcmp(s, "shdr", 4)) dst = &b.shdr;
                }
                if (dst) { dst->resize(ssz);  if (ssz && std::fread(dst->data(), 1, ssz, f) != ssz) { err = "The file is cut short";  return false; } }
                q += 8 + (long long)ssz + (ssz & 1);
            }
        }
        pos = next;
    }
    if (b.smpl_off < 0 || b.phdr.size() < 76 || b.shdr.size() < 92) { err = "The SoundFont has no samples or no instruments";  return false; }
    return true;
}

inline std::vector<Hdr> headers(const std::vector<uint8_t>& v, size_t rec, size_t bag_at) {
    std::vector<Hdr> o;
    for (size_t i = 0; i + rec <= v.size(); i += rec) { Hdr h;  h.name = cstr(&v[i], 20);  h.bag = le16(&v[i + bag_at]);  h.a = rec == 38 ? le16(&v[i + 20]) : 0;  h.b = rec == 38 ? le16(&v[i + 22]) : 0;  o.push_back(h); }
    return o;
}

inline std::vector<Gen> gens(const std::vector<uint8_t>& bag, const std::vector<uint8_t>& gen, int bi) {     // the generators of bag bi
    std::vector<Gen> o;
    if ((size_t)(bi + 2) * 4 > bag.size()) return o;
    const int a = le16(&bag[(size_t)bi * 4]), b = le16(&bag[(size_t)(bi + 1) * 4]);
    for (int g = a; g < b && (size_t)(g + 1) * 4 <= gen.size(); ++g) o.push_back({ le16(&gen[(size_t)g * 4]), s16(&gen[(size_t)g * 4 + 2]) });
    return o;
}
inline int  find(const std::vector<Gen>& g, int op, int def) { for (const Gen& x : g) if (x.op == op) return x.amt;  return def; }
inline bool has(const std::vector<Gen>& g, int op) { for (const Gen& x : g) if (x.op == op) return true;  return false; }
inline int  uamt(int a) { return a & 0xffff; }

inline float tc_sec(int tc) { return (float)std::exp2((double)tc / 1200.0); }

inline bool write_wav(const std::string& path, const std::vector<int16_t>& d, int channels, int rate) {      // d interleaved
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    auto u32 = [&](uint32_t v) { const uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };  std::fwrite(b, 1, 4, f); };
    auto u16 = [&](int v) { const uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) };  std::fwrite(b, 1, 2, f); };
    const uint32_t bytes = (uint32_t)(d.size() * 2);
    std::fwrite("RIFF", 1, 4, f);  u32(36 + bytes);  std::fwrite("WAVEfmt ", 1, 8, f);  u32(16);  u16(1);  u16(channels);  u32((uint32_t)rate);  u32((uint32_t)(rate * channels * 2));  u16(channels * 2);  u16(16);
    std::fwrite("data", 1, 4, f);  u32(bytes);
    const bool ok = std::fwrite(d.data(), 2, d.size(), f) == d.size();
    return std::fclose(f) == 0 && ok;
}

}  // namespace detail

inline bool list(const std::string& path, std::vector<Preset>& out, std::string& err) {
    using namespace detail;
    Bank b;
    out.clear();
    if (!read_bank(path, b, err)) return false;
    const auto ph = headers(b.phdr, 38, 24);
    for (size_t i = 0; i + 1 < ph.size(); ++i) { Preset p;  p.name = ph[i].name;  p.program = ph[i].a;  p.bank = ph[i].b;  p.index = (int)i;  out.push_back(p); }
    if (out.empty()) { err = "The SoundFont has no instruments";  return false; }
    return true;
}

inline bool extract(const std::string& path, int index, const std::filesystem::path& dir, const std::string& stem, Result& out, int max_zones, std::string& err) {
    using namespace detail;
    out = Result{};
    Bank b;
    if (!read_bank(path, b, err)) return false;
    const auto ph = headers(b.phdr, 38, 24), ins = headers(b.inst, 22, 20);
    if (index < 0 || (size_t)index + 1 >= ph.size()) { err = "No such instrument";  return false; }
    out.name = ph[(size_t)index].name;
    std::vector<Smp> sh;
    for (size_t i = 0; i + 46 <= b.shdr.size(); i += 46) {
        const uint8_t* p = &b.shdr[i];
        Smp s;  s.name = cstr(p, 20);  s.start = le32(p + 20);  s.end = le32(p + 24);  s.sloop = le32(p + 28);  s.eloop = le32(p + 32);  s.rate = le32(p + 36);
        s.key = p[40];  s.corr = (int8_t)p[41];  s.link = le16(p + 42);  s.type = le16(p + 44);
        sh.push_back(s);
    }
    if (sh.size() > 0) sh.pop_back();                                      // EOS

    struct Z { int smp, partner; std::vector<Gen> g;  int lo, hi, vlo, vhi;  int ptune; };
    std::vector<Z> zs;
    std::vector<Gen> first_global;  bool got_global = false;
    const int pb0 = ph[(size_t)index].bag, pb1 = ph[(size_t)index + 1].bag;
    std::vector<Gen> pglobal;
    for (int pb = pb0; pb < pb1; ++pb) {
        const std::vector<Gen> pg = gens(b.pbag, b.pgen, pb);
        if (!has(pg, 41)) { if (pb == pb0) pglobal = pg;  continue; }
        const int inst = uamt(find(pg, 41, 0));
        if ((size_t)inst + 1 >= ins.size()) continue;
        auto rng = [&](const std::vector<Gen>& g, int op, int& lo, int& hi) { if (has(g, op)) { const int v = uamt(find(g, op, 0));  lo = std::max(lo, v & 255);  hi = std::min(hi, v >> 8); } };
        int plo = 0, phi = 127, pvlo = 0, pvhi = 127;
        const int ptune = 100 * (has(pg, 51) ? find(pg, 51, 0) : find(pglobal, 51, 0)) + (has(pg, 52) ? find(pg, 52, 0) : find(pglobal, 52, 0));   // the preset's own tuning adds to the instrument's
        rng(pglobal, 43, plo, phi);  rng(pglobal, 44, pvlo, pvhi);  rng(pg, 43, plo, phi);  rng(pg, 44, pvlo, pvhi);
        std::vector<Gen> iglobal;
        const int ib0 = ins[(size_t)inst].bag, ib1 = ins[(size_t)inst + 1].bag;
        for (int ib = ib0; ib < ib1; ++ib) {
            const std::vector<Gen> ig = gens(b.ibag, b.igen, ib);
            if (!has(ig, 53)) { if (ib == ib0) iglobal = ig;  continue; }
            const int sid = uamt(find(ig, 53, 0));
            if ((size_t)sid >= sh.size() || (sh[(size_t)sid].type & 0x8000)) continue;
            Z z;  z.smp = sid;  z.partner = -1;
            z.g = iglobal;                                                  // the global zone first, the zone's own generators override
            for (const Gen& x : ig) { bool done = false;  for (Gen& y : z.g) if (y.op == x.op) { y = x;  done = true; }  if (!done) z.g.push_back(x); }
            z.lo = plo;  z.hi = phi;  z.vlo = pvlo;  z.vhi = pvhi;  z.ptune = ptune;
            rng(z.g, 43, z.lo, z.hi);  rng(z.g, 44, z.vlo, z.vhi);
            if (z.lo > z.hi || z.vlo > z.vhi) continue;
            zs.push_back(z);
            if (!got_global) { first_global = z.g;  got_global = true; }
        }
    }
    if (zs.empty()) { err = "This instrument has no sounds";  return false; }

    // left / right pairs: the left zone takes the right one (same ranges, linked sample) into one stereo sound
    std::vector<bool> drop(zs.size(), false);
    for (size_t i = 0; i < zs.size(); ++i) {
        const Smp& s = sh[(size_t)zs[i].smp];
        if (drop[i] || s.type != 4) continue;
        for (size_t j = 0; j < zs.size(); ++j)
            if (j != i && !drop[j] && zs[j].smp == s.link && sh[(size_t)zs[j].smp].type == 2 && zs[j].lo == zs[i].lo && zs[j].hi == zs[i].hi && zs[j].vlo == zs[i].vlo && zs[j].vhi == zs[i].vhi) { zs[i].partner = zs[j].smp;  drop[j] = true;  break; }
    }
    std::vector<Z> keep;
    for (size_t i = 0; i < zs.size(); ++i) if (!drop[i]) keep.push_back(zs[i]);
    out.found = (int)keep.size();
    if ((int)keep.size() > max_zones) {
        // Too many. First the velocity layers go (the sounds of the same keys, the loudest layer of the group with most layers first; the layer next to it takes over its velocities),
        // so every part of the keyboard keeps a sound. Only when one layer for each key range is still too much, an even choice of the key ranges is kept.
        std::stable_sort(keep.begin(), keep.end(), [](const Z& a, const Z& b2) { return a.lo != b2.lo ? a.lo < b2.lo : a.hi != b2.hi ? a.hi < b2.hi : a.vlo < b2.vlo; });
        std::vector<std::vector<Z>> grp;
        for (const Z& z : keep) { if (grp.empty() || grp.back()[0].lo != z.lo || grp.back()[0].hi != z.hi) grp.emplace_back();  grp.back().push_back(z); }
        size_t total = keep.size();
        while ((int)total > max_zones) {
            size_t bi = 0;  for (size_t i = 1; i < grp.size(); ++i) if (grp[i].size() > grp[bi].size()) bi = i;
            if (grp[bi].size() < 2) break;
            std::vector<Z>& g2 = grp[bi];
            const size_t r = g2.size() - 1;                                  // the loudest layer goes, the one below it takes its velocities
            g2[r - 1].vhi = std::max(g2[r - 1].vhi, g2[r].vhi);
            g2.pop_back();  --total;
        }
        std::vector<Z> k2;
        if ((int)total > max_zones) {
            out.gaps = true;
            for (int i = 0; i < max_zones; ++i) k2.push_back(grp[(size_t)((double)i * grp.size() / max_zones)][0]);
        } else for (const auto& g2 : grp) for (const Z& z : g2) k2.push_back(z);
        keep.swap(k2);
    }

    // the envelope and the filter: the first zone's (the sampler has one for all the sounds)
    const std::vector<Gen>& g = first_global;
    int mp_const = 0;                                                       // cents the modulation envelope keeps on the pitch
    out.attack  = std::clamp(tc_sec(find(g, 34, -12000)), 0.0f, 10.0f);
    out.decay   = std::clamp(tc_sec(find(g, 36, -12000)), 0.001f, 20.0f);
    out.sustain = std::clamp((float)std::pow(10.0, -std::clamp(find(g, 37, 0), 0, 1440) / 200.0), 0.0f, 1.0f);
    out.release = std::clamp(tc_sec(find(g, 38, -12000)), 0.005f, 20.0f);
    const int fc = find(g, 8, 13500);
    out.cutoff = fc >= 13400 ? 20000.0f : std::clamp((float)(8.176 * std::exp2(fc / 1200.0)), 20.0f, 20000.0f);
    const float sus_env = std::clamp(1.0f - find(g, 29, 0) / 1000.0f, 0.0f, 1.0f);    // the modulation envelope's sustain level: what it keeps after its decay
    out.reso = std::clamp(find(g, 9, 0) / 300.0f, 0.0f, 1.0f);
    const int mf = find(g, 11, 0), mp = find(g, 7, 0), md = find(g, 28, -12000);
    // The sampler's envelopes start at their full amount and fall back to nothing; a soundfont's modulation envelope falls to its sustain level and stays there.
    // So the part that stays goes into the cutoff / the tuning, and only the part that falls is the sampler's envelope.
    if (mf) {
        const float oct = mf / 1200.0f;
        out.cutoff = std::clamp(out.cutoff * (float)std::exp2(oct * sus_env), 20.0f, 20000.0f);
        out.fenv = std::clamp(oct * (1.0f - sus_env), -8.0f, 8.0f);  out.fdec = std::clamp(tc_sec(md), 0.005f, 20.0f);
    } else if (mp) {
        mp_const = (int)std::lround(mp * sus_env);
        out.penv = std::clamp(mp * (1.0f - sus_env) / 100.0f, -48.0f, 48.0f);  out.pdec = std::clamp(tc_sec(md), 0.005f, 20.0f);
    }

    // the sounds
    std::map<std::pair<int, int>, std::pair<std::string, double>> made;       // (sample, partner) -> file, seconds
    std::vector<int16_t> raw;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { err = "Could not open the file";  return false; }
    struct Close { FILE* f; ~Close() { std::fclose(f); } } closer{ f };
    int fileno = 0;
    std::map<int, std::vector<int16_t>> decoded;                                         // sample index -> its decoded sound (compressed files), kept while the preset is read
    auto decode_of = [&](int si) -> const std::vector<int16_t>* {
        auto it = decoded.find(si);
        if (it != decoded.end()) return it->second.empty() ? nullptr : &it->second;
        std::vector<int16_t>& out = decoded[si];
        const Smp& sm = sh[(size_t)si];
        if (sm.end <= sm.start || (int64_t)sm.end > (int64_t)b.smpl_bytes || sm.end - sm.start > 64u * 1024 * 1024) return nullptr;
        std::vector<uint8_t> raw_ogg(sm.end - sm.start);
        if (fseeko(f, b.smpl_off + (long long)sm.start, SEEK_SET) || std::fread(raw_ogg.data(), 1, raw_ogg.size(), f) != raw_ogg.size()) return nullptr;
        int ch = 0, sr2 = 0;  short* pcm = nullptr;
        const int got = stb_vorbis_decode_memory(raw_ogg.data(), (int)raw_ogg.size(), &ch, &sr2, &pcm);
        if (got <= 0 || !pcm || ch < 1) { if (pcm) std::free(pcm);  return nullptr; }
        out.resize((size_t)got);
        for (int i = 0; i < got; ++i) out[(size_t)i] = ch == 1 ? pcm[i] : (int16_t)(((int)pcm[(size_t)i * (size_t)ch] + (int)pcm[(size_t)i * (size_t)ch + 1]) / 2);      // (the files hold mono samples; a stereo one is mixed down)
        std::free(pcm);
        return &out;
    };
    for (const Z& z : keep) {
        const Smp& s = sh[(size_t)z.smp];
        const int rate = (int)std::clamp<uint32_t>(s.rate, 400, 400000);                  // (the true rate: the pitch depends on it)
        const int64_t off_s = find(z.g, 0, 0) + 32768LL * find(z.g, 4, 0), off_e = find(z.g, 1, 0) + 32768LL * find(z.g, 12, 0);
        const int64_t off_ls = find(z.g, 2, 0) + 32768LL * find(z.g, 45, 0), off_le = find(z.g, 3, 0) + 32768LL * find(z.g, 50, 0);
        // a compressed sample (.sf3: Ogg Vorbis, its start / end are byte positions) is decoded; then it is a sample of its own that starts at 0, and its loop points count from 0
        const std::vector<int16_t>* dm = (s.type & 0x30) ? decode_of(z.smp) : nullptr;
        if ((s.type & 0x30) && !dm) continue;                                              // (a sample that can't be decoded is left out)
        const int64_t total = dm ? (int64_t)dm->size() : (int64_t)(b.smpl_bytes / 2);
        const int64_t sbase = dm ? 0 : (int64_t)s.start, send = dm ? (int64_t)dm->size() : (int64_t)s.end;
        int64_t a = std::clamp<int64_t>(sbase + off_s, 0, total), e2 = std::clamp<int64_t>(send + off_e, a, total);
        e2 = std::min<int64_t>(e2, a + 120LL * rate);
        if (e2 - a < 4) continue;
        const int64_t n = e2 - a;
        int64_t b2 = -1;
        const std::vector<int16_t>* pm = nullptr;                                          // the partner's decoded sound (compressed files)
        int64_t ptotal = total;
        if (z.partner >= 0) {
            const Smp& r = sh[(size_t)z.partner];
            pm = (r.type & 0x30) ? decode_of(z.partner) : nullptr;
            if ((r.type & 0x30) && !pm) b2 = -1;
            else { ptotal = pm ? (int64_t)pm->size() : (int64_t)(b.smpl_bytes / 2);  b2 = std::clamp<int64_t>((pm ? 0 : (int64_t)r.start) + off_s, 0, ptotal); }
        }
        auto fetch = [&](int64_t from, std::vector<int16_t>& dst, const std::vector<int16_t>* mem, int64_t tot) -> bool {
            dst.assign((size_t)n, 0);
            const int64_t can = std::min<int64_t>(n, tot - from);
            if (mem) { if (can > 0) std::copy(mem->begin() + from, mem->begin() + from + can, dst.begin());  return true; }
            if (fseeko(f, b.smpl_off + from * 2, SEEK_SET)) return false;
            return can <= 0 || std::fread(dst.data(), 2, (size_t)can, f) == (size_t)can;
        };
        OutZone o;
        const auto key = std::make_pair(z.smp, z.partner);
        double secs = (double)n / rate;
        auto it = made.find(key);
        if (it == made.end()) {
            std::vector<int16_t> L, R;
            if (!fetch(a, L, dm, total)) { err = "The file is cut short";  return false; }
            std::string fn;
            {
                std::string nm = stem;  for (char& c : nm) if (c == '/' || c == '\\' || c == ':') c = '_';
                char t[24];  std::snprintf(t, sizeof t, " %d.wav", ++fileno);
                fn = smpdir::free_name(dir, nm + t);
            }
            bool ok;
            if (b2 >= 0 && fetch(b2, R, pm, ptotal)) {
                raw.resize((size_t)n * 2);
                for (int64_t i = 0; i < n; ++i) { raw[(size_t)(2 * i)] = L[(size_t)i];  raw[(size_t)(2 * i + 1)] = R[(size_t)i]; }
                ok = write_wav((dir / fn).string(), raw, 2, rate);
            } else ok = write_wav((dir / fn).string(), L, 1, rate);
            if (!ok) { err = "Could not write " + (dir / fn).string();  return false; }
            it = made.emplace(key, std::make_pair(fn, secs)).first;
        }
        o.file = it->second.first;
        // tuning: the sampler's root is a key plus up to +-100 cents
        int root = find(z.g, 58, -1);  if (root < 0 || root > 127) root = (s.key >= 0 && s.key <= 127) ? s.key : 60;
        const int t = s.corr + find(z.g, 52, 0) + 100 * find(z.g, 51, 0) + z.ptune + mp_const;          // cents the sound is raised at its root key
        const int sc = std::clamp(find(z.g, 56, 100), 0, 400);                       // scaleTuning: cents per key
        const int ks = sc >= 1 ? (int)std::lround((double)t / sc) : 0;                // whole keys of the tuning go into the root key, so the fine tune stays small
        o.root = std::clamp(root - ks, 0, 127);  o.fine = (float)std::clamp(t - ks * sc, -100, 100);
        const int mode = find(z.g, 54, 0) & 3;
        if (mode == 1 || mode == 3) {
            const int64_t ls = (int64_t)s.sloop + off_ls - a, le = (int64_t)s.eloop + off_le - a;
            if (le > ls + 1 && ls >= 0 && le <= n) { o.loop = true;  o.loop_start = (float)((double)ls / rate);  o.loop_end = (float)((double)le / rate); }
        }
        const int att = std::clamp(find(z.g, 48, 0), 0, 1440);
        o.gain = std::clamp((float)std::pow(10.0, -att / 200.0), 0.05f, 4.0f);
        o.scale = (float)sc;
        o.lo = z.lo;  o.hi = z.hi;  o.vlo = std::max(1, z.vlo);  o.vhi = std::max(o.vlo, z.vhi);
        out.zones.push_back(o);
        {
            static const struct { int op; const char* n; } nm[] = { {0,"startOfs"},{1,"endOfs"},{2,"startLoopOfs"},{3,"endLoopOfs"},{5,"modLfoToPitch"},{6,"vibLfoToPitch"},{7,"modEnvToPitch"},{8,"filterFc"},{9,"filterQ"},{11,"modEnvToFc"},{28,"modEnvDecay"},{29,"modEnvSustain"},{34,"volAttack"},{36,"volDecay"},{37,"volSustain"},{38,"volRelease"},{45,"startLoopCoarse"},{46,"keynum"},{47,"velocity"},{48,"attenuation"},{50,"endLoopCoarse"},{51,"coarseTune"},{52,"fineTune"},{54,"sampleModes"},{56,"scaleTuning"},{58,"rootKey"} };
            char l[400];
            std::snprintf(l, sizeof l, "zone %d: sample '%s' rate %u, original key %d, correction %d, type %d%s\n   keys %d-%d vel %d-%d; preset tuning %d cents; sampler gets root %d fine %.0f scale %.0f loop %d\n   generators:", (int)out.zones.size(), s.name.c_str(), s.rate, s.key, s.corr, s.type, z.partner >= 0 ? " (+ right side)" : "", z.lo, z.hi, z.vlo, z.vhi, z.ptune, o.root, o.fine, o.scale, o.loop ? 1 : 0);
            out.report += l;
            for (const Gen& x : z.g) {
                if (x.op == 43 || x.op == 44 || x.op == 53) continue;
                const char* n = nullptr;  for (const auto& e : nm) if (e.op == x.op) n = e.n;
                if (n) std::snprintf(l, sizeof l, " %s=%d", n, x.amt);  else std::snprintf(l, sizeof l, " gen%d=%d", x.op, x.amt);
                out.report += l;
            }
            out.report += "\n";
        }
    }
    if (out.zones.empty()) { err = "None of the sounds could be read";  return false; }

    return true;
}

}  // namespace sf2r
