// The time-signature map: which signature is in force where, like the tempo map but for bars. Header-only and free of other program
// code, so it can be tested on its own.
//
// Positions are ticks (PPQ per quarter note). The first point is always at tick 0. A point keeps its tick when an earlier point changes,
// so a bar line after the change can be cut short (the last bar before a point is as long as is left of it); that keeps notes and
// markers where they are. Points are made at bar lines (set_at_bar). The map never holds two neighbours with the same signature.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace tsig {

constexpr int PPQ_T = 960;                 // must equal PPQ in audio.h (audio.h checks)
constexpr int NUM_MIN = 1, NUM_MAX = 32;   // beats per bar
constexpr int MAX_POINTS = 2000;

// Denominators are powers of two: 1, 2, 4, 8, 16, 32. Anything else is rounded to the nearest one (on the log scale).
inline int clamp_den(int d) {
    int best = 4;
    for (int c : { 1, 2, 4, 8, 16, 32 }) if (std::abs(c - d) < std::abs(best - d)) best = c;
    return best;
}
inline int clamp_num(int n) { return std::clamp(n, NUM_MIN, NUM_MAX); }
inline int beat_ticks(int den) { return PPQ_T * 4 / den; }
inline int bar_ticks(int num, int den) { return beat_ticks(den) * num; }
// The exponent of the MIDI file's denominator byte (2^dd): 1 -> 0, 2 -> 1, 4 -> 2 ... 32 -> 5
inline int den_exponent(int den) { int e = 0; while ((1 << e) < den) ++e;  return e; }

struct Point {
    int64_t tick;      // where the signature starts (a bar line of the one before it, when it was made)
    int     num, den;
};

// Where a tick is: bars and beats counted from 1 for display, the bar and beat start in ticks
struct Pos {
    int64_t bar;       // 0-based bar number counted over the whole song
    int     beat;      // 0-based beat in the bar
    int64_t sub;       // ticks into the beat
    int64_t bar_start; // tick of this bar's start
    int64_t bar_len;   // length of this bar in ticks (shorter than the signature says when a later point cuts it)
    int     num, den;  // the signature in force
};

class Map {
public:
    Map() { reset(4, 4); }

    void reset(int num, int den) { pts_.assign(1, Point{ 0, clamp_num(num), clamp_den(den) }); }
    int  size() const { return (int)pts_.size(); }
    const Point& at(int i) const { return pts_[(size_t)i]; }
    const std::vector<Point>& points() const { return pts_; }

    // The signature in force at a tick
    int index_at(int64_t tick) const {
        int lo = 0, hi = size() - 1;
        while (lo < hi) { const int mid = (lo + hi + 1) / 2;  if (pts_[(size_t)mid].tick <= tick) lo = mid;  else hi = mid - 1; }
        return lo;
    }
    const Point& sig_at(int64_t tick) const { return pts_[(size_t)index_at(std::max<int64_t>(0, tick))]; }
    int beat_ticks_at(int64_t tick) const { return beat_ticks(sig_at(tick).den); }
    int bar_ticks_at(int64_t tick)  const { const Point& p = sig_at(tick);  return bar_ticks(p.num, p.den); }
    int beats_per_bar_at(int64_t tick) const { return sig_at(tick).num; }

    // Bars before the point i (how many whole bars the song has counted when point i starts; a cut-short bar counts as one)
    int64_t bars_before(int i) const {
        int64_t bars = 0;
        for (int k = 0; k < i; ++k) {
            const int64_t len = pts_[(size_t)k + 1].tick - pts_[(size_t)k].tick;
            const int64_t bt = bar_ticks(pts_[(size_t)k].num, pts_[(size_t)k].den);
            bars += (len + bt - 1) / bt;
        }
        return bars;
    }

    Pos pos(int64_t tick) const {
        tick = std::max<int64_t>(0, tick);
        const int i = index_at(tick);
        const Point& p = pts_[(size_t)i];
        const int64_t bt = bar_ticks(p.num, p.den), beat = beat_ticks(p.den);
        const int64_t into = tick - p.tick;
        Pos r;
        r.num = p.num;  r.den = p.den;
        const int64_t k = into / bt;
        r.bar = bars_before(i) + k;
        r.bar_start = p.tick + k * bt;
        r.bar_len = bt;
        if (i + 1 < size()) r.bar_len = std::min<int64_t>(bt, pts_[(size_t)i + 1].tick - r.bar_start);   // the bar a later point cuts short
        const int64_t in_bar = tick - r.bar_start;
        r.beat = (int)(in_bar / beat);
        r.sub = in_bar % beat;
        return r;
    }

    // The tick where a bar starts (bars counted from 0). Past the end of the song the last signature goes on.
    int64_t bar_to_tick(int64_t bar) const {
        bar = std::max<int64_t>(0, bar);
        int64_t bars = 0;
        for (int i = 0; i < size(); ++i) {
            const Point& p = pts_[(size_t)i];
            const int64_t bt = bar_ticks(p.num, p.den);
            if (i + 1 == size()) return p.tick + (bar - bars) * bt;
            const int64_t len = pts_[(size_t)i + 1].tick - p.tick;
            const int64_t n = (len + bt - 1) / bt;
            if (bar < bars + n) return p.tick + (bar - bars) * bt;
            bars += n;
        }
        return 0;
    }

    int64_t bar_start(int64_t tick) const { return pos(tick).bar_start; }
    int64_t next_bar(int64_t tick) const { const Pos p = pos(tick);  return p.bar_start + p.bar_len; }
    // The start of the beat a tick is in
    int64_t beat_start(int64_t tick) const { const Pos p = pos(tick);  return p.bar_start + (int64_t)p.beat * beat_ticks(p.den); }


    // ---- the bar a tick is in, without counting the bars before it (cheap) ----
    void bar_span(int64_t tick, int64_t& start, int64_t& len, int& beat_len) const {
        tick = std::max<int64_t>(0, tick);
        const int i = index_at(tick);
        const Point& p = pts_[(size_t)i];
        const int64_t bt = bar_ticks(p.num, p.den);
        start = p.tick + (tick - p.tick) / bt * bt;
        len = bt;
        if (i + 1 < size()) len = std::min<int64_t>(bt, pts_[(size_t)i + 1].tick - start);
        beat_len = beat_ticks(p.den);
    }
    // The first bar line at or after a tick
    int64_t ceil_bar(int64_t tick) const { const int64_t b = bar_start(tick);  return b == std::max<int64_t>(0, tick) ? b : next_bar(tick); }

    // The first beat line at or after a tick
    int64_t ceil_beat(int64_t tick) const {
        tick = std::max<int64_t>(0, tick);
        int64_t s, l;  int b;  bar_span(tick, s, l, b);
        const int64_t off = tick - s, r = (off + b - 1) / b * b;
        return r >= l ? s + l : s + r;
    }

    // Snapping, counted from the start of the bar (a step that does not divide the bar ends at the bar line)
    int64_t snap_floor(int64_t tick, int step) const {
        if (tick < 0) return 0;
        int64_t s, l;  int b;  bar_span(tick, s, l, b);
        return s + (tick - s) / step * step;
    }
    int64_t snap_round(int64_t tick, int step) const {
        if (tick < 0) return 0;
        int64_t s, l;  int b;  bar_span(tick, s, l, b);
        const int64_t lo = (tick - s) / step * step;                      // the grid point before
        const int64_t hi = lo + step < l ? lo + step : l;                 // the grid point after (the bar line when the step does not fit again)
        return s + ((tick - s) - lo < hi - (tick - s) ? lo : hi);
    }
    int64_t snap_beat(int64_t tick) const {
        if (tick < 0) return 0;
        int64_t s, l;  int b;  bar_span(tick, s, l, b);
        return snap_round(tick, b);
    }
    int64_t snap_bar(int64_t tick) const {
        if (tick < 0) return 0;
        int64_t s, l;  int b;  bar_span(tick, s, l, b);
        return tick - s < s + l - tick ? s : s + l;
    }

    // ---- walking the lines of a view ----
    // f(tick, is_bar_line) for every beat line from `from` to `to` (inclusive)
    template <class F> void for_each_beat(int64_t from, int64_t to, F&& f) const {
        from = std::max<int64_t>(0, from);
        for (int i = index_at(from); i < size(); ++i) {
            const Point& p = pts_[(size_t)i];
            const int64_t seg_end = i + 1 < size() ? pts_[(size_t)i + 1].tick : INT64_MAX;
            const int64_t beat = beat_ticks(p.den), bt = beat * p.num;
            for (int64_t b = p.tick + (from > p.tick ? (from - p.tick) / bt : 0) * bt; b < seg_end && b <= to; b += bt)
                for (int j = 0; j < p.num; ++j) {
                    const int64_t t = b + j * beat;
                    if (t >= seg_end || t > to) break;
                    if (t >= from) f(t, j == 0);
                }
            if (seg_end > to) break;
        }
    }
    // f(tick, level) for the grid lines from `from` to `to`: every `step` ticks from each bar line; level 2 = bar line, 1 = a beat, 0 = other
    template <class F> void for_each_grid(int64_t from, int64_t to, int step, F&& f) const {
        from = std::max<int64_t>(0, from);
        step = std::max(1, step);
        for (int i = index_at(from); i < size(); ++i) {
            const Point& p = pts_[(size_t)i];
            const int64_t seg_end = i + 1 < size() ? pts_[(size_t)i + 1].tick : INT64_MAX;
            const int64_t beat = beat_ticks(p.den), bt = beat * p.num;
            for (int64_t b = p.tick + (from > p.tick ? (from - p.tick) / bt : 0) * bt; b < seg_end && b <= to; b += bt) {
                const int64_t end = std::min(b + bt, seg_end);
                for (int64_t t = b + (from > b ? (from - b) / step : 0) * step; t < end && t <= to; t += step)
                    if (t >= from) f(t, t == b ? 2 : (t - b) % beat == 0 ? 1 : 0);
            }
            if (seg_end > to) break;
        }
    }

    // Puts a signature on the bar line of the bar that holds `tick` (so a bar is never cut by a new point). Bar 0 changes the start.
    // Returns false when the map is full.
    bool set_at(int64_t tick, int num, int den) {
        num = clamp_num(num);  den = clamp_den(den);
        const int64_t at = tick <= 0 ? 0 : bar_start(tick);
        const int i = index_at(at);
        if (pts_[(size_t)i].tick == at) { pts_[(size_t)i].num = num;  pts_[(size_t)i].den = den; }
        else {
            if ((int)pts_.size() >= MAX_POINTS) return false;
            pts_.insert(pts_.begin() + i + 1, Point{ at, num, den });
        }
        tidy();
        return true;
    }
    bool set_at_bar(int64_t bar, int num, int den) { return set_at(bar_to_tick(bar), num, den); }

    // Removes the point that starts at `tick` (not the first one). True when there was one.
    bool remove_at(int64_t tick) {
        for (size_t i = 1; i < pts_.size(); ++i)
            if (pts_[i].tick == tick) { pts_.erase(pts_.begin() + (long)i);  return true; }
        return false;
    }

    // The longest bar of the map, in ticks (for "about 32 bars back" estimates)
    int64_t max_bar_ticks() const {
        int64_t m = 0;
        for (const Point& p : pts_) m = std::max<int64_t>(m, bar_ticks(p.num, p.den));
        return m;
    }

    // Calls f(tick, is_bar_start, bar, beat) for every beat from the beat that holds `from` up to `to` (bars and beats 0-based). A bar that a
    // later point cuts short ends there, and the new signature starts a bar at the point.
    template <class F> void each_beat(int64_t from, int64_t to, F f) const {
        from = std::max<int64_t>(0, from);
        const Pos p0 = pos(from);
        int64_t bar = p0.bar, bar_start = p0.bar_start;
        int beat = p0.beat;
        for (;;) {
            const int i = index_at(bar_start);
            const Point& sig = pts_[(size_t)i];
            const int64_t bt = beat_ticks(sig.den);
            int64_t bar_end = bar_start + bt * sig.num;
            if (i + 1 < size()) bar_end = std::min<int64_t>(bar_end, pts_[(size_t)i + 1].tick);
            for (int b = beat; ; ++b) {
                const int64_t t = bar_start + (int64_t)b * bt;
                if (t >= bar_end) break;
                if (t > to) return;
                f(t, b == 0, bar, b);
            }
            if (bar_end > to) return;
            bar_start = bar_end;  ++bar;  beat = 0;
        }
    }

    bool operator==(const Map& o) const {
        if (pts_.size() != o.pts_.size()) return false;
        for (size_t i = 0; i < pts_.size(); ++i)
            if (pts_[i].tick != o.pts_[i].tick || pts_[i].num != o.pts_[i].num || pts_[i].den != o.pts_[i].den) return false;
        return true;
    }

    // For loading: replaces the map with a list of points (any order; the first is moved to tick 0; bad values are fixed).
    void assign(std::vector<Point> v) {
        if (v.empty()) { reset(4, 4);  return; }
        std::stable_sort(v.begin(), v.end(), [](const Point& a, const Point& b) { return a.tick < b.tick; });
        for (Point& p : v) { p.num = clamp_num(p.num);  p.den = clamp_den(p.den);  p.tick = std::max<int64_t>(0, p.tick); }
        v[0].tick = 0;
        std::vector<Point> out;
        for (const Point& p : v) {
            if (!out.empty() && out.back().tick == p.tick) out.back() = p;
            else out.push_back(p);
            if ((int)out.size() >= MAX_POINTS) break;
        }
        pts_ = std::move(out);
        tidy();
    }

private:
    // Neighbours with the same signature are one
    void tidy() {
        std::vector<Point> out;
        for (const Point& p : pts_)
            if (out.empty() || out.back().num != p.num || out.back().den != p.den) out.push_back(p);
        pts_ = std::move(out);
    }
    std::vector<Point> pts_;
};

}  // namespace tsig
