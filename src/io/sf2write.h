// A SoundFont 2 writer for the sampler instrument. Header-only, no ImGui (tested on its own).
//
//   sf2w::Zone / sf2w::Inst   what to write (the PCM is read where it is: nothing is copied)
//   sf2w::write(inst, path, err)   writes "<path>.part" and renames it when complete
//
// Memory: the samples are converted to 16 bit while they are written, 16384 frames at a time (about 32 KB), so the cost is
// independent of the size of the instrument. A zone that is the same on both sides is written as one mono sample, otherwise
// as a linked left / right pair (panned hard left and right), as SF2 samples are always mono.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace sf2w {

struct Zone {
    const float* pcm = nullptr;                    // interleaved stereo
    size_t frames = 0;                             // frames of pcm
    int    rate = 44100;
    size_t start = 0, end = 0;                     // the part that is written (frames of pcm; end <= start: to the end)
    int    root = 60;  float fine = 0.0f;          // key of the unchanged pitch; cents
    bool   loop = false;  size_t loop_start = 0, loop_end = 0;     // frames of pcm
    float  gain = 1.0f;
    float  scale = 100.0f;                         // cents per key
    int    lo = 0, hi = 127, vlo = 1, vhi = 127;
};

struct Inst {
    std::string name;
    float attack = 0.005f, decay = 0.3f, sustain = 1.0f, release = 0.25f;     // seconds, seconds, level 0..1, seconds
    float cutoff = 20000.0f, reso = 0.0f, fenv = 0.0f, fdec = 0.5f, penv = 0.0f, pdec = 0.1f;
    std::vector<Zone> zones;
};

namespace detail {

struct Out {
    FILE* f = nullptr;
    bool  bad = false;
    void raw(const void* p, size_t n) { if (!bad && n && std::fwrite(p, 1, n, f) != n) bad = true; }
    void u8(int v)   { const uint8_t b = (uint8_t)v;  raw(&b, 1); }
    void u16(int v)  { const uint8_t b[2] = { (uint8_t)(v & 255), (uint8_t)((v >> 8) & 255) };  raw(b, 2); }
    void u32(uint32_t v) { const uint8_t b[4] = { (uint8_t)(v & 255), (uint8_t)((v >> 8) & 255), (uint8_t)((v >> 16) & 255), (uint8_t)(v >> 24) };  raw(b, 4); }
    void tag(const char* t) { raw(t, 4); }
    void name(const std::string& s, size_t n) { std::string b(n, '\0');  std::memcpy(&b[0], s.data(), std::min(s.size(), n - 1));  raw(b.data(), n); }   // zero padded, always ends with a 0
};

inline int tcents(float sec) { return (int)std::lround(std::clamp(1200.0 * std::log2(std::max(1e-3, (double)sec)), -12000.0, 8000.0)); }   // seconds -> timecents
inline int cb_atten(double lin) { return (int)std::lround(std::clamp(-200.0 * std::log10(std::max(1e-5, lin)), 0.0, 1440.0)); }          // linear level -> centibels of attenuation

struct Gen { int op, amt; };
struct Smp { std::string name; uint32_t start, end, sloop, eloop; int rate, key, corr, link, type; };     // one mono sample of the file

}  // namespace detail

inline bool write(const Inst& in, const std::filesystem::path& path, std::string& err) {
    using namespace detail;
    err.clear();
    // ---- the samples: what is written, and where it goes in the smpl chunk
    struct ZPlan { size_t a, b; bool stereo; uint32_t off[2]; };
    std::vector<ZPlan> plan;
    std::vector<size_t> zi;                                            // index into in.zones
    uint64_t points = 0;
    for (size_t i = 0; i < in.zones.size(); ++i) {
        const Zone& z = in.zones[i];
        if (!z.pcm || z.frames < 2) continue;
        ZPlan p{};
        p.a = std::min(z.start, z.frames - 1);
        p.b = z.end > p.a ? std::min(z.end, z.frames) : z.frames;
        if (p.b < p.a + 2) continue;
        p.stereo = false;
        for (size_t k = p.a; k < p.b; ++k) if (std::fabs(z.pcm[2 * k] - z.pcm[2 * k + 1]) > 1.0f / 16384.0f) { p.stereo = true;  break; }
        const int n = p.stereo ? 2 : 1;
        for (int s = 0; s < n; ++s) { p.off[s] = (uint32_t)points;  points += (p.b - p.a) + 46; }
        plan.push_back(p);  zi.push_back(i);
    }
    if (plan.empty()) { err = "There is no sound to save";  return false; }
    if (points * 2 > 0x7fffff00ULL) { err = "The sounds are too big for a SoundFont file (2 GB)";  return false; }
    const std::string name = in.name.empty() ? "Sampler" : in.name;

    // ---- the instrument: a global zone (the same for every sound), then one zone per mono sample
    std::vector<Smp> shdr;
    std::vector<Gen> igen;  std::vector<uint16_t> ibag_gen;
    {
        ibag_gen.push_back((uint16_t)igen.size());
        if (in.cutoff < 19990.0f || in.fenv != 0.0f || in.reso > 0.0f) {
            igen.push_back({ 8, (int)std::lround(std::clamp(1200.0 * std::log2(std::max(20.0, (double)in.cutoff) / 8.176), 1500.0, 13500.0)) });
            if (in.reso > 0.0f) igen.push_back({ 9, (int)std::lround(std::clamp(in.reso, 0.0f, 1.0f) * 300.0f) });
        }
        // The modulation envelope can move the filter or the pitch, not both: the filter wins.
        if (in.fenv != 0.0f) {
            igen.push_back({ 11, (int)std::lround(std::clamp(in.fenv, -8.0f, 8.0f) * 1200.0f) });
            igen.push_back({ 28, tcents(in.fdec) });  igen.push_back({ 29, 1000 });
        } else if (in.penv != 0.0f) {
            igen.push_back({ 7, (int)std::lround(std::clamp(in.penv, -48.0f, 48.0f) * 100.0f) });
            igen.push_back({ 28, tcents(in.pdec) });  igen.push_back({ 29, 1000 });
        }
        igen.push_back({ 34, tcents(std::max(0.001f, in.attack)) });
        igen.push_back({ 36, tcents(in.decay) });
        igen.push_back({ 37, cb_atten(in.sustain) });
        igen.push_back({ 38, tcents(in.release) });
    }
    for (size_t pi = 0; pi < plan.size(); ++pi) {
        const Zone& z = in.zones[zi[pi]];
        const ZPlan& p = plan[pi];
        const int n = p.stereo ? 2 : 1;
        for (int s = 0; s < n; ++s) {
            ibag_gen.push_back((uint16_t)igen.size());
            const int lo = std::clamp(std::min(z.lo, z.hi), 0, 127), hi = std::clamp(std::max(z.lo, z.hi), 0, 127);
            const int vlo = std::clamp(std::min(z.vlo, z.vhi), 0, 127), vhi = std::clamp(std::max(z.vlo, z.vhi), 0, 127);
            igen.push_back({ 43, (hi << 8) | lo });                      // key range (SF2 wants it first), then the velocity range
            igen.push_back({ 44, (vhi << 8) | vlo });
            if (p.stereo) igen.push_back({ 17, s == 0 ? -500 : 500 });
            const int fine = (int)std::lround(std::clamp(z.fine, -99.0f, 99.0f));
            if (fine) igen.push_back({ 52, fine });
            const double g = std::clamp((double)z.gain, 0.0, 4.0);
            if (g < 0.999) igen.push_back({ 48, cb_atten(g) });
            if (std::fabs(z.scale - 100.0f) > 0.5f) igen.push_back({ 56, (int)std::lround(std::clamp(z.scale, 0.0f, 1200.0f)) });
            if (z.loop) igen.push_back({ 54, 1 });
            igen.push_back({ 58, std::clamp(z.root, 0, 127) });
            igen.push_back({ 53, (int)shdr.size() });                     // sampleID: always the last
            Smp m;
            const size_t len = p.b - p.a;
            char nb[40];  std::snprintf(nb, sizeof nb, "%d%s", (int)pi + 1, p.stereo ? (s == 0 ? " L" : " R") : "");
            const size_t keep = 18 - std::min<size_t>(std::strlen(nb), 12);
            m.name = name.substr(0, keep) + " " + nb;
            m.start = p.off[s];  m.end = p.off[s] + (uint32_t)len;
            size_t ls = p.a, le = p.b;
            if (z.loop) { ls = std::clamp(z.loop_start, p.a, p.b - 2);  le = std::clamp(z.loop_end > ls ? z.loop_end : p.b, ls + 1, p.b); }
            m.sloop = p.off[s] + (uint32_t)(ls - p.a);  m.eloop = p.off[s] + (uint32_t)(le - p.a);
            m.rate = std::clamp(z.rate, 400, 50000);  m.key = std::clamp(z.root, 0, 127);  m.corr = 0;
            m.link = p.stereo ? (int)shdr.size() + (s == 0 ? 1 : -1) : 0;
            m.type = p.stereo ? (s == 0 ? 4 : 2) : 1;
            shdr.push_back(m);
        }
    }
    igen.push_back({ 0, 0 });                                             // terminal

    // ---- the file (".part" first)
    std::filesystem::path tmp = path;  tmp += ".part";
    Out o;
    o.f = std::fopen(tmp.string().c_str(), "wb");
    if (!o.f) { err = "Could not create " + tmp.string();  return false; }

    const uint32_t n_ibag = (uint32_t)ibag_gen.size();
    const uint32_t nm_len = (uint32_t)((name.size() + 2) & ~1u);
    const uint32_t info_sz = 4 + (8 + 4) + (8 + 8) + (8 + nm_len) + (8 + 24);
    const uint32_t smpl_bytes = (uint32_t)(points * 2);
    const uint32_t sdta_sz = 4 + 8 + smpl_bytes;
    const uint32_t pdta_sz = 4 + (8 + 38 * 2) + (8 + 4 * 2) + (8 + 10) + (8 + 4 * 2) + (8 + 22 * 2) + (8 + 4 * (n_ibag + 1)) + (8 + 10) + (8 + 4 * (uint32_t)igen.size()) + (8 + 46 * ((uint32_t)shdr.size() + 1));
    o.tag("RIFF");  o.u32(4 + (8 + info_sz) + (8 + sdta_sz) + (8 + pdta_sz));  o.tag("sfbk");
    o.tag("LIST");  o.u32(info_sz);  o.tag("INFO");
    o.tag("ifil");  o.u32(4);  o.u16(2);  o.u16(1);
    o.tag("isng");  o.u32(8);  o.name("EMU8000", 8);
    o.tag("INAM");  o.u32(nm_len);  o.name(name, nm_len);
    o.tag("ISFT");  o.u32(24);  o.name("Average Synth Software", 24);

    o.tag("LIST");  o.u32(sdta_sz);  o.tag("sdta");
    o.tag("smpl");  o.u32(smpl_bytes);
    {   // the data, converted 16384 frames at a time
        std::vector<int16_t> buf(16384), pad(46, 0);
        for (size_t pi = 0; pi < plan.size(); ++pi) {
            const Zone& z = in.zones[zi[pi]];
            const ZPlan& p = plan[pi];
            const int n = p.stereo ? 2 : 1;
            const float scale = std::max(1.0f, std::clamp(z.gain, 0.0f, 4.0f)) * 32767.0f;     // a gain above 1 can't be an attenuation: it goes into the data
            for (int s = 0; s < n; ++s) {
                for (size_t k = p.a; k < p.b; k += buf.size()) {
                    const size_t m = std::min(buf.size(), p.b - k);
                    for (size_t j = 0; j < m; ++j) {
                        const float l = z.pcm[2 * (k + j)], r = z.pcm[2 * (k + j) + 1];
                        const float v = p.stereo ? (s == 0 ? l : r) : 0.5f * (l + r);
                        buf[j] = (int16_t)std::lround(std::clamp(v * scale, -32768.0f, 32767.0f));
                    }
                    o.raw(buf.data(), m * 2);                                                    // (little endian machine)
                }
                o.raw(pad.data(), 92);
            }
        }
    }

    o.tag("LIST");  o.u32(pdta_sz);  o.tag("pdta");
    o.tag("phdr");  o.u32(38 * 2);
    o.name(name, 20);  o.u16(0);  o.u16(0);  o.u16(0);  o.u32(0);  o.u32(0);  o.u32(0);
    o.name("EOP", 20);  o.u16(0);  o.u16(0);  o.u16(1);  o.u32(0);  o.u32(0);  o.u32(0);
    o.tag("pbag");  o.u32(4 * 2);  o.u16(0);  o.u16(0);  o.u16(1);  o.u16(0);
    o.tag("pmod");  o.u32(10);  for (int i = 0; i < 5; ++i) o.u16(0);
    o.tag("pgen");  o.u32(4 * 2);  o.u16(41);  o.u16(0);  o.u16(0);  o.u16(0);
    o.tag("inst");  o.u32(22 * 2);
    o.name(name, 20);  o.u16(0);
    o.name("EOI", 20);  o.u16((int)n_ibag);
    o.tag("ibag");  o.u32(4 * (n_ibag + 1));
    for (uint16_t g : ibag_gen) { o.u16(g);  o.u16(0); }
    o.u16((int)igen.size() - 1);  o.u16(0);
    o.tag("imod");  o.u32(10);  for (int i = 0; i < 5; ++i) o.u16(0);
    o.tag("igen");  o.u32(4 * (uint32_t)igen.size());
    for (const Gen& g : igen) { o.u16(g.op);  o.u16(g.amt & 0xffff); }
    o.tag("shdr");  o.u32(46 * ((uint32_t)shdr.size() + 1));
    for (const Smp& m : shdr) {
        o.name(m.name, 20);  o.u32(m.start);  o.u32(m.end);  o.u32(m.sloop);  o.u32(m.eloop);  o.u32((uint32_t)m.rate);
        o.u8(m.key);  o.u8(m.corr);  o.u16(m.link);  o.u16(m.type);
    }
    o.name("EOS", 20);  for (int i = 0; i < 5; ++i) o.u32(0);  o.u8(0);  o.u8(0);  o.u16(0);  o.u16(0);

    const bool ok = !o.bad && std::fflush(o.f) == 0;
    std::fclose(o.f);
    std::error_code ec;
    if (!ok) { std::filesystem::remove(tmp, ec);  err = "Could not write the file (disk full?)";  return false; }
    std::filesystem::rename(tmp, path, ec);
    if (ec) { std::filesystem::remove(tmp, ec);  err = "Could not save as " + path.string();  return false; }
    return true;
}

}  // namespace sf2w
