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

inline double to_lufs(double power) { return power > 1e-14 ? OFFSET + 10.0 * std::log10(power) : SILENT; }

struct Meter {
    std::vector<double> cum{ 0.0 };                  // running sum of the block powers (left + right mean squares): cum[i] = sum of the first i blocks
    float peak = 0.0f, max_peak = 0.0f;              // the largest sample of the newest block, and since the reset
    double max_momentary = SILENT, max_short = SILENT;
    double integrated_v = SILENT;
    size_t integrated_at = 0;                        // the block count when integrated_v was computed

    size_t blocks() const { return cum.size() - 1; }
    void reset() { cum.assign(1, 0.0);  peak = max_peak = 0.0f;  max_momentary = max_short = integrated_v = SILENT;  integrated_at = 0; }
    void push(float ms_l, float ms_r, float pk) {
        cum.push_back(cum.back() + (double)ms_l + (double)ms_r);
        peak = pk;  max_peak = std::max(max_peak, pk);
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
