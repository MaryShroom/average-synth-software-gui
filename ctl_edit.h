// Editing a controller lane (a sorted list of CtlEvent) as the Control tab does. Plain functions on a vector, no ImGui and no
// audio, so they are easy to test. A lane is a step function: each value holds until the next event.
#pragma once

#include "synth.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <vector>

// The value in effect at `tick`: the last event at or before it, else `def`.
inline int ctl_value_at(const std::vector<CtlEvent>& l, int64_t tick, int def) {
    auto it = std::upper_bound(l.begin(), l.end(), tick, [](int64_t t, const CtlEvent& e) { return t < e.tick; });
    return it == l.begin() ? def : (it - 1)->value;
}

// The value in effect just before `tick` (events strictly earlier), else `def`.
inline int ctl_value_before(const std::vector<CtlEvent>& l, int64_t tick, int def) {
    auto it = std::lower_bound(l.begin(), l.end(), tick, [](const CtlEvent& e, int64_t t) { return e.tick < t; });
    return it == l.begin() ? def : (it - 1)->value;
}

// Remove every event with t0 <= tick <= t1.
inline void ctl_erase_range(std::vector<CtlEvent>& l, int64_t t0, int64_t t1) {
    auto a = std::lower_bound(l.begin(), l.end(), t0, [](const CtlEvent& e, int64_t t) { return e.tick < t; });
    auto b = std::upper_bound(l.begin(), l.end(), t1, [](int64_t t, const CtlEvent& e) { return t < e.tick; });
    if (a < b) l.erase(a, b);
}

// Set the event at `tick` (replacing the one there, if any), keeping the lane sorted.
inline void ctl_put(std::vector<CtlEvent>& l, int64_t tick, int value) {
    auto it = std::lower_bound(l.begin(), l.end(), tick, [](const CtlEvent& e, int64_t t) { return e.tick < t; });
    if (it != l.end() && it->tick == tick) it->value = value;
    else l.insert(it, CtlEvent{ tick, value });
}

// Freehand drawing: `pts` (tick -> value) replaces everything the mouse touched, which is lo..hi. Events outside stay.
inline std::vector<CtlEvent> ctl_replace_range(const std::vector<CtlEvent>& orig, int64_t lo, int64_t hi, const std::map<int64_t, int>& pts) {
    std::vector<CtlEvent> out;
    out.reserve(orig.size() + pts.size());
    size_t i = 0;
    while (i < orig.size() && orig[i].tick < lo) out.push_back(orig[i++]);
    int prev = -1;
    for (const auto& p : pts) {                                                     // a flat stretch is one point, not one per grid step
        if (p.second == prev) continue;
        out.push_back(CtlEvent{ p.first, p.second });
        prev = p.second;
    }
    while (i < orig.size() && orig[i].tick <= hi) ++i;
    while (i < orig.size()) out.push_back(orig[i++]);
    return out;
}

// On / off lanes (sustain): make the value `v` over t0..t1 and leave everything outside as it was.
// `def` is the value before the first event.
inline void ctl_set_state(std::vector<CtlEvent>& l, int64_t t0, int64_t t1, int v, int def) {
    if (t1 <= t0) t1 = t0 + 1;
    const int prev = ctl_value_before(l, t0, def);
    const int after = ctl_value_at(l, t1, def);
    ctl_erase_range(l, t0, t1);
    if (prev != v) ctl_put(l, t0, v);
    if (after != v) ctl_put(l, t1, after);
}

// Move the event at index `i` to (tick, value): it takes the place of any event already at that tick.
inline void ctl_move(std::vector<CtlEvent>& l, size_t i, int64_t tick, int value) {
    if (i >= l.size()) return;
    l.erase(l.begin() + (std::ptrdiff_t)i);
    ctl_put(l, std::max<int64_t>(0, tick), value);
}

// ---------------------------------------------------------------- shapes

// The drawing tools of the Control tab. Pencil is freehand; the others generate points over a dragged range.
enum CtlShape { SHAPE_PENCIL, SHAPE_LINE, SHAPE_SINE, SHAPE_TRIANGLE, SHAPE_SAW, SHAPE_RAMP, SHAPE_SQUARE, SHAPE_RANDOM, SHAPE_COUNT };

struct ShapeParams {
    int     shape  = SHAPE_SINE;
    int64_t a = 0, b = 0;      // the range, a < b (ticks)
    int     v0 = 0, v1 = 0;    // line: the value at a and at b. Waves: v0 is the centre they swing around
    int     vmax   = 127;      // values are 0..vmax
    float   depth  = 0.5f;     // waves: how far they swing, as a fraction of half the lane
    int64_t cycle  = 960;      // waves: ticks per cycle (<= 0: one cycle over the whole range)
    int64_t step   = 120;      // points sit at most this far apart (the grid the player chose)
    int     close  = -1;       // waves: the value to go back to at b (-1: none, the last value simply holds)
    bool    onoff  = false;    // an on / off lane (sustain): a square wave swings between 0 and vmax
    unsigned seed  = 1;        // random: the same seed gives the same values, so a drag does not flicker
};

inline unsigned ctl_hash(unsigned x) { x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16; return x; }

// The points (tick -> value) a shape writes between a and b. Pencil makes none.
inline std::map<int64_t, int> ctl_shape_points(const ShapeParams& p) {
    std::map<int64_t, int> pts;
    if (p.shape == SHAPE_PENCIL || p.b <= p.a) return pts;
    const int64_t span = p.b - p.a;
    auto clampv = [&](double v) { return std::clamp((int)std::lround(v), 0, p.vmax); };
    const int64_t step = std::max<int64_t>(1, p.step);

    if (p.shape == SHAPE_LINE) {
        const int64_t n = std::max<int64_t>(1, span / step);
        for (int64_t i = 0; i <= n; ++i) {
            const int64_t t = i == n ? p.b : p.a + i * step;
            pts[t] = clampv(p.v0 + (double)(p.v1 - p.v0) * (double)(t - p.a) / (double)span);
        }
        return pts;
    }

    const int64_t cycle = std::max<int64_t>(2, p.cycle > 0 ? p.cycle : span);
    const double centre = p.onoff ? p.vmax * 0.5 : p.v0;
    const double amp = p.onoff ? p.vmax * 0.5 : p.depth * p.vmax * 0.5;
    auto put = [&](int64_t t, double unit) {                              // unit: -1 .. +1 around the centre
        pts[t] = p.onoff ? (unit >= 0.0 ? p.vmax : 0) : clampv(centre + amp * unit);
    };

    if (p.shape == SHAPE_SQUARE) {                                         // two points per cycle: high, then low
        const int64_t half = std::max<int64_t>(1, cycle / 2);
        bool high = true;
        for (int64_t t = p.a; t < p.b; t += half, high = !high) put(t, high ? 1.0 : -1.0);
    } else if (p.shape == SHAPE_RANDOM) {                                  // a new random value every (cycle / 4), at least every step
        const int64_t every = std::max<int64_t>(step, cycle / 4);
        for (int64_t t = p.a, k = 0; t < p.b; t += every, ++k)
            put(t, (double)(ctl_hash(p.seed * 2654435761U + (unsigned)k) & 0xFFFF) / 32767.5 - 1.0);
    } else {                                                               // sine, triangle, saw, ramp: 16 points per cycle at most `step` apart
        const int64_t res = std::max<int64_t>(1, std::min<int64_t>(step, cycle / 16));
        const double pi2 = 6.283185307179586;
        for (int64_t t = p.a; t < p.b; t += res) {
            const double ph = (double)((t - p.a) % cycle) / (double)cycle;   // 0 .. 1 through the cycle
            double u = 0.0;
            switch (p.shape) {
                case SHAPE_SINE:     u = std::sin(pi2 * ph); break;
                case SHAPE_TRIANGLE: u = std::asin(std::sin(pi2 * ph)) * (2.0 / 3.14159265358979); break;
                case SHAPE_SAW:      u = 2.0 * ph - 1.0; break;               // rises from the bottom, then drops back
                default:             u = 1.0 - 2.0 * ph; break;               // ramp: falls from the top, then jumps back
            }
            put(t, u);
        }
    }
    if (p.close >= 0) pts[p.b] = std::clamp(p.close, 0, p.vmax);
    return pts;
}
