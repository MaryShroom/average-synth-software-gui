// Plugin delay compensation: a plugin that needs look-ahead answers later than it is asked (its latency). So the sound that does not go
// through it is held back by the same time, and the plugins with less latency are held back by the difference: everything lines up again.
// Used by the live mix (audio.cpp) and by the .wav export (export_audio.cpp). A ring is made before it is first used; process() never allocates.
#pragma once
#include <algorithm>
#include <cstddef>
#include <vector>

namespace pdc {

struct Ring {
    std::vector<float> b;          // interleaved stereo, cap frames
    size_t cap = 0, w = 0;
    bool dirty = false;            // holds sound that is not yet played
    void init(size_t frames) { cap = std::max<size_t>(frames, 2);  b.assign(2 * cap, 0.0f);  w = 0;  dirty = false; }
    void clear() { std::fill(b.begin(), b.end(), 0.0f);  w = 0;  dirty = false; }
    size_t max_delay() const { return cap > 1 ? cap - 1 : 0; }
    // Replaces d (n stereo frames) by the same sound `delay` frames later.
    void process(float* d, int n, size_t delay) {
        if (cap == 0) return;
        if (delay == 0) { if (dirty) clear();  return; }
        delay = std::min(delay, max_delay());
        for (int i = 0; i < n; ++i) {
            b[2 * w] = d[2 * i];  b[2 * w + 1] = d[2 * i + 1];
            const size_t r = (w + cap - delay) % cap;
            d[2 * i] = b[2 * r];  d[2 * i + 1] = b[2 * r + 1];
            w = (w + 1) % cap;
        }
        dirty = true;
    }
};

}  // namespace pdc
