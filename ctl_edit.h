// Editing a controller lane (a sorted list of CtlEvent) as the Control tab does. Plain functions on a vector, no ImGui and no
// audio, so they are easy to test. A lane is a step function: each value holds until the next event.
#pragma once

#include "synth.h"

#include <algorithm>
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
