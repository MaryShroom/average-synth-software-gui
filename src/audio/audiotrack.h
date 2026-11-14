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
    int64_t offset = 0;                                 // the first frame of data that plays
    int64_t len = -1;                                   // frames that play (-1 = to the end of data)
};

class Player {
public:
    void set_takes(int ch, std::vector<TakeView> t) { chan_[ch].takes = std::move(t); }
    // The gains (left, right) the live input of the channel (the monitor) plays with: the level and balance like the takes; false = silent (muted, or another channel is soloed).
    bool monitor_gains(int ch, float& gl, float& gr) const {
        const C& c = chan_[ch];
        if (c.mute || c.silent) return false;
        gl = (c.bal > 0.0f ? 1.0f - c.bal : 1.0f);  gr = (c.bal < 0.0f ? 1.0f + c.bal : 1.0f);      // (the level is applied by the mixer, after the channel's equalizer: level())
        return true;
    }
    float level(int ch) const { return chan_[ch].level; }       // 0..2: the fader of the channel. render() and monitor_gains() leave it out: the mixer applies it after the equalizer, so a pre-fader send can be taken before it
    void set_mix(int ch, float level, float balance, bool mute) {
        chan_[ch].level = std::clamp(level, 0.0f, 2.0f);  chan_[ch].bal = std::clamp(balance, -1.0f, 1.0f);  chan_[ch].mute = mute;
    }
    bool any() const { for (const C& c : chan_) if (!c.takes.empty()) return true;  return false; }

    // out: interleaved stereo, `frames` frames. block_start = the clock at the first frame. If the clock jumped inside the block
    // (loop), wrap_index is the frame where it did (else -1) and wrap_to the clock there. peak: loudest sample per channel and side.
    // chbuf (optional): one buffer per channel (stereo, interleaved, `frames` long): that channel's sound is ADDED there instead of to `out`.
    void set_silent(int ch, bool silent) { chan_[ch].silent = silent; }     // another channel is soloed: this one is not heard (mute and solo fade over one block)
    void render(float* out, int frames, int64_t block_start, bool running, int wrap_index, int64_t wrap_to, float peak[CHANNELS][2], int tap_ch = -1, float* tap = nullptr, float* const* chbuf = nullptr) {
        if (!running) { since_ = 0;  for (C& c : chan_) c.pgl = c.pgr = -1.0f;  return; }                                    // stopped: the next start ramps in
        const bool jump = wrap_index >= 0 && wrap_index < frames;
        for (int ch = 0; ch < CHANNELS; ++ch) {
            C& c = chan_[ch];
            if (c.takes.empty()) continue;
            const bool off = c.mute || c.silent;
            const float gl = off ? 0.0f : (c.bal > 0.0f ? 1.0f - c.bal : 1.0f);          // mute, solo and balance here; the level (fader) in the mixer
            const float gr = off ? 0.0f : (c.bal < 0.0f ? 1.0f + c.bal : 1.0f);
            const float g0l = c.pgl < 0.0f ? gl : c.pgl, g0r = c.pgr < 0.0f ? gr : c.pgr;     // the gain of the last block: ramp to the new one, so a mute or solo never clicks
            c.pgl = gl;  c.pgr = gr;
            for (const TakeView& t : c.takes) {
                if (!t.data) continue;
                const int64_t dn = (int64_t)t.data->frames(), off = std::clamp<int64_t>(t.offset, 0, dn);
                const int64_t n = t.len < 0 ? dn - off : std::clamp<int64_t>(t.len, 0, dn - off);
                const float* pcm = t.data->pcm.data() + 2 * off;
                for (int i = 0; i < frames; ++i) {
                    const bool after = jump && i >= wrap_index;
                    const int64_t k = (after ? wrap_to + (i - wrap_index) : block_start + i) - t.start;
                    if (k < 0 || k >= n) continue;
                    float g = 1.0f;
                    if (k < EDGE) g = (float)k / (float)EDGE;                         // the take's own edges
                    else if (n - 1 - k < EDGE) g = (float)(n - 1 - k) / (float)EDGE;
                    const int64_t since = after ? (int64_t)(i - wrap_index) : (int64_t)since_ + i;     // frames since the start or the jump
                    if (since < FADE) g *= (float)since / (float)FADE;
                    const float ramp = (float)i / (float)frames;
                    const float l = pcm[2 * k] * (g0l + (gl - g0l) * ramp) * g, r = pcm[2 * k + 1] * (g0r + (gr - g0r) * ramp) * g;
                    float* o = chbuf && chbuf[ch] ? chbuf[ch] : out;           // chbuf: each channel into a buffer of its own (the caller adds the equalizer and the sends, then mixes it)
                    o[2 * i] += l;  o[2 * i + 1] += r;
                    if (ch == tap_ch && tap) { tap[2 * i] += l;  tap[2 * i + 1] += r; }     // this channel alone, for the Visual tab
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
    struct C { std::vector<TakeView> takes;  float level = 1.0f, bal = 0.0f;  bool mute = false, silent = false;  float pgl = -1.0f, pgr = -1.0f; };
    C chan_[CHANNELS];
    int  since_ = 0;                                    // frames since the clock started or jumped (saturates at FADE)
};

}  // namespace atrk
