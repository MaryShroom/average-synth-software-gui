// Sample playback for the performance pads (header-only, no dependencies, so it can be tested on its own).
//
// A "slot" is one pad of one bank (bank * 9 + pad). A slot holds a decoded sample (interleaved stereo at the engine's sample rate)
// and can be playing, or armed (waiting for the next beat / bar). Modes:
//   one-shot  plays to the end; pressing it again restarts it
//   hold      plays while the key is down (the release stops it)
//   loop      press to start, press again to stop; it wraps seamlessly
// Starts and stops are faded over a few milliseconds so they do not click. render() ADDS to the buffer it is given, and also adds
// each slot's share (its reverb / chorus send) to the two effect buses it is given.
// Not thread-safe by itself: the caller (audio.cpp) holds its audio mutex around every call. The state_ / progress_ arrays may be read from any thread.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace smp {

constexpr int SLOTS = 27;                          // PAD_BANKS * PAD_COUNT
enum Mode  { ONE_SHOT = 0, HOLD = 1, LOOP = 2 };
enum State { IDLE = 0, ARMED = 1, PLAYING = 2 };

struct Data {
    std::vector<float> pcm;                         // interleaved stereo
    size_t frames() const { return pcm.size() / 2; }
};

class Sampler {
public:
    void set_data(int slot, std::shared_ptr<const Data> d) {
        V& v = v_[slot];
        v.data = std::move(d);
        hard_stop(slot);
    }
    bool has_data(int slot) const { return v_[slot].data && v_[slot].data->frames() > 0; }
    void set_sends(int slot, float rev, float cho) { send_[slot][0] = std::clamp(rev, 0.0f, 1.0f);  send_[slot][1] = std::clamp(cho, 0.0f, 1.0f); }

    // start_frame < 0: at once. Otherwise: when the song clock reaches that frame (arm); render() is told the clock.
    // In LOOP mode a running (or armed) slot is stopped instead. Returns false when there is nothing to play.
    bool press(int slot, int mode, float gain, int64_t start_frame) {
        V& v = v_[slot];
        if (!has_data(slot)) return false;
        if (mode == LOOP && v.state != IDLE) { stop(slot); return true; }
        v.mode = mode;
        v.gain = std::clamp(gain, 0.0f, 2.0f);
        v.stopping = false;
        if (start_frame >= 0) { v.state = ARMED;  v.start_at = start_frame;  publish(slot); }
        else begin(v, slot);
        return true;
    }
    void release(int slot) {                        // key up: only HOLD cares
        V& v = v_[slot];
        if (v.mode == HOLD && v.state != IDLE) stop(slot);
    }
    void stop(int slot) {                           // fade out (a slot that has not started yet is just disarmed)
        V& v = v_[slot];
        if (v.state == ARMED) { v.state = IDLE;  publish(slot);  return; }
        if (v.state == PLAYING) v.stopping = true;
    }
    void stop_all() { for (int i = 0; i < SLOTS; ++i) stop(i); }
    void hard_stop(int slot) { V& v = v_[slot];  v.state = IDLE;  v.stopping = false;  v.pos = 0;  publish(slot); }

    // Adds the playing samples to out (interleaved stereo, `frames` frames). block_start = the song clock at the first frame;
    // running = the transport runs (an armed slot starts at once when it does not: there is no beat to wait for).
    // rev_bus / cho_bus (may be null: that effect is off): interleaved stereo like out. *rev_fed / *cho_fed are set when something was added.
    void render(float* out, int frames, int64_t block_start, bool running, float* rev_bus = nullptr, float* cho_bus = nullptr, bool* rev_fed = nullptr, bool* cho_fed = nullptr) {
        for (int s = 0; s < SLOTS; ++s) {
            V& v = v_[s];
            int first = 0;
            if (v.state == ARMED) {
                if (!running || v.start_at < block_start) first = 0;                 // no clock, or it already passed: now
                else if (v.start_at >= block_start + frames) continue;               // later
                else first = (int)(v.start_at - block_start);
                begin(v, s);
            }
            if (v.state != PLAYING) continue;
            const float* pcm = v.data->pcm.data();
            const size_t n = v.data->frames();
            const float sr = rev_bus ? send_[s][0] : 0.0f, sc = cho_bus ? send_[s][1] : 0.0f;
            for (int i = first; i < frames; ++i) {
                if (v.pos >= n) {                                                    // the end
                    if (v.mode == LOOP && !v.stopping) v.pos = 0; else { v.state = IDLE;  v.stopping = false;  break; }
                }
                float g = v.gain;
                if (v.fade_in > 0) { g *= 1.0f - (float)v.fade_in / (float)FADE_IN;  --v.fade_in; }
                if (v.stopping) {
                    v.out_gain -= 1.0f / (float)FADE_OUT;
                    if (v.out_gain <= 0.0f) { v.state = IDLE;  v.stopping = false;  break; }
                    g *= v.out_gain;
                }
                const float l = pcm[2 * v.pos] * g, r = pcm[2 * v.pos + 1] * g;
                out[2 * i] += l;  out[2 * i + 1] += r;
                if (sr > 0.0f) { rev_bus[2 * i] += l * sr;  rev_bus[2 * i + 1] += r * sr;  if (rev_fed) *rev_fed = true; }
                if (sc > 0.0f) { cho_bus[2 * i] += l * sc;  cho_bus[2 * i + 1] += r * sc;  if (cho_fed) *cho_fed = true; }
                ++v.pos;
            }
            publish(s);
        }
    }

    int   state(int slot) const    { return state_[slot].load(std::memory_order_relaxed); }
    float progress(int slot) const { return progress_[slot].load(std::memory_order_relaxed); }     // 0..1 through the sample while it plays

private:
    static constexpr int FADE_IN = 64, FADE_OUT = 220;                              // frames (1.5 ms, 5 ms)
    struct V {
        std::shared_ptr<const Data> data;
        int   state = IDLE, mode = ONE_SHOT, fade_in = 0;
        bool  stopping = false;
        float gain = 1.0f, out_gain = 1.0f;
        size_t pos = 0;
        int64_t start_at = 0;
    };
    void begin(V& v, int slot) {
        v.state = PLAYING;  v.pos = 0;  v.fade_in = FADE_IN;  v.out_gain = 1.0f;  v.stopping = false;
        publish(slot);
    }
    void publish(int slot) {
        const V& v = v_[slot];
        state_[slot].store(v.state, std::memory_order_relaxed);
        progress_[slot].store(v.state == PLAYING && v.data && v.data->frames() ? (float)v.pos / (float)v.data->frames() : 0.0f, std::memory_order_relaxed);
    }
    V v_[SLOTS];
    float send_[SLOTS][2] = {};                                                     // reverb / chorus amount of each slot (0..1)
    std::atomic<int>   state_[SLOTS] = {};
    std::atomic<float> progress_[SLOTS] = {};
};

}  // namespace smp
