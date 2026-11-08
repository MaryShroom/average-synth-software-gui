// Loudness history maths (ITU-R BS.1770 / EBU R128): the audio thread measures 100 ms blocks (audio.h: LoudBlock), this turns them into
// momentary (400 ms), short-term (3 s) and integrated (gated) loudness in LUFS. Header-only.
#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace loud {

constexpr double OFFSET = -0.691;
constexpr double SILENT = -200.0;
constexpr int MOMENTARY_BLOCKS = 4, SHORT_BLOCKS = 30;           // 400 ms and 3 s of 100 ms blocks

// True peak (BS.1770 Annex 2): the sound is oversampled 4 times with a 48-tap interpolating filter (12 taps for each of the 4 phases, a Kaiser-windowed
// sinc) and the largest absolute value of the oversampled signal is the true peak: the level a converter will really reach between the samples.
struct TruePeak {
    static constexpr int PHASES = 4, TAPS = 12;
    float c[PHASES][TAPS];
    float x[TAPS] = {};                                                    // the last samples, newest first
    TruePeak() {
        const double PI = 3.14159265358979323846, BETA = 9.0, N = PHASES * TAPS;
        auto i0 = [](double v) { double s = 1.0, t = 1.0;  for (int k = 1; k < 30; ++k) { t *= (v / (2.0 * k)) * (v / (2.0 * k));  s += t; }  return s; };
        for (int p = 0; p < PHASES; ++p) {
            double sum = 0.0, h[TAPS];
            for (int k = 0; k < TAPS; ++k) {
                const double n = (double)(p + k * PHASES) - N / 2.0, u = n / (double)PHASES;                       // the centre sits on a tap: the 4 points land on the sample times and between them
                const double r = n / (N / 2.0);
                const double w = i0(BETA * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0(BETA);
                h[k] = (std::fabs(u) < 1e-12 ? 1.0 : std::sin(PI * u) / (PI * u)) * w;
                sum += h[k];
            }
            for (int k = 0; k < TAPS; ++k) c[p][k] = (float)(h[k] / sum);                                           // every phase has a gain of 1 at DC
        }
    }
    void reset() { for (float& v : x) v = 0.0f; }
    // Takes one sample, returns the largest absolute value of the 4 oversampled points that belong to it.
    float push(float s) {
        for (int k = TAPS - 1; k > 0; --k) x[k] = x[k - 1];
        x[0] = s;
        float m = 0.0f;
        for (int p = 0; p < PHASES; ++p) {
            float y = 0.0f;
            for (int k = 0; k < TAPS; ++k) y += c[p][k] * x[k];
            m = std::max(m, std::fabs(y));
        }
        return m;
    }
};

// The two filters of BS.1770 for one channel (any sample rate), in double: the audio thread and the live input meter both use them.
struct KWeight {                                                     // the two filters of BS.1770 for one channel (any sample rate), in double
    double sb0, sb1, sb2, sa1, sa2, hb0, hb1, hb2, ha1, ha2;         // high shelf (+4 dB above ~1.7 kHz), then a high pass at 38 Hz
    double s1 = 0, s2 = 0, h1 = 0, h2 = 0;
    void design(double fs) {
        const double PI = 3.14159265358979323846;
        double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        double K = std::tan(PI * f0 / fs), Vh = std::pow(10.0, G / 20.0), Vb = std::pow(Vh, 0.4996667741545416);
        double a0 = 1.0 + K / Q + K * K;
        sb0 = (Vh + Vb * K / Q + K * K) / a0;  sb1 = 2.0 * (K * K - Vh) / a0;  sb2 = (Vh - Vb * K / Q + K * K) / a0;
        sa1 = 2.0 * (K * K - 1.0) / a0;  sa2 = (1.0 - K / Q + K * K) / a0;
        f0 = 38.13547087602444;  Q = 0.5003270373238773;
        K = std::tan(PI * f0 / fs);
        a0 = 1.0 + K / Q + K * K;
        hb0 = 1.0;  hb1 = -2.0;  hb2 = 1.0;
        ha1 = 2.0 * (K * K - 1.0) / a0;  ha2 = (1.0 - K / Q + K * K) / a0;
    }
    void reset() { s1 = s2 = h1 = h2 = 0; }
    double run(double x) {
        const double y = sb0 * x + s1;  s1 = sb1 * x - sa1 * y + s2;  s2 = sb2 * x - sa2 * y;          // transposed direct form II
        const double z = hb0 * y + h1;  h1 = hb1 * y - ha1 * z + h2;  h2 = hb2 * y - ha2 * z;
        return z;
    }
};

inline double to_lufs(double power) { return power > 1e-14 ? OFFSET + 10.0 * std::log10(power) : SILENT; }

struct Meter {
    std::vector<double> cum{ 0.0 };                  // running sum of the block powers (left + right mean squares): cum[i] = sum of the first i blocks
    float peak = 0.0f, max_peak = 0.0f;              // the largest sample of the newest block, and since the reset
    float tpeak = 0.0f, max_tpeak = 0.0f;            // the same for the true peak
    double max_momentary = SILENT, max_short = SILENT;
    double integrated_v = SILENT;
    size_t integrated_at = 0;                        // the block count when integrated_v was computed

    size_t blocks() const { return cum.size() - 1; }
    void reset() { cum.assign(1, 0.0);  peak = max_peak = tpeak = max_tpeak = 0.0f;  max_momentary = max_short = integrated_v = SILENT;  integrated_at = 0; }
    void push(float ms_l, float ms_r, float pk, float tp = -1.0f) {
        cum.push_back(cum.back() + (double)ms_l + (double)ms_r);
        if (tp < 0.0f) tp = pk;                                              // (a caller without a true peak)
        peak = pk;  max_peak = std::max(max_peak, pk);  tpeak = tp;  max_tpeak = std::max(max_tpeak, tp);
        max_momentary = std::max(max_momentary, momentary_at((int)blocks() - 1));
        max_short = std::max(max_short, short_at((int)blocks() - 1));
    }
    // loudness of the n blocks that end with block i (i = 0 is the first block); SILENT until n blocks exist
    double window_at(int i, int n) const {
        if (i + 1 < n) return SILENT;
        return to_lufs((cum[(size_t)i + 1] - cum[(size_t)(i + 1 - n)]) / (double)n);
    }
    double momentary_at(int i) const { return window_at(i, MOMENTARY_BLOCKS); }
    double short_at(int i) const { return window_at(i, SHORT_BLOCKS); }
    double momentary() const { return momentary_at((int)blocks() - 1); }
    double short_term() const { return short_at((int)blocks() - 1); }
    // The gated loudness of everything since the reset: windows of 400 ms every 100 ms, those above -70 LUFS, then those within 10 LU of their average.
    double integrated() {
        if (blocks() == integrated_at) return integrated_v;
        integrated_at = blocks();
        const double abs_thr = std::pow(10.0, (-70.0 - OFFSET) / 10.0);
        double sum = 0.0;  size_t n = 0;
        const int nb = (int)blocks();
        for (int i = MOMENTARY_BLOCKS - 1; i < nb; ++i) {
            const double p = (cum[(size_t)i + 1] - cum[(size_t)(i + 1 - MOMENTARY_BLOCKS)]) / MOMENTARY_BLOCKS;
            if (p > abs_thr) { sum += p;  ++n; }
        }
        if (!n) return integrated_v = SILENT;
        const double rel_thr = std::max(abs_thr, sum / (double)n * 0.1);
        double sum2 = 0.0;  size_t n2 = 0;
        for (int i = MOMENTARY_BLOCKS - 1; i < nb; ++i) {
            const double p = (cum[(size_t)i + 1] - cum[(size_t)(i + 1 - MOMENTARY_BLOCKS)]) / MOMENTARY_BLOCKS;
            if (p > rel_thr) { sum2 += p;  ++n2; }
        }
        return integrated_v = n2 ? to_lufs(sum2 / (double)n2) : SILENT;
    }
};

}   // namespace loud
