// Live tempo: guesses the tempo you are playing from the spacing of the notes you play by hand (computer keyboard, MIDI keyboard).
// note_played() is called for every live note (any thread); tempo_detect_estimate() is read by the interface. Nothing here touches the project.
#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <vector>

namespace tempo_detect {

inline double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct State {
    std::mutex m;
    std::vector<double> onsets;                 // the last onsets (seconds); notes within CHORD of each other count as one (a chord)
};
inline State& state() { static State s; return s; }

constexpr double CHORD = 0.045;                 // notes closer than this are one onset
constexpr double PAUSE = 2.5;                   // a longer silence starts a new phrase
constexpr double STALE = 6.0;                   // an estimate older than this is dropped
constexpr size_t MAXON = 16;

inline void note_played(double t = now_s()) {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.m);
    if (!s.onsets.empty()) {
        if (t - s.onsets.back() < CHORD) return;
        if (t - s.onsets.back() > PAUSE) s.onsets.clear();
    }
    s.onsets.push_back(t);
    if (s.onsets.size() > MAXON) s.onsets.erase(s.onsets.begin());
}

// The most likely tempo in BPM (60..180, a half or a double of the real one is folded into that range) or 0 when there is no clear pulse.
// onsets: how many notes it is based on. Needs 5 onsets and a pulse that most of the gaps agree with (rests and eighths are fine).
inline double estimate(double now = now_s(), int* onsets = nullptr) {
    State& s = state();
    std::vector<double> o;
    { std::lock_guard<std::mutex> lock(s.m); o = s.onsets; }
    if (onsets) *onsets = (int)o.size();
    if (o.size() < 5 || now - o.back() > STALE) return 0.0;
    std::vector<double> ioi;
    for (size_t i = 1; i < o.size(); ++i) ioi.push_back(o[i] - o[i - 1]);
    std::vector<double> sorted = ioi;
    std::sort(sorted.begin(), sorted.end());
    const double med = sorted[sorted.size() / 2];
    double best = 0.0;  double best_score = 0.0;
    for (double mult : { 0.5, 1.0, 2.0 }) {                       // the pulse may be the typical gap, half of it (eighths) or double (every other beat)
        const double p = med * mult;
        if (p < 0.2 || p > 2.0) continue;
        int fit = 0;  double sum_p = 0.0;
        for (double g : ioi) {
            const double r = g / p;
            const double k = std::max(1.0, std::round(r));
            if (std::fabs(r - k) < 0.10 * k && k <= 4.0) { ++fit;  sum_p += g / k; }
        }
        if (fit == 0) continue;
        const double score = (double)fit / (double)ioi.size() - (mult == 1.0 ? 0.0 : 0.02);   // prefer the typical gap on a tie
        if (score > best_score) { best_score = score; best = sum_p / fit; }                    // the pulse: the mean of the gaps that fit
    }
    if (best_score < 0.75 || best <= 0.0) return 0.0;
    double bpm = 60.0 / best;
    while (bpm < 60.0) bpm *= 2.0;
    while (bpm >= 180.0) bpm *= 0.5;
    return std::round(bpm * 10.0) / 10.0;
}

} // namespace tempo_detect
