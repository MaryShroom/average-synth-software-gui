// Safety limiter for the master output (header-only, no dependencies, so it can be tested on its own).
//
// A look-ahead limiter: the audio is delayed by LOOKAHEAD frames, and when a louder-than-ceiling sample is coming the
// gain is already ramping down by the time it leaves, so there is no hard clipping and no click. The gain climbs back
// slowly (about 150 ms). The output never goes above CEILING, whatever goes in. When disabled it is a plain delay.
//
// Cost: the full look-ahead search only runs while the limiter is working; otherwise a frame is one copy.
#pragma once

#include <algorithm>
#include <cmath>

class Limiter {
public:
    static constexpr int   LOOKAHEAD = 64;        // frames of delay (about 1.5 ms)
    static constexpr float CEILING   = 0.977f;    // -0.2 dBFS

    // Processes interleaved stereo in place. Returns the lowest gain used (1 = the audio was not touched).
    float process(float* io, int frames, bool enabled, int sample_rate) {
        const float release = 1.0f / (0.15f * (float)sample_rate);   // the gain climbs back by this much per frame
        const float slope   = 1.0f / (float)LOOKAHEAD;               // and may fall by at most this much per frame
        float lowest = 1.0f;
        for (int i = 0; i < frames; ++i) {
            const float in_l = io[2 * i], in_r = io[2 * i + 1];
            float need = 1.0f;                                       // the gain this new frame needs on its own
            if (enabled) {
                const float pk = std::max(std::fabs(in_l), std::fabs(in_r));
                if (pk > CEILING) need = CEILING / pk;
            }
            if (need < 1.0f) hot_ = LOOKAHEAD + 1;

            // The frame leaving now is the oldest one (slot pos_). Its gain may not be higher than what it needs itself,
            // nor than what a frame j steps later needs plus the room the gain has to fall in j steps: that makes the
            // fall start in time and keeps it smooth.
            float bound = 1.0f;
            if (hot_ > 0 || gain_ < 1.0f) {
                for (int j = 0; j < LOOKAHEAD; ++j) {
                    int k = pos_ + j;
                    if (k >= LOOKAHEAD) k -= LOOKAHEAD;
                    bound = std::min(bound, need_[k] + (float)j * slope);
                }
            }
            gain_ = std::min(bound, gain_ + release);
            lowest = std::min(lowest, gain_);

            io[2 * i]     = std::clamp(buf_[pos_][0] * gain_, -1.0f, 1.0f);
            io[2 * i + 1] = std::clamp(buf_[pos_][1] * gain_, -1.0f, 1.0f);

            buf_[pos_][0] = in_l;  buf_[pos_][1] = in_r;  need_[pos_] = need;
            if (++pos_ == LOOKAHEAD) pos_ = 0;
            if (hot_ > 0) --hot_;
        }
        return lowest;
    }

    Limiter() { std::fill(need_, need_ + LOOKAHEAD, 1.0f); }

private:
    float buf_[LOOKAHEAD][2] = {};                // the delayed audio
    float need_[LOOKAHEAD];                       // for each of those frames, the gain it needs (1 = nothing)
    float gain_ = 1.0f;
    int   pos_ = 0;                               // the oldest frame, which is also the slot the new one goes into
    int   hot_ = 0;                               // frames left until nothing in the buffer needs a reduction
};
