// Playback of recorded audio takes (header-only, no dependencies, so it can be tested on its own).
//
// An audio channel (Rec 1, Rec 2) holds takes: each is a stretch of stereo float audio placed on the song clock (start = the clock frame of its
// first sample). render() ADDS the takes that overlap the block to the buffer it is given, following the song clock the way the audio thread
// moves it: straight on, or with one jump inside the block when the loop wraps. A take fades in / out over a couple of milliseconds at its own
// edges, and after every start or jump, so nothing clicks. The channel has a level, a balance and a mute.
// Not thread-safe by itself: the caller (audio.cpp) holds its audio mutex around every call.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include "sampler.h"             // smp::Data (interleaved stereo float)

namespace atrk {

constexpr int CHANNELS = 2;

struct TakeView {
    int64_t start = 0;                                  // clock frame of the first sample (never negative)
    std::shared_ptr<const smp::Data> data;
};

class Player {
public:
    void set_takes(int ch, std::vector<TakeView> t) { chan_[ch].takes = std::move(t); }
    void set_mix(int ch, float level, float balance, bool mute) {
        chan_[ch].level = std::clamp(level, 0.0f, 2.0f);  chan_[ch].bal = std::clamp(balance, -1.0f, 1.0f);  chan_[ch].mute = mute;
    }
    bool any() const { for (const C& c : chan_) if (!c.takes.empty()) return true;  return false; }

    // out: interleaved stereo, `frames` frames. block_start = the clock at the first frame. If the clock jumped inside the block
    // (loop), wrap_index is the frame where it did (else -1) and wrap_to the clock there. peak: loudest sample per channel and side.
    void render(float* out, int frames, int64_t block_start, bool running, int wrap_index, int64_t wrap_to, float peak[CHANNELS][2]) {
        if (!running) { since_ = 0;  return; }                                    // stopped: the next start ramps in
        const bool jump = wrap_index >= 0 && wrap_index < frames;
        for (int ch = 0; ch < CHANNELS; ++ch) {
            const C& c = chan_[ch];
            if (c.takes.empty()) continue;
            const float gl = c.mute ? 0.0f : c.level * (c.bal > 0.0f ? 1.0f - c.bal : 1.0f);
            const float gr = c.mute ? 0.0f : c.level * (c.bal < 0.0f ? 1.0f + c.bal : 1.0f);
            for (const TakeView& t : c.takes) {
                if (!t.data) continue;
                const int64_t n = (int64_t)t.data->frames();
                const float* pcm = t.data->pcm.data();
                for (int i = 0; i < frames; ++i) {
                    const bool after = jump && i >= wrap_index;
                    const int64_t k = (after ? wrap_to + (i - wrap_index) : block_start + i) - t.start;
                    if (k < 0 || k >= n) continue;
                    float g = 1.0f;
                    if (k < EDGE) g = (float)k / (float)EDGE;                         // the take's own edges
                    else if (n - 1 - k < EDGE) g = (float)(n - 1 - k) / (float)EDGE;
                    const int64_t since = after ? (int64_t)(i - wrap_index) : (int64_t)since_ + i;     // frames since the start or the jump
                    if (since < FADE) g *= (float)since / (float)FADE;
                    const float l = pcm[2 * k] * gl * g, r = pcm[2 * k + 1] * gr * g;
                    out[2 * i] += l;  out[2 * i + 1] += r;
                    peak[ch][0] = std::max(peak[ch][0], std::fabs(l));
                    peak[ch][1] = std::max(peak[ch][1], std::fabs(r));
                }
            }
        }
        since_ = std::min<int64_t>(FADE, jump ? (int64_t)(frames - wrap_index) : (int64_t)since_ + frames);
    }

private:
    static constexpr int EDGE = 96;                     // frames (about 2 ms) of fade at a take's start and end
    static constexpr int FADE = 220;                    // the ramp after a start or a jump (5 ms)
    struct C { std::vector<TakeView> takes;  float level = 1.0f, bal = 0.0f;  bool mute = false; };
    C chan_[CHANNELS];
    int  since_ = 0;                                    // frames since the clock started or jumped (saturates at FADE)
};

}  // namespace atrk
