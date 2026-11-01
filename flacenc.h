// A small FLAC encoder (no library needed): 16 or 24 bit stereo, any of the sample rates the export offers.
// Step 1: constant / fixed-predictor (order 0..4) / verbatim subframes, Rice coding, and the best of the four stereo modes
// (left+right, left+side, side+right, mid+side) per frame. Smaller files come with step 2 (LPC), the MD5 and tags.
// Header only, used by export_audio.cpp and by a standalone test. Samples come in as interleaved floats (-1..1) times a gain.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

namespace flacenc {

constexpr int BLOCK = 4096;                                  // frames per FLAC frame

class Bits {                                                 // an MSB-first bit buffer
public:
    void put(uint64_t v, int n) {                            // the low n bits of v (n <= 32)
        for (int i = n - 1; i >= 0; --i) bit((v >> i) & 1u);
    }
    void bit(unsigned b) {
        cur_ = (uint8_t)((cur_ << 1) | (b & 1u));
        if (++nb_ == 8) { buf_.push_back(cur_); cur_ = 0; nb_ = 0; }
    }
    void puts(int64_t v, int n) { put((uint64_t)v & (n >= 64 ? ~0ull : ((1ull << n) - 1)), n); }   // signed, two's complement in n bits
    void unary_zeros_then_one(uint32_t q) { for (uint32_t i = 0; i < q; ++i) bit(0); bit(1); }
    void append(const Bits& o) {
        for (uint8_t b : o.buf_) put(b, 8);
        for (int i = o.nb_ - 1; i >= 0; --i) bit((o.cur_ >> i) & 1u);
    }
    void align() { while (nb_) bit(0); }
    size_t bits() const { return buf_.size() * 8 + (size_t)nb_; }
    const std::vector<uint8_t>& bytes() const { return buf_; }    // only whole bytes: call align() first
    void clear() { buf_.clear(); cur_ = 0; nb_ = 0; }
private:
    std::vector<uint8_t> buf_;
    uint8_t cur_ = 0;
    int nb_ = 0;
};

inline uint8_t crc8(const uint8_t* p, size_t n) {
    uint8_t c = 0;
    for (size_t i = 0; i < n; ++i) { c ^= p[i]; for (int k = 0; k < 8; ++k) c = (uint8_t)((c & 0x80) ? (c << 1) ^ 0x07 : (c << 1)); }
    return c;
}
inline uint16_t crc16(const uint8_t* p, size_t n) {
    static uint16_t table[256];
    static bool made = false;
    if (!made) {
        for (int i = 0; i < 256; ++i) { uint16_t c = (uint16_t)(i << 8); for (int k = 0; k < 8; ++k) c = (uint16_t)((c & 0x8000) ? (c << 1) ^ 0x8005 : (c << 1)); table[i] = c; }
        made = true;
    }
    uint16_t c = 0;
    for (size_t i = 0; i < n; ++i) c = (uint16_t)((c << 8) ^ table[(uint8_t)((c >> 8) ^ p[i])]);
    return c;
}

inline uint32_t zigzag(int64_t r) { return (uint32_t)(r >= 0 ? (uint64_t)r << 1 : (((uint64_t)(-r)) << 1) - 1); }

// Rice-codes the residuals of one subframe (everything after the warm-up samples). `res` has n - order values.
// The partition order (0..4, so at most 16 partitions) and every partition's Rice parameter are chosen by estimated size.
inline void write_residual(Bits& b, const std::vector<int64_t>& res, int n, int order) {
    std::vector<uint32_t> u(res.size());
    for (size_t i = 0; i < res.size(); ++i) u[i] = zigzag(res[i]);
    int best_po = 0, best_k[16] = {};
    bool best_wide = false;
    size_t best_cost = ~(size_t)0;
    for (int po = 0; po <= 4; ++po) {
        const int parts = 1 << po;
        if (n % parts) break;
        const int psize = n / parts;
        if (psize <= order) break;
        int ks[16];
        size_t cost = 0, pos = 0;
        bool wide = false;
        for (int p = 0; p < parts; ++p) {
            const int cnt = psize - (p == 0 ? order : 0);
            uint64_t sum = 0;
            for (int i = 0; i < cnt; ++i) sum += u[pos + (size_t)i];
            pos += (size_t)cnt;
            int k = 0;
            while (k < 30 && ((uint64_t)cnt << (k + 1)) <= sum) ++k;           // about log2 of the mean
            size_t bc = ~(size_t)0;  int bk = 0;
            for (int kk = std::max(0, k - 1); kk <= std::min(30, k + 1); ++kk) {
                const size_t c = (size_t)cnt * (size_t)(kk + 1) + (size_t)(sum >> kk);
                if (c < bc) { bc = c; bk = kk; }
            }
            ks[p] = bk;  cost += bc;  if (bk > 14) wide = true;
        }
        cost += (size_t)parts * (wide ? 5 : 4);
        if (cost < best_cost) { best_cost = cost;  best_po = po;  best_wide = wide;  std::memcpy(best_k, ks, sizeof ks); }
    }
    const int parts = 1 << best_po;
    const int psize = n / parts;
    b.put(best_wide ? 1 : 0, 2);
    b.put((uint32_t)best_po, 4);
    size_t pos = 0;
    for (int p = 0; p < parts; ++p) {
        const int cnt = psize - (p == 0 ? order : 0);
        const int k = best_k[p];
        b.put((uint32_t)k, best_wide ? 5 : 4);
        for (int i = 0; i < cnt; ++i) {
            const uint32_t v = u[pos + (size_t)i];
            b.unary_zeros_then_one(v >> k);
            if (k) b.put(v & ((1u << k) - 1u), k);
        }
        pos += (size_t)cnt;
    }
}

// One subframe: the smallest of constant, fixed order 0..4 and verbatim. `bps` is the sample width of this channel (side has one more bit).
inline void encode_subframe(Bits& out, const std::vector<int32_t>& x, int bps) {
    const int n = (int)x.size();
    bool same = true;
    for (int i = 1; i < n; ++i) if (x[(size_t)i] != x[0]) { same = false; break; }
    if (same) {
        out.put(0, 1);  out.put(0x00, 6);  out.put(0, 1);                 // constant
        out.puts(x[0], bps);
        return;
    }
    Bits best;
    bool have = false;
    std::vector<int64_t> res;
    for (int order = 0; order <= 4 && order < n; ++order) {
        res.assign((size_t)(n - order), 0);
        for (int i = order; i < n; ++i) {
            const int64_t a = x[(size_t)i];
            int64_t pred = 0;
            switch (order) {
                case 0: pred = 0; break;
                case 1: pred = x[(size_t)i - 1]; break;
                case 2: pred = 2 * (int64_t)x[(size_t)i - 1] - x[(size_t)i - 2]; break;
                case 3: pred = 3 * (int64_t)x[(size_t)i - 1] - 3 * (int64_t)x[(size_t)i - 2] + x[(size_t)i - 3]; break;
                default: pred = 4 * (int64_t)x[(size_t)i - 1] - 6 * (int64_t)x[(size_t)i - 2] + 4 * (int64_t)x[(size_t)i - 3] - x[(size_t)i - 4]; break;
            }
            res[(size_t)(i - order)] = a - pred;
        }
        Bits t;
        t.put(0, 1);  t.put(0x08u | (uint32_t)order, 6);  t.put(0, 1);   // fixed, order 0..4 (001xxx)
        for (int i = 0; i < order; ++i) t.puts(x[(size_t)i], bps);
        write_residual(t, res, n, order);
        if (!have || t.bits() < best.bits()) { best = t;  have = true; }
    }
    Bits verb;
    verb.put(0, 1);  verb.put(0x01, 6);  verb.put(0, 1);
    for (int i = 0; i < n; ++i) verb.puts(x[(size_t)i], bps);
    if (!have || verb.bits() <= best.bits()) best = verb;
    out.append(best);
}

class Writer {
public:
    // bits: 16 or 24. The STREAMINFO block is written now and fixed in close().
    bool open(const std::filesystem::path& path, int bits, int rate) {
        bps_ = bits;  rate_ = rate;
        f_ = std::fopen(path.c_str(), "wb");
        if (!f_) return false;
        streaminfo();
        pending_.reserve((size_t)BLOCK * 2);
        return !std::ferror(f_);
    }
    // Interleaved stereo floats times gain. False on a write error.
    bool write(const float* in, int frames, float gain) {
        const float scale = bps_ == 16 ? 32767.0f : 8388607.0f;
        for (int i = 0; i < frames; ++i) {
            for (int c = 0; c < 2; ++c) {
                float x = in[2 * i + c] * gain;
                if (bps_ == 16) x += (rnd() - rnd()) * (1.0f / 32768.0f);       // the same one-step triangular dither as the .wav
                pending_.push_back((int32_t)std::lrintf(std::clamp(x, -1.0f, 1.0f) * scale));
            }
            if (pending_.size() >= (size_t)BLOCK * 2) { if (!flush_block(BLOCK)) return false; }
        }
        return true;
    }
    bool close(bool finish) {
        if (!f_) return true;
        bool ok = true;
        if (finish) {
            const int left = (int)(pending_.size() / 2);
            if (left > 0) ok = flush_block(left);
            if (ok) ok = std::fseek(f_, 0, SEEK_SET) == 0;
            if (ok) streaminfo();
        }
        ok = (std::fclose(f_) == 0) && ok;
        f_ = nullptr;
        return ok;
    }
    ~Writer() { if (f_) std::fclose(f_); }
private:
    float rnd() { seed_ ^= seed_ << 13;  seed_ ^= seed_ >> 17;  seed_ ^= seed_ << 5;  return (float)(seed_ & 0xFFFFFF) / 16777216.0f; }
    static int rate_code(int r) {
        switch (r) { case 88200: return 1; case 44100: return 9; case 48000: return 10; case 96000: return 11; default: return 0; }
    }
    void streaminfo() {
        Bits b;
        b.put(0x664C6143u, 32);                                              // "fLaC"
        b.put(0x80, 8);  b.put(34, 24);                                      // the last metadata block: STREAMINFO, 34 bytes
        const uint32_t bs = first_block_ ? std::max<uint32_t>(first_block_, 16u) : (uint32_t)BLOCK;   // the format wants at least 16
        b.put(bs, 16);  b.put(bs, 16);   // min / max block size (the last block is not counted)
        b.put(min_frame_ == ~0u ? 0 : min_frame_, 24);  b.put(max_frame_, 24);
        b.put((uint32_t)rate_, 20);  b.put(1, 3);  b.put((uint32_t)(bps_ - 1), 5);   // stereo
        b.put((uint32_t)(total_ >> 32) & 0xF, 4);  b.put((uint32_t)total_, 32);
        for (int i = 0; i < 16; ++i) b.put(0, 8);                            // MD5: not set (all zero means "unknown")
        b.align();
        std::fwrite(b.bytes().data(), 1, b.bytes().size(), f_);
    }
    bool flush_block(int frames) {
        std::vector<int32_t> L((size_t)frames), R((size_t)frames), M((size_t)frames), S((size_t)frames);
        for (int i = 0; i < frames; ++i) {
            L[(size_t)i] = pending_[(size_t)i * 2];  R[(size_t)i] = pending_[(size_t)i * 2 + 1];
            M[(size_t)i] = (int32_t)(((int64_t)L[(size_t)i] + R[(size_t)i]) >> 1);
            S[(size_t)i] = L[(size_t)i] - R[(size_t)i];
        }
        Bits sl, sr, sm, ss;
        encode_subframe(sl, L, bps_);  encode_subframe(sr, R, bps_);
        encode_subframe(sm, M, bps_);  encode_subframe(ss, S, bps_ + 1);
        const size_t c0 = sl.bits() + sr.bits(), c1 = sl.bits() + ss.bits(), c2 = ss.bits() + sr.bits(), c3 = sm.bits() + ss.bits();
        int mode = 1;  size_t best = c0;                                     // channel assignment code: 1 = left, right
        if (c1 < best) { best = c1;  mode = 8; }                             // left / side
        if (c2 < best) { best = c2;  mode = 9; }                             // side / right
        if (c3 < best) { best = c3;  mode = 10; }                            // mid / side

        Bits fr;
        fr.put(0xFFF8, 16);                                                  // sync, fixed block size
        const int bcode = frames == BLOCK ? 12 : frames <= 256 ? 6 : 7;
        fr.put((uint32_t)bcode, 4);  fr.put((uint32_t)rate_code(rate_), 4);
        fr.put((uint32_t)mode, 4);  fr.put(bps_ == 16 ? 4u : 6u, 3);  fr.put(0, 1);
        utf8(fr, frame_no_);
        if (bcode == 6) fr.put((uint32_t)(frames - 1), 8); else if (bcode == 7) fr.put((uint32_t)(frames - 1), 16);
        fr.align();
        fr.put(crc8(fr.bytes().data(), fr.bytes().size()), 8);
        switch (mode) {
            case 1:  fr.append(sl); fr.append(sr); break;
            case 8:  fr.append(sl); fr.append(ss); break;
            case 9:  fr.append(ss); fr.append(sr); break;
            default: fr.append(sm); fr.append(ss); break;
        }
        fr.align();
        fr.put(crc16(fr.bytes().data(), fr.bytes().size()), 16);
        const size_t sz = fr.bytes().size();
        const bool ok = std::fwrite(fr.bytes().data(), 1, sz, f_) == sz;
        min_frame_ = std::min<uint32_t>(min_frame_, (uint32_t)sz);  max_frame_ = std::max<uint32_t>(max_frame_, (uint32_t)sz);
        if (frame_no_ == 0) first_block_ = (uint32_t)frames;
        total_ += (uint64_t)frames;  ++frame_no_;
        pending_.erase(pending_.begin(), pending_.begin() + (long)frames * 2);
        return ok;
    }
    static void utf8(Bits& b, uint64_t v) {
        if (v < 0x80) { b.put(v, 8); return; }
        int extra = v < 0x800 ? 1 : v < 0x10000 ? 2 : v < 0x200000 ? 3 : v < 0x4000000 ? 4 : 5;
        const uint32_t lead = (0xFF00u >> (extra + 1)) & 0xFFu;
        b.put(lead | (uint32_t)(v >> (6 * extra)), 8);
        for (int i = extra - 1; i >= 0; --i) b.put(0x80u | (uint32_t)((v >> (6 * i)) & 0x3F), 8);
    }
    std::FILE* f_ = nullptr;
    int bps_ = 24, rate_ = 44100;
    std::vector<int32_t> pending_;
    uint64_t total_ = 0, frame_no_ = 0;
    uint32_t min_frame_ = ~0u, max_frame_ = 0, first_block_ = 0;
    uint32_t seed_ = 2463534242u;
};

}  // namespace flacenc
