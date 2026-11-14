// Sound effects for the master bus (header-only, no dependencies, so they can be tested on their own).
//
//   Reverb    a stereo Freeverb: 8 comb + 4 all-pass filters per side, with pre-delay.
//   Chorus    a stereo chorus: three slowly modulated delay lines per side.
//   Delay     a stereo echo (free time or a note length at the song's tempo, feedback, damping, ping-pong).
//   Eq        up to 8 biquad bands (peak, shelves, low cut, high cut) and the response curve for the graph.
//   spectrum  a Hann-windowed FFT for the spectrum display.
//
// Reverb and Chorus are "send" effects: they take the sum of what the channels send them (an interleaved stereo bus) and ADD
// their wet sound to the output. All of them give the same result however the audio is cut into blocks, so the live engine
// and the WAV export sound alike. None of them allocates while processing.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace fx {

constexpr float PI = 3.14159265358979f;

// ------------------------------------------------------------------ Reverb

struct ReverbParams {
    float size = 0.55f;          // 0..1: room size (how long the tail rings)
    float damp = 0.45f;          // 0..1: how fast the highs die away in the tail
    float width = 1.0f;          // 0..1: 0 = mono tail, 1 = full stereo
    float predelay_ms = 10.0f;   // 0..100
    float mix = 0.35f;           // 0..1: level of the reverb returned to the output
    bool operator==(const ReverbParams& o) const { return size == o.size && damp == o.damp && width == o.width && predelay_ms == o.predelay_ms && mix == o.mix; }
};

// How long the reverb tail rings: the time for the low frequencies to fall by 60 dB, plus the pre-delay (the highs die sooner
// when DAMP is up). From the feedback of the 8 comb filters (Freeverb: 0.70 .. 0.98) and their average length.
inline float reverb_tail_seconds(const ReverbParams& p) {
    const float fb = 0.7f + 0.28f * std::clamp(p.size, 0.0f, 1.0f);
    const float comb_s = 1378.0f / 44100.0f;                                  // the average of the comb lengths, in seconds
    const float loops = 3.0f / -std::log10(fb);                               // round trips until -60 dB
    return loops * comb_s + std::clamp(p.predelay_ms, 0.0f, 100.0f) * 0.001f;
}

class Reverb {
public:
    Reverb() { set_rate(44100.0f);  set(ReverbParams{}); }
    // The delay lengths are Freeverb's tunings at 44.1 kHz, scaled to the engine's rate so the room sounds the same. Allocates: call before the audio runs.
    void set_rate(float sr) {
        static const int comb_len[NC] = { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 };
        static const int ap_len[NA]   = { 556, 441, 341, 225 };
        rate_ = std::clamp(sr, 8000.0f, 192000.0f);
        const float k = rate_ / 44100.0f;
        auto sc = [&](int n) { return std::max(1, (int)std::lround((float)n * k)); };
        const int spread = sc(SPREAD);
        for (int i = 0; i < NC; ++i) { comb_[0][i].init(sc(comb_len[i]));  comb_[1][i].init(sc(comb_len[i]) + spread); }
        for (int i = 0; i < NA; ++i) { ap_[0][i].init(sc(ap_len[i]));      ap_[1][i].init(sc(ap_len[i]) + spread); }
        max_pre_ = (int)std::lround(0.1f * rate_) + 1;                         // pre-delay up to 100 ms
        pre_.assign((size_t)max_pre_ + 1, 0.0f);
        pre_i_ = 0;
        set(p_);
    }
    void set(const ReverbParams& p) {
        p_ = p;
        feedback_ = 0.7f + 0.28f * std::clamp(p.size, 0.0f, 1.0f);
        damp1_ = 0.4f * std::clamp(p.damp, 0.0f, 1.0f);
        const float w = std::clamp(p.width, 0.0f, 1.0f);
        wet1_ = 0.5f * w + 0.5f;  wet2_ = 0.5f * (1.0f - w);
        pre_n_ = std::clamp((int)std::lround(p.predelay_ms * 0.001f * rate_), 0, max_pre_);
        mix_ = std::clamp(p.mix, 0.0f, 1.0f);
    }
    void clear() {
        for (int s = 0; s < 2; ++s) { for (auto& c : comb_[s]) c.clear();  for (auto& a : ap_[s]) a.clear(); }
        std::fill(pre_.begin(), pre_.end(), 0.0f);
        pre_i_ = 0;
    }
    // bus: interleaved stereo, `frames` frames: the sum of the channels' sends. The wet sound is ADDED to out (same layout).
    void process(const float* bus, float* out, int frames) {
        for (int i = 0; i < frames; ++i) {
            float in = (bus[2 * i] + bus[2 * i + 1]) * IN_GAIN;
            if (pre_n_ > 0) {                                           // pre-delay: a ring of pre_n_ + 1 samples
                pre_[pre_i_] = in;
                int r = pre_i_ - pre_n_;  if (r < 0) r += pre_n_ + 1;
                in = pre_[r];
                if (++pre_i_ > pre_n_) pre_i_ = 0;
            }
            float l = 0.0f, r = 0.0f;
            for (int c = 0; c < NC; ++c) { l += comb_[0][c].tick(in, feedback_, damp1_);  r += comb_[1][c].tick(in, feedback_, damp1_); }
            for (int a = 0; a < NA; ++a) { l = ap_[0][a].tick(l);  r = ap_[1][a].tick(r); }
            out[2 * i]     += mix_ * WET_GAIN * (l * wet1_ + r * wet2_);
            out[2 * i + 1] += mix_ * WET_GAIN * (r * wet1_ + l * wet2_);
        }
    }
    const ReverbParams& params() const { return p_; }

private:
    static constexpr int NC = 8, NA = 4, SPREAD = 23;
    static constexpr float IN_GAIN = 0.015f, WET_GAIN = 3.0f;
    struct Comb {
        std::vector<float> b;  int i = 0;  float store = 0.0f;
        void init(int n) { b.assign((size_t)n, 0.0f); }
        void clear() { std::fill(b.begin(), b.end(), 0.0f); i = 0; store = 0.0f; }
        float tick(float in, float fb, float d1) {
            const float o = b[(size_t)i];
            store = o * (1.0f - d1) + store * d1;
            if (std::fabs(store) < 1.0e-20f) store = 0.0f;               // no denormals in a dying tail
            b[(size_t)i] = in + store * fb;
            if (++i >= (int)b.size()) i = 0;
            return o;
        }
    };
    struct Allpass {
        std::vector<float> b;  int i = 0;
        void init(int n) { b.assign((size_t)n, 0.0f); }
        void clear() { std::fill(b.begin(), b.end(), 0.0f); i = 0; }
        float tick(float in) {
            const float d = b[(size_t)i];
            const float o = d - in;
            b[(size_t)i] = in + d * 0.5f;
            if (++i >= (int)b.size()) i = 0;
            return o;
        }
    };
    Comb comb_[2][NC];
    Allpass ap_[2][NA];
    std::vector<float> pre_;  int pre_i_ = 0, pre_n_ = 0, max_pre_ = 4411;
    float rate_ = 44100.0f;
    ReverbParams p_;
    float feedback_ = 0.84f, damp1_ = 0.2f, wet1_ = 1.0f, wet2_ = 0.0f, mix_ = 0.3f;
};

// ------------------------------------------------------------------ Chorus

struct ChorusParams {
    float rate = 0.8f;      // Hz, 0.1 .. 5
    float depth = 0.5f;     // 0..1
    float mix = 0.5f;       // 0..1: level of the chorus returned to the output
    bool operator==(const ChorusParams& o) const { return rate == o.rate && depth == o.depth && mix == o.mix; }
};

class Chorus {
public:
    Chorus() { clear();  set(ChorusParams{}); }
    void set_rate(float sr) { rate_ = std::clamp(sr, 8000.0f, 96000.0f);  set(p_); }      // the delay line holds 2048 frames: enough up to 96 kHz
    void set(const ChorusParams& p) {
        p_ = p;
        inc_ = std::clamp(p.rate, 0.05f, 10.0f) / rate_;
        depth_ = std::clamp(p.depth, 0.0f, 1.0f);
        mix_ = std::clamp(p.mix, 0.0f, 1.0f);
    }
    void clear() { std::memset(buf_, 0, sizeof buf_);  w_ = 0;  phase_ = 0.0f; }
    void process(const float* bus, float* out, int frames) {
        for (int i = 0; i < frames; ++i) {
            buf_[0][w_] = bus[2 * i];  buf_[1][w_] = bus[2 * i + 1];
            float wet[2] = { 0.0f, 0.0f };
            for (int side = 0; side < 2; ++side)
                for (int v = 0; v < VOICES; ++v) {
                    float ph = phase_ + (float)v / (float)VOICES + 0.25f * (float)side;       // the sides are a quarter turn apart: wide
                    ph -= std::floor(ph);
                    const float d = (BASE_MS + depth_ * DEPTH_MS * std::sin(2.0f * PI * ph)) * 0.001f * rate_;
                    float rp = (float)w_ - d;
                    if (rp < 0.0f) rp += (float)N;
                    const int i0 = (int)rp;  const float fr = rp - (float)i0;
                    const int i1 = i0 + 1 >= N ? 0 : i0 + 1;
                    wet[side] += buf_[side][i0] * (1.0f - fr) + buf_[side][i1] * fr;
                }
            out[2 * i]     += mix_ * wet[0] * (1.0f / VOICES);
            out[2 * i + 1] += mix_ * wet[1] * (1.0f / VOICES);
            if (++w_ >= N) w_ = 0;
            phase_ += inc_;  if (phase_ >= 1.0f) phase_ -= 1.0f;
        }
    }
    const ChorusParams& params() const { return p_; }

private:
    static constexpr int N = 2048, VOICES = 3;          // 2048 frames = 46 ms of delay line
    static constexpr float BASE_MS = 14.0f, DEPTH_MS = 8.0f;
    float buf_[2][N];
    int w_ = 0;
    float phase_ = 0.0f, inc_ = 0.0f, depth_ = 0.5f, mix_ = 0.5f, rate_ = 44100.0f;
    ChorusParams p_;
};

// ------------------------------------------------------------------ Delay (echo)

// Note lengths for the tempo-synced delay, in quarter notes. The numbers are saved in projects: new ones only go at the end.
constexpr int DELAY_DIV_COUNT = 9;
inline const char* delay_div_name(int i) {
    static const char* n[DELAY_DIV_COUNT] = { "1/2", "1/4", "1/4 dotted", "1/8", "1/8 dotted", "1/8 triplet", "1/16", "1/16 dotted", "1/16 triplet" };
    return n[std::clamp(i, 0, DELAY_DIV_COUNT - 1)];
}
inline float delay_div_quarters(int i) {
    static const float q[DELAY_DIV_COUNT] = { 2.0f, 1.0f, 1.5f, 0.5f, 0.75f, 1.0f / 3.0f, 0.25f, 0.375f, 1.0f / 6.0f };
    return q[std::clamp(i, 0, DELAY_DIV_COUNT - 1)];
}

struct DelayParams {
    bool  sync = true;           // true: one repeat lasts `div` (a note length at the song's tempo); false: time_ms
    int   div = 4;               // index into delay_div_*: 4 = 1/8 dotted
    float time_ms = 375.0f;      // 10..2000, when not synced
    float feedback = 0.4f;       // 0..0.95: how much of each repeat comes back
    float damp = 0.3f;           // 0..1: how fast the highs die away in the repeats
    bool  pingpong = false;      // the repeats bounce left, right, left ...
    float mix = 0.35f;           // 0..1: level of the delay returned to the output
    bool operator==(const DelayParams& o) const { return sync == o.sync && div == o.div && time_ms == o.time_ms && feedback == o.feedback && damp == o.damp && pingpong == o.pingpong && mix == o.mix; }
};

// How long the repeats last after the input stops: the time for them to fall by 60 dB (seconds), for a repeat time of t seconds.
inline float delay_tail_seconds(const DelayParams& p, float t) {
    const float fb = std::clamp(p.feedback, 0.05f, 0.95f);
    return std::min(12.0f, t * (3.0f / -std::log10(fb)) + 0.1f);
}

class Delay {
public:
    static constexpr float MAX_SECONDS = 3.0f;           // the longest repeat time (1/2 note at 40 BPM)
    Delay() { set_rate(44100.0f);  set(DelayParams{}); }
    // Allocates: call before the audio runs.
    void set_rate(float sr) {
        rate_ = std::clamp(sr, 8000.0f, 192000.0f);
        n_ = (int)(MAX_SECONDS * rate_) + 4;
        buf_[0].assign((size_t)n_, 0.0f);  buf_[1].assign((size_t)n_, 0.0f);
        w_ = 0;  lp_[0] = lp_[1] = 0.0f;  cur_ = -1.0f;
        set(p_);
    }
    void set(const DelayParams& p) {
        p_ = p;
        fb_ = std::clamp(p.feedback, 0.0f, 0.95f);
        k_ = 1.0f - 0.85f * std::clamp(p.damp, 0.0f, 1.0f);            // the one-pole low-pass in the repeats: 1 = open
        mix_ = std::clamp(p.mix, 0.0f, 1.0f);
        slew_ = 1.0f - std::exp(-1.0f / (0.05f * rate_));              // a new time glides in over about 50 ms (no click)
    }
    // The repeat time, in frames (the caller turns the note length / the milliseconds into this, at the tempo of the moment).
    void set_time(float frames) {
        target_ = std::clamp(frames, 16.0f, (float)(n_ - 4));
        if (cur_ < 0.0f) cur_ = target_;
    }
    void clear() { std::fill(buf_[0].begin(), buf_[0].end(), 0.0f);  std::fill(buf_[1].begin(), buf_[1].end(), 0.0f);  w_ = 0;  lp_[0] = lp_[1] = 0.0f;  cur_ = -1.0f; }
    void process(const float* bus, float* out, int frames) {
        if (cur_ < 0.0f) cur_ = target_;
        for (int i = 0; i < frames; ++i) {
            cur_ += (target_ - cur_) * slew_;
            float rp = (float)w_ - cur_;
            if (rp < 0.0f) rp += (float)n_;
            const int i0 = (int)rp;  const float fr = rp - (float)i0;
            const int i1 = i0 + 1 >= n_ ? 0 : i0 + 1;
            const float yl = buf_[0][(size_t)i0] * (1.0f - fr) + buf_[0][(size_t)i1] * fr;
            const float yr = buf_[1][(size_t)i0] * (1.0f - fr) + buf_[1][(size_t)i1] * fr;
            lp_[0] += (yl - lp_[0]) * k_;  lp_[1] += (yr - lp_[1]) * k_;
            if (std::fabs(lp_[0]) < 1e-20f) lp_[0] = 0.0f;
            if (std::fabs(lp_[1]) < 1e-20f) lp_[1] = 0.0f;
            const float il = bus[2 * i], ir = bus[2 * i + 1];
            if (p_.pingpong) {                                          // the input enters the left line; each repeat crosses to the other side
                buf_[0][(size_t)w_] = 0.5f * (il + ir) + fb_ * lp_[1];
                buf_[1][(size_t)w_] = fb_ * lp_[0];
            } else {
                buf_[0][(size_t)w_] = il + fb_ * lp_[0];
                buf_[1][(size_t)w_] = ir + fb_ * lp_[1];
            }
            out[2 * i] += mix_ * yl;  out[2 * i + 1] += mix_ * yr;
            if (++w_ >= n_) w_ = 0;
        }
    }
    const DelayParams& params() const { return p_; }

private:
    std::vector<float> buf_[2];
    int n_ = 0, w_ = 0;
    float rate_ = 44100.0f, cur_ = -1.0f, target_ = 16384.0f, fb_ = 0.4f, k_ = 1.0f, mix_ = 0.35f, slew_ = 0.0004f, lp_[2] = { 0.0f, 0.0f };
    DelayParams p_;
};

// ------------------------------------------------------------------ Equalizer

constexpr int EQ_MAX_BANDS = 8, EQ_MIN_BANDS = 3;
constexpr float EQ_FMIN = 20.0f, EQ_FMAX = 20000.0f, EQ_GAIN_MAX = 18.0f, EQ_Q_MIN = 0.1f, EQ_Q_MAX = 10.0f;
// The numbers are saved in projects: new types only go at the end (before EQ_TYPE_COUNT), never in the middle.
enum EqType { EQ_PEAK = 0, EQ_LOW_SHELF, EQ_HIGH_SHELF, EQ_LOW_CUT, EQ_HIGH_CUT,
              EQ_NOTCH, EQ_BAND_PASS, EQ_ALL_PASS, EQ_LOW_CUT_24, EQ_HIGH_CUT_24, EQ_TYPE_COUNT };
inline const char* eq_type_name(int t) {
    static const char* n[EQ_TYPE_COUNT] = { "Peak", "Low shelf", "High shelf", "Low cut 12 dB", "High cut 12 dB",
                                            "Notch", "Band pass", "All pass", "Low cut 24 dB", "High cut 24 dB" };
    return n[std::clamp(t, 0, (int)EQ_TYPE_COUNT - 1)];
}
inline bool eq_type_has_gain(int t) { return t == EQ_PEAK || t == EQ_LOW_SHELF || t == EQ_HIGH_SHELF; }
inline bool eq_type_has_q(int t) { return t != EQ_LOW_CUT_24 && t != EQ_HIGH_CUT_24; }      // the 24 dB cuts have a fixed (Butterworth) shape
inline bool eq_type_two_stage(int t) { return t == EQ_LOW_CUT_24 || t == EQ_HIGH_CUT_24; }  // two filters in a row
// What a type does, for tooltips and the help text.
inline const char* eq_type_help(int t) {
    switch (t) {
        case EQ_PEAK:        return "Peak: raises or lowers a band around the frequency (Q = how narrow).";
        case EQ_LOW_SHELF:   return "Low shelf: raises or lowers everything below the frequency.";
        case EQ_HIGH_SHELF:  return "High shelf: raises or lowers everything above the frequency.";
        case EQ_LOW_CUT:     return "Low cut 12 dB: removes the low end below the frequency (12 dB per octave; Q adds a bump at the edge).";
        case EQ_HIGH_CUT:    return "High cut 12 dB: removes the top above the frequency (12 dB per octave; Q adds a bump at the edge).";
        case EQ_NOTCH:       return "Notch: cuts a very narrow band completely (hum, a ringing note). Higher Q = narrower.";
        case EQ_BAND_PASS:   return "Band pass: keeps only a band around the frequency (Q = how narrow) and removes the rest.";
        case EQ_ALL_PASS:    return "All pass: the loudness stays the same, only the phase turns. Rarely wanted alone; it changes how bands add up.";
        case EQ_LOW_CUT_24:  return "Low cut 24 dB: a steeper low cut (24 dB per octave, no bump).";
        case EQ_HIGH_CUT_24: return "High cut 24 dB: a steeper high cut (24 dB per octave, no bump).";
    }
    return "";
}

struct EqBand {
    int type = EQ_PEAK;
    float freq = 1000.0f, gain = 0.0f, q = 1.0f;
    bool operator==(const EqBand& o) const { return type == o.type && freq == o.freq && gain == o.gain && q == o.q; }
};

struct EqParams {
    bool on = false;
    int bands = 5;                          // how many of b[] are in use (EQ_MIN_BANDS .. EQ_MAX_BANDS)
    EqBand b[EQ_MAX_BANDS];
    EqParams() { reset(); }
    // The 5 default bands run from low to high (low shelf, three peaks, high shelf); bands 6 to 8 are the ones added after that.
    static EqBand default_band(int i) {
        static const EqBand d[EQ_MAX_BANDS] = {
            { EQ_LOW_SHELF, 100.0f, 0.0f, 0.71f },  { EQ_PEAK, 250.0f, 0.0f, 1.0f },         { EQ_PEAK, 1000.0f, 0.0f, 1.0f },
            { EQ_PEAK, 4000.0f, 0.0f, 1.0f },       { EQ_HIGH_SHELF, 8000.0f, 0.0f, 0.71f }, { EQ_PEAK, 500.0f, 0.0f, 1.0f },
            { EQ_PEAK, 2000.0f, 0.0f, 1.0f },       { EQ_PEAK, 12000.0f, 0.0f, 1.0f } };
        return d[std::clamp(i, 0, EQ_MAX_BANDS - 1)];
    }
    void reset() { on = false; bands = 5; for (int i = 0; i < EQ_MAX_BANDS; ++i) b[i] = default_band(i); }
    void clamp() {
        bands = std::clamp(bands, (int)EQ_MIN_BANDS, (int)EQ_MAX_BANDS);
        for (auto& k : b) {
            k.type = std::clamp(k.type, 0, (int)EQ_TYPE_COUNT - 1);
            k.freq = std::clamp(k.freq, EQ_FMIN, EQ_FMAX);
            k.gain = std::clamp(k.gain, -EQ_GAIN_MAX, EQ_GAIN_MAX);
            k.q    = std::clamp(k.q, EQ_Q_MIN, EQ_Q_MAX);
        }
    }
    bool operator==(const EqParams& o) const {
        if (on != o.on || bands != o.bands) return false;
        for (int i = 0; i < EQ_MAX_BANDS; ++i) if (!(b[i] == o.b[i])) return false;
        return true;
    }
};

struct BiquadCoef { float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; bool active = false; };

// The filters without gain: 0 low cut, 1 high cut, 2 notch, 3 band pass, 4 all pass (RBJ "Audio EQ Cookbook", second order).
inline BiquadCoef eq_pass_coef(int kind, float freq, float q, float sr) {
    BiquadCoef c;
    const float f = std::clamp(freq, EQ_FMIN, std::min(EQ_FMAX, 0.45f * sr));
    const float w0 = 2.0f * PI * f / sr, cw = std::cos(w0), sw = std::sin(w0), al = sw / (2.0f * q);
    float b0, b1, b2;
    switch (kind) {
        case 0:  b0 = (1 + cw) / 2;  b1 = -(1 + cw);  b2 = (1 + cw) / 2;  break;      // low cut = high-pass
        case 1:  b0 = (1 - cw) / 2;  b1 = 1 - cw;     b2 = (1 - cw) / 2;  break;      // high cut = low-pass
        case 2:  b0 = 1;             b1 = -2 * cw;    b2 = 1;             break;      // notch
        case 3:  b0 = al;            b1 = 0;          b2 = -al;           break;      // band pass (peak gain 0 dB)
        default: b0 = 1 - al;        b1 = -2 * cw;    b2 = 1 + al;        break;      // all pass
    }
    const float a0 = 1 + al;
    c.b0 = b0 / a0;  c.b1 = b1 / a0;  c.b2 = b2 / a0;  c.a1 = -2 * cw / a0;  c.a2 = (1 - al) / a0;  c.active = true;
    return c;
}

// 24 dB per octave = two 12 dB filters in a row with the Q values of a 4th-order Butterworth filter.
constexpr float EQ_BUTTER4_Q1 = 0.5412f, EQ_BUTTER4_Q2 = 1.3066f;

// RBJ "Audio EQ Cookbook" filters. A peak or shelf with no gain does nothing, so it is skipped (inactive).
// eq_coef is a band's (first) filter, eq_coef2 its second one (only the 24 dB cuts have one).
inline BiquadCoef eq_coef(const EqBand& k, float sr) {
    BiquadCoef c;
    const float f = std::clamp(k.freq, EQ_FMIN, std::min(EQ_FMAX, 0.45f * sr));
    const float q = std::clamp(k.q, EQ_Q_MIN, EQ_Q_MAX);
    const float w0 = 2.0f * PI * f / sr, cw = std::cos(w0), sw = std::sin(w0);
    float b0, b1, b2, a0, a1, a2;
    if (k.type == EQ_PEAK) {
        if (std::fabs(k.gain) < 0.005f) return c;
        const float A = std::pow(10.0f, k.gain / 40.0f), al = sw / (2.0f * q);
        b0 = 1 + al * A;  b1 = -2 * cw;  b2 = 1 - al * A;  a0 = 1 + al / A;  a1 = -2 * cw;  a2 = 1 - al / A;
    } else if (k.type == EQ_LOW_SHELF || k.type == EQ_HIGH_SHELF) {
        if (std::fabs(k.gain) < 0.005f) return c;
        const float A = std::pow(10.0f, k.gain / 40.0f), al = sw / (2.0f * q), t = 2.0f * std::sqrt(A) * al;
        if (k.type == EQ_LOW_SHELF) {
            b0 = A * ((A + 1) - (A - 1) * cw + t);  b1 = 2 * A * ((A - 1) - (A + 1) * cw);  b2 = A * ((A + 1) - (A - 1) * cw - t);
            a0 = (A + 1) + (A - 1) * cw + t;        a1 = -2 * ((A - 1) + (A + 1) * cw);     a2 = (A + 1) + (A - 1) * cw - t;
        } else {
            b0 = A * ((A + 1) + (A - 1) * cw + t);  b1 = -2 * A * ((A - 1) + (A + 1) * cw); b2 = A * ((A + 1) + (A - 1) * cw - t);
            a0 = (A + 1) - (A - 1) * cw + t;        a1 = 2 * ((A - 1) - (A + 1) * cw);      a2 = (A + 1) - (A - 1) * cw - t;
        }
    } else {
        switch (k.type) {
            case EQ_LOW_CUT:     return eq_pass_coef(0, f, q, sr);
            case EQ_HIGH_CUT:    return eq_pass_coef(1, f, q, sr);
            case EQ_NOTCH:       return eq_pass_coef(2, f, q, sr);
            case EQ_BAND_PASS:   return eq_pass_coef(3, f, q, sr);
            case EQ_ALL_PASS:    return eq_pass_coef(4, f, q, sr);
            case EQ_LOW_CUT_24:  return eq_pass_coef(0, f, EQ_BUTTER4_Q1, sr);
            case EQ_HIGH_CUT_24: return eq_pass_coef(1, f, EQ_BUTTER4_Q1, sr);
            default:             return c;
        }
    }
    c.b0 = b0 / a0;  c.b1 = b1 / a0;  c.b2 = b2 / a0;  c.a1 = a1 / a0;  c.a2 = a2 / a0;  c.active = true;
    return c;
}
inline BiquadCoef eq_coef2(const EqBand& k, float sr) {
    if (!eq_type_two_stage(k.type)) return BiquadCoef();
    return eq_pass_coef(k.type == EQ_LOW_CUT_24 ? 0 : 1, k.freq, EQ_BUTTER4_Q2, sr);
}

// Gain of one filter at frequency f, in dB.
inline float eq_mag_db(const BiquadCoef& c, float f, float sr) {
    if (!c.active) return 0.0f;
    const float w = 2.0f * PI * f / sr;
    const float cw = std::cos(w), sw = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
    const float nr = c.b0 + c.b1 * cw + c.b2 * c2, ni = -(c.b1 * sw + c.b2 * s2);
    const float dr = 1 + c.a1 * cw + c.a2 * c2,     di = -(c.a1 * sw + c.a2 * s2);
    const float n = nr * nr + ni * ni, d = dr * dr + di * di;
    return 10.0f * std::log10(std::max(n, 1.0e-20f) / std::max(d, 1.0e-20f));
}

// The response of one band (both of its filters) at frequency f, in dB.
inline float eq_band_db(const EqBand& k, float f, float sr) {
    return eq_mag_db(eq_coef(k, sr), f, sr) + eq_mag_db(eq_coef2(k, sr), f, sr);
}

// The response of the whole equalizer at frequency f, in dB (0 when it is off).
inline float eq_total_db(const EqParams& p, float f, float sr) {
    if (!p.on) return 0.0f;
    float db = 0.0f;
    for (int i = 0; i < p.bands; ++i) db += eq_band_db(p.b[i], f, sr);
    return db;
}

class Eq {
public:
    void set(const EqParams& p, float sr) {
        on_ = p.on;
        n_ = std::clamp(p.bands, (int)EQ_MIN_BANDS, (int)EQ_MAX_BANDS);
        for (int i = 0; i < n_; ++i) { c_[i] = eq_coef(p.b[i], sr);  c2_[i] = eq_coef2(p.b[i], sr); }   // the filters' memory is kept: a moving band doesn't click
    }
    bool active() const { return on_; }
    void clear() { std::memset(z_, 0, sizeof z_); }
    void process(float* io, int frames) {                              // interleaved stereo, in place
        if (!on_) return;
        for (int i = 0; i < n_; ++i)
            for (int st = 0; st < 2; ++st) {                            // a band's first filter, then its second one (24 dB cuts)
                const BiquadCoef& c = st == 0 ? c_[i] : c2_[i];
                if (!c.active) continue;
                for (int ch = 0; ch < 2; ++ch) {                        // transposed direct form II
                    float z1 = z_[i][st][ch][0], z2 = z_[i][st][ch][1];
                    for (int k = 0; k < frames; ++k) {
                        const float x = io[2 * k + ch];
                        const float y = c.b0 * x + z1;
                        z1 = c.b1 * x - c.a1 * y + z2;
                        z2 = c.b2 * x - c.a2 * y;
                        io[2 * k + ch] = y;
                    }
                    z_[i][st][ch][0] = std::fabs(z1) < 1.0e-20f ? 0.0f : z1;
                    z_[i][st][ch][1] = std::fabs(z2) < 1.0e-20f ? 0.0f : z2;
                }
            }
    }
private:
    bool on_ = false;
    int n_ = 5;
    BiquadCoef c_[EQ_MAX_BANDS], c2_[EQ_MAX_BANDS];
    float z_[EQ_MAX_BANDS][2][2][2] = {};                               // band, filter, channel, memory
};

// ------------------------------------------------------------------ Spectrum

constexpr int SPECTRUM_N = 4096;                  // samples per analysis; the display has SPECTRUM_N / 2 bins

// x: SPECTRUM_N samples (oldest first). out_db: SPECTRUM_N / 2 magnitudes in dB, where a full-scale sine reads about 0 dB.
inline void spectrum_db(const float* x, float* out_db) {
    static float re[SPECTRUM_N], im[SPECTRUM_N], win[SPECTRUM_N];
    static bool init = false;
    static float wsum = 1.0f;
    if (!init) {
        wsum = 0.0f;
        for (int i = 0; i < SPECTRUM_N; ++i) { win[i] = 0.5f - 0.5f * std::cos(2.0f * PI * (float)i / (float)SPECTRUM_N);  wsum += win[i]; }
        init = true;
    }
    for (int i = 0; i < SPECTRUM_N; ++i) { re[i] = x[i] * win[i];  im[i] = 0.0f; }
    for (int i = 1, j = 0; i < SPECTRUM_N; ++i) {                       // bit reversal
        int bit = SPECTRUM_N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { std::swap(re[i], re[j]);  std::swap(im[i], im[j]); }
    }
    for (int len = 2; len <= SPECTRUM_N; len <<= 1) {                   // radix-2 FFT
        const float ang = -2.0f * PI / (float)len;
        const float wr = std::cos(ang), wi = std::sin(ang);
        for (int i = 0; i < SPECTRUM_N; i += len) {
            float cr = 1.0f, ci = 0.0f;
            for (int k = 0; k < len / 2; ++k) {
                const int a = i + k, b = i + k + len / 2;
                const float tr = re[b] * cr - im[b] * ci, ti = re[b] * ci + im[b] * cr;
                re[b] = re[a] - tr;  im[b] = im[a] - ti;
                re[a] += tr;         im[a] += ti;
                const float nr = cr * wr - ci * wi;  ci = cr * wi + ci * wr;  cr = nr;
            }
        }
    }
    const float norm = 2.0f / wsum;                                       // a sine of amplitude 1 -> 1
    for (int k = 0; k < SPECTRUM_N / 2; ++k) {
        const float m = std::sqrt(re[k] * re[k] + im[k] * im[k]) * norm;
        out_db[k] = 20.0f * std::log10(std::max(m, 1.0e-6f));
    }
}

}  // namespace fx
