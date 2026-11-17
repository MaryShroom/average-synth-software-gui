// A sample instrument for one channel (header-only, no dependencies, so it can be tested on its own): one or more recorded or imported sounds (zones) that are
// played on the keys, speeded up or slowed down (or shifted) to make each pitch. Used by the SfInst layer (waste.cpp) instead of the soundfont voices when a channel has a Patch.
//
// Patch (what the user edits): the sound, the key where it plays at its own pitch (root) with a fine tune, an optional loop (the sound repeats a part of
// itself while a key is held; the join is crossfaded so it does not click), an attack / decay / sustain / release envelope, a volume and a key range.
// Keys (the player): 32 voices, note on / off, the sustain pedal, pitch bend and tuning, and a render() that ADDS to the buffer it is given.
// Not thread-safe: the caller (audio.cpp) holds its audio mutex around every call.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "sampler.h"

namespace smp {

// One sound of the instrument: the data, the part that plays, the key where it plays at its own pitch, an optional loop, a volume, and the keys it answers.
struct Zone {
    std::shared_ptr<const Data> data;               // interleaved stereo
    int    data_rate = 44100;                       // the rate the data was decoded at
    double start = 0.0, end = 0.0;                  // the part of the data that plays, in frames (end <= start: to the end of the data)
    int    root = 60;                               // MIDI key that plays the sound at its own pitch
    float  fine = 0.0f;                             // cents, -100..+100
    bool   loop = false;
    double loop_start = 0.0, loop_end = 0.0;        // frames of the data
    float  gain = 1.0f;                             // 0..4
    int    lo = 0, hi = 127;                        // the keys that play it (zones may overlap: they then play together)
    bool ok() const { return data && data->frames() > 1; }
};

// The instrument of a channel: one or more zones (a multisample: a different recording for each part of the keyboard) and what is the same for all of them.
struct Patch {
    std::vector<Zone> zones;
    bool   shift = false;                           // false: the sound is speeded up / slowed down to make each pitch (high keys are short). true: the pitch changes but the length stays
    float  attack = 0.005f, decay = 0.3f, sustain = 1.0f, release = 0.25f;   // seconds, seconds, level 0..1, seconds
    std::string name;
    bool ok() const { for (const Zone& z : zones) if (z.ok()) return true;  return false; }
};

class Keys {
public:
    static constexpr int VOICES = 32;

    void set_patch(std::shared_ptr<const Patch> p) {
        for (V& v : v_) v.on = false;
        patch_ = std::move(p);
    }
    const std::shared_ptr<const Patch>& patch() const { return patch_; }
    bool active() const { return patch_ && patch_->ok(); }
    void set_rate(int out_rate) { out_rate_ = std::max(8000, out_rate); }
    void set_volume(float v) { vol_ = v; }
    void set_pan(float p01) { pan_ = std::clamp(p01, 0.0f, 1.0f); }
    void set_tuning(float semis) { tune_ = semis; }
    void set_bend(float semis) { bend_ = semis; }
    void set_sustain(bool on) {
        sustain_ = on;
        if (!on) for (V& v : v_) if (v.on && v.held_by_pedal) { v.held_by_pedal = false;  begin_release(v); }
    }

    // velocity 1..127
    void note_on(int key, int velocity) {
        if (!active()) return;
        for (int zi = 0; zi < (int)patch_->zones.size(); ++zi) {                    // every zone that answers this key (usually one)
            const Zone& z = patch_->zones[zi];
            if (!z.ok() || key < z.lo || key > z.hi) continue;
            V* t = nullptr;
            for (V& v : v_) if (!v.on) { t = &v;  break; }
            if (!t) {                                                               // all busy: the quietest voice in its release, else the oldest
                for (V& v : v_) if (v.stage == REL && (!t || v.level < t->level)) t = &v;
                if (!t) for (V& v : v_) if (!t || v.age < t->age) t = &v;
            }
            V& v = *t;
            v.on = true;  v.key = key;  v.zone = zi;  v.pos = z.start > 0.0 ? std::min(z.start, (double)z.data->frames() - 2.0) : 0.0;  v.ph = 0.0;  v.stage = ATT;  v.level = 0.0f;  v.held_by_pedal = false;  v.age = ++age_;
            v.vel = std::pow(std::clamp(velocity, 1, 127) / 127.0f, 1.6f);
            v.fade_in = 32;
        }
    }
    void note_off(int key) {
        for (V& v : v_) if (v.on && v.key == key && v.stage != REL && !v.held_by_pedal) {
            if (sustain_) v.held_by_pedal = true; else begin_release(v);
        }
    }
    void all_off() { for (V& v : v_) if (v.on) { v.held_by_pedal = false;  begin_release(v); } }       // every key up (the sound rings out its release)
    void sounds_off() { for (V& v : v_) if (v.on) { v.stage = REL;  v.fast = true;  v.held_by_pedal = false; } }   // every voice ends in about 10 ms
    int  voices() const { int n = 0;  for (const V& v : v_) n += v.on ? 1 : 0;  return n; }

    void render(float* out, int frames) {
        if (!active()) return;
        const Patch& p = *patch_;
        const float sr = (float)out_rate_;
        const float a_inc = 1.0f / std::max(1.0f, p.attack * sr);
        const float kd = std::exp(-4.6f / std::max(1.0f, p.decay * sr));
        const float kr = std::exp(-4.6f / std::max(1.0f, p.release * sr)), kf = std::exp(-4.6f / (0.010f * sr));
        const float sus = std::clamp(p.sustain, 0.0f, 1.0f);
        const float ang = pan_ * 1.5707963f;
        const float gl = std::cos(ang) * 1.4142135f, gr = std::sin(ang) * 1.4142135f;
        const double tune_ratio = std::pow(2.0, (double)(tune_ + bend_) / 12.0);
        for (V& v : v_) {
            if (!v.on) continue;
            if (v.zone < 0 || v.zone >= (int)p.zones.size()) { v.on = false;  continue; }
            const Zone& z = p.zones[v.zone];
            const float* pcm = z.data->pcm.data();
            const double n = (double)z.data->frames();
            const double st = std::clamp(z.start, 0.0, n - 2.0);
            const double en = z.end > st + 2.0 ? std::min(z.end, n) : n;
            const double ls = z.loop ? std::clamp(z.loop_start, st, en - 2.0) : st;
            const double le = z.loop ? std::clamp(z.loop_end, ls + 2.0, en) : en;
            const double L = le - ls;
            const double X = z.loop ? std::min({ 0.005 * z.data_rate, ls - st, L * 0.5 }) : 0.0;   // the crossfade over the join: 5 ms at most
            const double base = (double)z.data_rate / (double)out_rate_;                          // data frames per output frame at the original speed
            const float base_gain = z.gain * vol_;
            const double W = 0.045 * z.data_rate;                                                 // shift mode: the length of a grain (45 ms)
            // one reading of the sound at any position: the loop wraps (and its join is blended), outside the played part is silence
            auto at = [&](double pos, float& l, float& r) {
                if (z.loop) {
                    if (pos >= le) pos = ls + std::fmod(pos - ls, L);
                    read(pcm, n, pos, l, r);
                    if (X > 0.0 && pos >= le - X) {
                        const float m = (float)((pos - (le - X)) / X);
                        float l2, r2;  read(pcm, n, pos - L, l2, r2);
                        l = l * (1.0f - m) + l2 * m;  r = r * (1.0f - m) + r2 * m;
                    }
                } else if (pos < st || pos >= en) { l = r = 0.0f; }
                else read(pcm, n, pos, l, r);
            };
            const double ratio = tune_ratio * std::pow(2.0, ((double)z.fine / 100.0 + (double)(v.key - z.root)) / 12.0);   // the pitch ratio of this key
            const double step = p.shift ? base : base * ratio;                                    // how fast the position moves
            const double dph = (ratio - 1.0) * base / W;                                          // shift mode: how fast the grains slide
            for (int i = 0; i < frames; ++i) {
                switch (v.stage) {
                    case ATT: v.level += a_inc;  if (v.level >= 1.0f) { v.level = 1.0f;  v.stage = DEC; }  break;
                    case DEC: v.level = sus + (v.level - sus) * kd;  break;
                    case REL: v.level *= v.fast ? kf : kr;  if (v.level < 1e-4f) { v.on = false; }  break;
                }
                if (!v.on) break;
                if (v.pos >= en && !z.loop) { v.on = false;  break; }
                if (z.loop && v.pos >= le) v.pos -= L;                                            // (the crossfade made the join seamless)
                float l, r;
                if (!p.shift || std::fabs(ratio - 1.0) < 1e-6) at(v.pos, l, r);
                else {                                                                            // two grains half a turn apart, each fading in and out (sin^2: the two add to 1)
                    float l1, r1, l2, r2;
                    double q = v.ph + 0.5;  q -= std::floor(q);
                    at(v.pos + W * (v.ph - 0.5), l1, r1);  at(v.pos + W * (q - 0.5), l2, r2);
                    const float w1 = (float)std::sin(3.14159265358979 * v.ph), w2 = (float)std::sin(3.14159265358979 * q);
                    l = l1 * w1 * w1 + l2 * w2 * w2;  r = r1 * w1 * w1 + r2 * w2 * w2;
                    v.ph += dph;  v.ph -= std::floor(v.ph);
                }
                float g = base_gain * v.vel * v.level;
                if (v.fade_in > 0) { g *= 1.0f - (float)v.fade_in / 32.0f;  --v.fade_in; }
                if (!z.loop) { const double left = en - v.pos;  if (left < 96.0) g *= (float)(left / 96.0); }   // the end of the sound fades, no click
                out[2 * i] += l * g * gl;  out[2 * i + 1] += r * g * gr;
                v.pos += step;
            }
        }
    }

private:
    enum Stage { ATT, DEC, REL };
    struct V { bool on = false, held_by_pedal = false, fast = false;  int key = 0, zone = 0, fade_in = 0;  uint64_t age = 0;  double pos = 0.0, ph = 0.0;  Stage stage = ATT;  float level = 0.0f, vel = 1.0f; };
    static void read(const float* pcm, double n, double pos, float& l, float& r) {     // 4-point Hermite between the frames
        if (pos < 0.0) pos = 0.0;
        const long i = (long)pos;
        const float f = (float)(pos - (double)i);
        const long last = (long)n - 1;
        const long i0 = std::max(0L, i - 1), i1 = std::min(i, last), i2 = std::min(i + 1, last), i3 = std::min(i + 2, last);
        for (int c = 0; c < 2; ++c) {
            const float y0 = pcm[2 * i0 + c], y1 = pcm[2 * i1 + c], y2 = pcm[2 * i2 + c], y3 = pcm[2 * i3 + c];
            const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
            const float y = ((c3 * f + c2) * f + c1) * f + y1;
            (c ? r : l) = y;
        }
    }
    void begin_release(V& v) { v.stage = REL;  v.fast = false; }
    std::shared_ptr<const Patch> patch_;
    V v_[VOICES];
    int out_rate_ = 44100;
    float vol_ = 1.0f, pan_ = 0.5f, tune_ = 0.0f, bend_ = 0.0f;
    bool sustain_ = false;
    uint64_t age_ = 0;
};

// The pitch of a sound as a MIDI note (a guess from the loudest stretch, by autocorrelation); -1 when it has no clear pitch (noise, drums).
inline int detect_root(const Data& d, int rate) {
    const size_t n = d.frames();
    const int W = 4096, LMIN = std::max(2, rate / 2000), LMAX = std::min(rate / 50, W);
    if (n < (size_t)(W + LMAX + 8)) return -1;
    size_t best = 0;  double be = -1.0;                                   // the loudest window (8 candidates)
    for (int k = 0; k < 8; ++k) {
        const size_t a = (n - W - LMAX) * k / 7;
        double e = 0.0;  for (int i = 0; i < W; ++i) { const float x = d.pcm[2 * (a + i)] + d.pcm[2 * (a + i) + 1];  e += (double)x * x; }
        if (e > be) { be = e;  best = a; }
    }
    if (be < 1e-6) return -1;
    std::vector<float> x(W + LMAX);
    for (int i = 0; i < W + LMAX; ++i) x[i] = 0.5f * (d.pcm[2 * (best + i)] + d.pcm[2 * (best + i) + 1]);
    double e0 = 0.0;  for (int i = 0; i < W; ++i) e0 += (double)x[i] * x[i];
    std::vector<double> r(LMAX + 2, 0.0);
    for (int L = LMIN; L <= LMAX; ++L) {
        double c = 0.0, e1 = 0.0;
        for (int i = 0; i < W; ++i) { c += (double)x[i] * x[i + L];  e1 += (double)x[i + L] * x[i + L]; }
        r[L] = c / std::sqrt(std::max(1e-12, e0 * e1));
    }
    double top = 0.0;  for (int L = LMIN; L <= LMAX; ++L) top = std::max(top, r[L]);
    if (top < 0.6) return -1;
    int bl = -1;                                                           // the first strong peak (not a multiple of the true period)
    for (int L = LMIN + 1; L < LMAX; ++L) if (r[L] >= 0.9 * top && r[L] >= r[L - 1] && r[L] >= r[L + 1]) { bl = L;  break; }
    if (bl < 0) return -1;
    const double a = r[bl - 1], b = r[bl], c = r[bl + 1], den = a - 2.0 * b + c;
    const double L = bl + (std::fabs(den) > 1e-12 ? 0.5 * (a - c) / den : 0.0);
    const double f = (double)rate / L;
    const int m = (int)std::lround(69.0 + 12.0 * std::log2(f / 440.0));
    return m >= 0 && m <= 127 ? m : -1;
}

// A recording has silence before the sound and after it. The part that holds sound, in seconds: it starts a little before the first sound and ends a little after the last
// (so the end of a decay is not cut). false when the sound is silent.
inline bool trim_silence(const Data& d, int rate, double& start_s, double& end_s) {
    const size_t n = d.frames();
    if (n < 16 || rate <= 0) return false;
    float pk = 0.0f;
    for (size_t i = 0; i < n; ++i) pk = std::max(pk, std::max(std::fabs(d.pcm[2 * i]), std::fabs(d.pcm[2 * i + 1])));
    if (pk < 1e-4f) return false;
    const float t0 = std::max(0.004f, 0.03f * pk), t1 = std::max(0.002f, 0.005f * pk);
    size_t i0 = 0, i1 = n - 1;
    while (i0 < n && std::max(std::fabs(d.pcm[2 * i0]), std::fabs(d.pcm[2 * i0 + 1])) < t0) ++i0;
    while (i1 > i0 && std::max(std::fabs(d.pcm[2 * i1]), std::fabs(d.pcm[2 * i1 + 1])) < t1) --i1;
    if (i0 >= n) return false;
    start_s = std::max(0.0, (double)i0 / rate - 0.010);
    end_s = std::min((double)n / rate, (double)i1 / rate + 0.030);
    return end_s > start_s + 0.02;
}

}  // namespace smp
