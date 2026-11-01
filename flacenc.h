// A small FLAC encoder (no library needed): 16 or 24 bit stereo, any of the sample rates the export offers.
// Per channel and frame the smallest of: constant, fixed predictor (order 0..4), linear prediction (LPC, orders up to 12, found with
// Levinson-Durbin on a windowed block) and verbatim, all Rice coded; per frame the best of the four stereo modes (left+right, left+side,
// side+right, mid+side). The STREAMINFO carries the MD5 of the audio, and a VORBIS_COMMENT block can carry tags.
// Header only, used by export_audio.cpp and by a standalone test. Samples come in as interleaved floats (-1..1) times a gain.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace flacenc {

constexpr int BLOCK = 4096;                                  // frames per FLAC frame

class Bits {                                                 // an MSB-first bit buffer
public:
    void put(uint64_t v, int n) {                            // the low n bits of v (n <= 32)
        if (n <= 0) return;
        acc_ = (acc_ << n) | (v & ((1ull << n) - 1ull));
        nb_ += n;
        while (nb_ >= 8) { buf_.push_back((uint8_t)(acc_ >> (nb_ - 8))); nb_ -= 8; }
        acc_ &= (1ull << nb_) - 1ull;
    }
    void bit(unsigned b) { put(b & 1u, 1); }
    void puts(int64_t v, int n) { put((uint64_t)v & ((1ull << n) - 1ull), n); }   // signed, two's complement in n bits (n <= 32)
    void unary_zeros_then_one(uint32_t q) { while (q >= 24) { put(0, 24); q -= 24; } put(1u, (int)q + 1); }
    void append(const Bits& o) {
        buf_.reserve(buf_.size() + o.buf_.size() + 1);
        for (uint8_t b : o.buf_) put(b, 8);
        if (o.nb_) put(o.acc_, o.nb_);
    }
    void align() { if (nb_) put(0, 8 - nb_); }
    size_t bits() const { return buf_.size() * 8 + (size_t)nb_; }
    const std::vector<uint8_t>& bytes() const { return buf_; }    // only whole bytes: call align() first
    void clear() { buf_.clear(); acc_ = 0; nb_ = 0; }
private:
    std::vector<uint8_t> buf_;
    uint64_t acc_ = 0;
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

class Md5 {                                                  // RFC 1321, for the checksum of the audio in the STREAMINFO block
public:
    void update(const uint8_t* p, size_t n) {
        len_ += n;
        while (n) {
            const size_t take = std::min<size_t>(n, 64 - fill_);
            std::memcpy(buf_ + fill_, p, take);  fill_ += take;  p += take;  n -= take;
            if (fill_ == 64) { block(buf_);  fill_ = 0; }
        }
    }
    void finish(uint8_t out[16]) {
        const uint64_t bits = len_ * 8;
        const uint8_t one = 0x80, zero = 0;
        update(&one, 1);
        while (fill_ != 56) update(&zero, 1);
        uint8_t l[8];  for (int i = 0; i < 8; ++i) l[i] = (uint8_t)(bits >> (8 * i));
        update(l, 8);
        for (int i = 0; i < 4; ++i) for (int k = 0; k < 4; ++k) out[i * 4 + k] = (uint8_t)(s_[i] >> (8 * k));
    }
private:
    static uint32_t rol(uint32_t x, int c) { return (x << c) | (x >> (32 - c)); }
    void block(const uint8_t* p) {
        static const uint32_t K[64] = {
            0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
            0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
            0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
            0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391 };
        static const int R[64] = { 7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22, 5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
                                   4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23, 6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21 };
        uint32_t m[16];
        for (int i = 0; i < 16; ++i) m[i] = (uint32_t)p[i * 4] | ((uint32_t)p[i * 4 + 1] << 8) | ((uint32_t)p[i * 4 + 2] << 16) | ((uint32_t)p[i * 4 + 3] << 24);
        uint32_t a = s_[0], b = s_[1], c = s_[2], d = s_[3];
        for (int i = 0; i < 64; ++i) {
            uint32_t f;  int g;
            if (i < 16)      { f = (b & c) | (~b & d);  g = i; }
            else if (i < 32) { f = (d & b) | (~d & c);  g = (5 * i + 1) & 15; }
            else if (i < 48) { f = b ^ c ^ d;           g = (3 * i + 5) & 15; }
            else             { f = c ^ (b | ~d);        g = (7 * i) & 15; }
            const uint32_t t = d;  d = c;  c = b;
            b = b + rol(a + f + K[i] + m[g], R[i]);
            a = t;
        }
        s_[0] += a;  s_[1] += b;  s_[2] += c;  s_[3] += d;
    }
    uint32_t s_[4] = { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u };
    uint8_t buf_[64];
    size_t fill_ = 0;
    uint64_t len_ = 0;
};

inline uint32_t zigzag(int64_t r) { return (uint32_t)(r >= 0 ? (uint64_t)r << 1 : (((uint64_t)(-r)) << 1) - 1); }

// Rice-codes the residuals of one subframe (everything after the warm-up samples). `res` has n - order values.
// The partition order (0..6, so at most 64 partitions) and every partition's Rice parameter are chosen by estimated size.
inline void write_residual(Bits& b, const std::vector<int64_t>& res, int n, int order) {
    std::vector<uint32_t> u(res.size());
    for (size_t i = 0; i < res.size(); ++i) u[i] = zigzag(res[i]);
    int best_po = 0, best_k[64] = {};
    bool best_wide = false;
    size_t best_cost = ~(size_t)0;
    for (int po = 0; po <= 6; ++po) {
        const int parts = 1 << po;
        if (n % parts) break;
        const int psize = n / parts;
        if (psize <= order) break;
        int ks[64];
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

// ---- linear prediction (LPC) ----
constexpr int MAX_LPC = 12;                                  // within the FLAC "subset" for every rate the export offers
constexpr int LPC_PRECISION = 15;                            // bits per quantised coefficient (sign included)

// Levinson-Durbin: the predictor of every order 1..max_order from the autocorrelation. lpc[o-1][0..o-1] predicts x[i] from x[i-1], x[i-2] ...
// and err[o-1] is the remaining error energy.
inline void levinson(const double* autoc, int max_order, double lpc[MAX_LPC][MAX_LPC], double* err) {
    double a[MAX_LPC] = {};
    double e = autoc[0];
    for (int i = 0; i < max_order; ++i) {
        double r = -autoc[i + 1];
        for (int j = 0; j < i; ++j) r -= a[j] * autoc[i - j];
        r /= e;
        a[i] = r;
        for (int j = 0; j < (i >> 1); ++j) { const double t = a[j]; a[j] += r * a[i - 1 - j]; a[i - 1 - j] += r * t; }
        if (i & 1) a[i >> 1] += a[i >> 1] * r;
        e *= (1.0 - r * r);
        for (int j = 0; j <= i; ++j) lpc[i][j] = -a[j];
        err[i] = e;
    }
}

// Rounds the coefficients to integers with a common shift (error feedback, like libFLAC). False when they can't be used.
inline bool quantize(const double* c, int order, int32_t* q, int& shift) {
    double cmax = 0.0;
    for (int i = 0; i < order; ++i) cmax = std::max(cmax, std::fabs(c[i]));
    if (!(cmax > 0.0) || !std::isfinite(cmax)) return false;
    int e = 0;  std::frexp(cmax, &e);                        // cmax < 2^e
    shift = std::min(LPC_PRECISION - 1 - e, 15);
    if (shift < 0) shift = 0;
    const int32_t qmax = (1 << (LPC_PRECISION - 1)) - 1, qmin = -(1 << (LPC_PRECISION - 1));
    double error = 0.0;
    for (int i = 0; i < order; ++i) {
        error += c[i] * (double)(1ll << shift);
        int64_t v = std::llround(error);
        v = std::clamp<int64_t>(v, qmin, qmax);
        q[i] = (int32_t)v;
        error -= (double)v;
    }
    return true;
}

// Tries LPC orders for this block; keeps the smallest subframe in `best` (if it beats it).
inline void try_lpc(const std::vector<int32_t>& x, int bps, Bits& best, bool& have) {
    const int n = (int)x.size();
    if (n < 32) return;
    const int max_order = std::min(MAX_LPC, n - 1);
    static thread_local std::vector<double> w;
    w.resize((size_t)n);
    {   // Tukey window (alpha 0.5): flat in the middle, cosine tapers at both ends
        const int np = std::max(1, (int)(0.25 * n) - 1);
        for (int i = 0; i < n; ++i) {
            double v = 1.0;
            if (i <= np) v = 0.5 - 0.5 * std::cos(3.14159265358979323846 * i / np);
            else if (i >= n - 1 - np) v = 0.5 - 0.5 * std::cos(3.14159265358979323846 * (n - 1 - i) / np);
            w[(size_t)i] = (double)x[(size_t)i] * v;
        }
    }
    double autoc[MAX_LPC + 1];
    for (int lag = 0; lag <= max_order; ++lag) {
        double sum = 0.0;
        for (int i = lag; i < n; ++i) sum += w[(size_t)i] * w[(size_t)(i - lag)];
        autoc[lag] = sum;
    }
    if (!(autoc[0] > 0.0)) return;
    autoc[0] *= 1.0 + 1e-9;                                  // keeps the recursion stable on very clean signals
    double lpc[MAX_LPC][MAX_LPC] = {}, err[MAX_LPC] = {};
    levinson(autoc, max_order, lpc, err);
    int guess = 1;  double guess_bits = 1e300;               // the order the error energy says is best
    for (int o = 1; o <= max_order; ++o) {
        const double per = err[o - 1] > 0.0 ? 0.5 * std::log2(err[o - 1] / (double)n) : -4.0;
        const double bits = std::max(per, 0.0) * (double)(n - o) + (double)o * (double)(bps + LPC_PRECISION);
        if (bits < guess_bits) { guess_bits = bits;  guess = o; }
    }
    int orders[4] = { guess, 12, 8, 4 };
    std::vector<int64_t> res;
    for (int k = 0; k < 4; ++k) {
        const int order = orders[k];
        if (order > max_order) continue;
        bool dup = false;
        for (int j = 0; j < k; ++j) if (orders[j] == order) dup = true;
        if (dup) continue;
        int32_t q[MAX_LPC];  int shift = 0;
        if (!quantize(lpc[order - 1], order, q, shift)) continue;
        res.assign((size_t)(n - order), 0);
        bool fits = true;
        for (int i = order; i < n && fits; ++i) {
            int64_t sum = 0;
            for (int j = 0; j < order; ++j) sum += (int64_t)q[j] * x[(size_t)(i - 1 - j)];
            const int64_t r = (int64_t)x[(size_t)i] - (sum >> shift);
            if (r > 0x3FFFFFFF || r < -0x3FFFFFFF) fits = false;
            res[(size_t)(i - order)] = r;
        }
        if (!fits) continue;
        Bits t;
        t.put(0, 1);  t.put(0x20u | (uint32_t)(order - 1), 6);  t.put(0, 1);        // LPC (1xxxxx), no wasted bits
        for (int i = 0; i < order; ++i) t.puts(x[(size_t)i], bps);
        t.put((uint32_t)(LPC_PRECISION - 1), 4);  t.puts(shift, 5);
        for (int i = 0; i < order; ++i) t.puts(q[i], LPC_PRECISION);
        write_residual(t, res, n, order);
        if (!have || t.bits() < best.bits()) { best = t;  have = true; }
    }
}

// One subframe: the smallest of constant, fixed order 0..4, LPC and verbatim. `bps` is the sample width of this channel (side has one more bit).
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
    try_lpc(x, bps, best, have);
    Bits verb;
    verb.put(0, 1);  verb.put(0x01, 6);  verb.put(0, 1);
    for (int i = 0; i < n; ++i) verb.puts(x[(size_t)i], bps);
    if (!have || verb.bits() <= best.bits()) best = verb;
    out.append(best);
}

class Writer {
public:
    // Tags (Vorbis comments, e.g. {"TITLE", "My song"}): set before open().
    void set_tags(std::vector<std::pair<std::string, std::string>> t) { tags_ = std::move(t); }
    // bits: 16 or 24. The STREAMINFO block is written now and fixed in close().
    bool open(const std::filesystem::path& path, int bits, int rate) {
        bps_ = bits;  rate_ = rate;
        f_ = std::fopen(path.c_str(), "wb");
        if (!f_) return false;
        streaminfo();
        comments();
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
            md5_.finish(digest_);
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
        b.put(tags_.empty() ? 0x80 : 0x00, 8);  b.put(34, 24);              // STREAMINFO, 34 bytes (the last block when there are no tags)
        const uint32_t bs = first_block_ ? std::max<uint32_t>(first_block_, 16u) : (uint32_t)BLOCK;   // the format wants at least 16
        b.put(bs, 16);  b.put(bs, 16);   // min / max block size (the last block is not counted)
        b.put(min_frame_ == ~0u ? 0 : min_frame_, 24);  b.put(max_frame_, 24);
        b.put((uint32_t)rate_, 20);  b.put(1, 3);  b.put((uint32_t)(bps_ - 1), 5);   // stereo
        b.put((uint32_t)(total_ >> 32) & 0xF, 4);  b.put((uint32_t)total_, 32);
        for (int i = 0; i < 16; ++i) b.put(digest_[i], 8);                       // MD5 of the audio (zero until close() has it)
        b.align();
        std::fwrite(b.bytes().data(), 1, b.bytes().size(), f_);
    }
    void comments() {                                                        // the VORBIS_COMMENT block, the last one
        if (tags_.empty()) return;
        const std::string vendor = "Average Synth Software (own FLAC encoder)";
        std::vector<uint8_t> body;
        auto le32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) body.push_back((uint8_t)(v >> (8 * i))); };
        le32((uint32_t)vendor.size());  body.insert(body.end(), vendor.begin(), vendor.end());
        le32((uint32_t)tags_.size());
        for (const auto& kv : tags_) { const std::string e = kv.first + "=" + kv.second;  le32((uint32_t)e.size());  body.insert(body.end(), e.begin(), e.end()); }
        const uint32_t n = (uint32_t)body.size();
        const uint8_t head[4] = { 0x84, (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n };
        std::fwrite(head, 1, 4, f_);
        std::fwrite(body.data(), 1, body.size(), f_);
    }
    bool flush_block(int frames) {
        {   // the MD5 is over the samples as they are in a .wav: interleaved, little endian, bps / 8 bytes each
            const int bytes = bps_ / 8;
            std::vector<uint8_t> raw((size_t)frames * 2 * (size_t)bytes);
            size_t o = 0;
            for (int i = 0; i < frames * 2; ++i) { const uint32_t v = (uint32_t)pending_[(size_t)i];  for (int k = 0; k < bytes; ++k) raw[o++] = (uint8_t)(v >> (8 * k)); }
            md5_.update(raw.data(), raw.size());
        }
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
    Md5 md5_;
    uint8_t digest_[16] = {};
    std::vector<std::pair<std::string, std::string>> tags_;
};

}  // namespace flacenc
