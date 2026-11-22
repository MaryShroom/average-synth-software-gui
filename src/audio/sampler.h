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
    std::vector<float>   pcm;                       // interleaved stereo float (or, when `mono`, one value per frame)
    std::vector<int16_t> pcm16;                     // the same in 16 bit when `s16` (pcm is empty then): only the pads keep sounds that way, see compact()
    bool mono = false, s16 = false;
    size_t frames() const { const size_t n = s16 ? pcm16.size() : pcm.size();  return mono ? n : n / 2; }
    float tap(size_t i, int c) const {                                       // one side (c = 0 / 1) of frame i, whatever the storage
        const size_t k = mono ? i : 2 * i + (size_t)c;
        return s16 ? (float)pcm16[k] * (1.0f / 32768.0f) : pcm[k];
    }
    float peak() const {                                                      // the largest value on either side
        float pk = 0.0f;
        if (s16) { for (int16_t x : pcm16) pk = std::max(pk, std::fabs((float)x)); return pk * (1.0f / 32768.0f); }
        for (float x : pcm) pk = std::max(pk, std::fabs(x));
        return pk;
    }
    double bytes() const { return (double)pcm.size() * 4.0 + (double)pcm16.size() * 2.0; }
    std::vector<float> to_stereo_float() const {                              // interleaved stereo float copy (for writing the sound out)
        std::vector<float> o(frames() * 2);
        for (size_t i = 0; i < frames(); ++i) { float l, r;  frame(i, l, r);  o[2 * i] = l;  o[2 * i + 1] = r; }
        return o;
    }
    void frame(size_t i, float& l, float& r) const {
        if (s16) {
            constexpr float K = 1.0f / 32768.0f;
            if (mono) l = r = (float)pcm16[i] * K; else { l = (float)pcm16[2 * i] * K;  r = (float)pcm16[2 * i + 1] * K; }
        } else if (mono) l = r = pcm[i];
        else { l = pcm[2 * i];  r = pcm[2 * i + 1]; }
    }
    // A sound whose two sides are identical (a mono file, decoded as stereo) is kept as one side: half the memory. Returns true when it was converted.
    bool make_mono() {
        if (mono || s16 || pcm.empty()) return false;
        for (size_t i = 0; i + 1 < pcm.size(); i += 2) if (pcm[i] != pcm[i + 1]) return false;
        const size_t n = pcm.size() / 2;
        for (size_t i = 0; i < n; ++i) pcm[i] = pcm[2 * i];
        pcm.resize(n);  pcm.shrink_to_fit();  mono = true;
        return true;
    }
    // The pads' storage: one side when both are equal, and 16 bit instead of 32 bit float (a quarter of the memory for a mono sound, half for a stereo one; the
    // rounding noise is at -96 dB, like a CD). Values over full scale are clipped. Not for sounds that anything else reads through `pcm`.
    void compact() {
        make_mono();
        if (s16 || pcm.empty()) return;
        pcm16.resize(pcm.size());
        for (size_t i = 0; i < pcm.size(); ++i) pcm16[i] = (int16_t)std::lrintf(std::clamp(pcm[i] * 32768.0f, -32768.0f, 32767.0f));
        std::vector<float>().swap(pcm);  pcm16.shrink_to_fit();  s16 = true;
    }
};

class Sampler {
public:
    void set_data(int slot, std::shared_ptr<const Data> d) {
        V& v = v_[slot];
        v.data = std::move(d);
        hard_stop(slot);
    }
    bool has_data(int slot) const { return v_[slot].data && v_[slot].data->frames() > 0; }
    void set_sends(int slot, float a1, float a2, float a3, float a4) { const float v[AUX_N] = { a1, a2, a3, a4 };  for (int k = 0; k < AUX_N; ++k) send_[slot][k] = std::clamp(v[k], 0.0f, 1.0f); }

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
    // bus[k] (may be null: that aux is off) is the aux bus k, interleaved stereo like out. fed[k] is set when something was added to it.
    static constexpr int AUX_N = 4;                                                  // the number of aux buses (NUM_AUX in audio.h)
    void render(float* out, int frames, int64_t block_start, bool running, float* const* bus = nullptr, bool* fed = nullptr, float level = 1.0f) {
        float pl = 0.0f, pr = 0.0f;                                                  // the peak of this block, for the Pads strip's meter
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
            const Data& dd = *v.data;
            const size_t n = dd.frames();
            float sg[AUX_N];  bool any_send = false;
            for (int k = 0; k < AUX_N; ++k) { sg[k] = bus && bus[k] ? send_[s][k] : 0.0f;  any_send = any_send || sg[k] > 0.0f; }
            for (int i = first; i < frames; ++i) {
                if (v.pos >= n) {                                                    // the end
                    if (v.mode == LOOP && !v.stopping) v.pos = 0; else { v.state = IDLE;  v.stopping = false;  break; }
                }
                float g = v.gain * level;                                           // (level: the Pads strip's fader, 0 while it is muted)
                if (v.fade_in > 0) { g *= 1.0f - (float)v.fade_in / (float)FADE_IN;  --v.fade_in; }
                if (v.stopping) {
                    v.out_gain -= 1.0f / (float)FADE_OUT;
                    if (v.out_gain <= 0.0f) { v.state = IDLE;  v.stopping = false;  break; }
                    g *= v.out_gain;
                }
                float l, r;  dd.frame(v.pos, l, r);  l *= g;  r *= g;
                out[2 * i] += l;  out[2 * i + 1] += r;
                pl = std::max(pl, std::fabs(l));  pr = std::max(pr, std::fabs(r));
                if (any_send)
                    for (int k = 0; k < AUX_N; ++k)
                        if (sg[k] > 0.0f) { bus[k][2 * i] += l * sg[k];  bus[k][2 * i + 1] += r * sg[k];  if (fed) fed[k] = true; }
                ++v.pos;
            }
            publish(s);
        }
        peak_[0].store(pl, std::memory_order_relaxed);  peak_[1].store(pr, std::memory_order_relaxed);
    }
    float peak(int side) const { return peak_[side & 1].load(std::memory_order_relaxed); }   // of the last block, all pads together

    int   state(int slot) const    { return state_[slot].load(std::memory_order_relaxed); }
    float progress(int slot) const { return progress_[slot].load(std::memory_order_relaxed); }     // 0..1 through the sample while it plays

private:
    std::atomic<float> peak_[2] = { 0.0f, 0.0f };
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
    float send_[SLOTS][AUX_N] = {};                                                 // the amount of each slot that goes to each aux bus (0..1)
    std::atomic<int>   state_[SLOTS] = {};
    std::atomic<float> progress_[SLOTS] = {};
};

}  // namespace smp
