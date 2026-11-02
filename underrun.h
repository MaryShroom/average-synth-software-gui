// Detects a real underrun of the audio device (header-only, no dependencies, so it can be tested on its own).
//
// The device holds `capacity_ms` of audio that we have already handed over. Every callback adds the audio it made and time
// takes it away. The queue only runs dry, and a click or gap is heard, when the time since the previous callback is longer
// than what was queued. A late callback followed by quick ones that catch up (a burst) is therefore NOT counted: the audio
// kept playing from the queue. The older check only looked at the gap between two callbacks, so it counted those too.
#pragma once

#include <algorithm>

class UnderrunMeter {
public:
    // capacity_ms: the device's whole buffer (periods x period size). The queue is assumed full when a run starts.
    void reset(double capacity_ms) { cap_ = std::max(0.0, capacity_ms);  level_ = cap_;  started_ = false; }

    // Call at the start of every callback with the time since the previous callback and the length of this callback's audio.
    // Returns true when the queue ran dry before this callback came (the device played silence for a while).
    bool tick(double gap_ms, double frames_ms) {
        bool dry = false;
        // A sound server that pulls a whole quantum at a time (PipeWire's pulse layer: 1024 frames) calls us several times back to back and then
        // not for a quantum's time. The audio of that burst is queued as a whole, so the queue is as long as the burst, not as long as one period.
        if (started_ && gap_ms < 0.5 * frames_ms) burst_ += frames_ms;
        else                                       burst_ = frames_ms;
        burst_max_ = std::max(burst_max_, burst_);
        if (started_) {
            level_ -= gap_ms;
            if (level_ < -TOLERANCE_MS) dry = true;        // (a millisecond of timer noise is not a dropout)
            if (level_ < 0.0) level_ = 0.0;
            gap_max_ = std::max(gap_max_, gap_ms);
            if (burst_max_ > 1.5 * frames_ms) {
                // The server delivers in bursts: how much audio the device really keeps beyond the burst is not known, so the queue model above
                // cannot tell a dropout from a normal wait (it counted thousands of them). A dropout is a wait clearly longer than the usual cycle
                // (a server cycle was missed): 1.75 times the longer of the device buffer and the longest burst.
                dry = gap_ms > 1.75 * std::max(cap_, std::min(burst_max_, MAX_BURST_MS * 0.6));
            }
            if (dry) last_dry_gap_ = gap_ms;
        }
        started_ = true;
        level_ = std::min(std::max(cap_, std::min(burst_, MAX_BURST_MS)), level_ + frames_ms);
        return dry;
    }
    double level_ms() const { return level_; }
    double burst_max_ms() const { return burst_max_; }       // the longest run of back-to-back callbacks seen (diagnostics)
    double gap_max_ms() const { return gap_max_; }           // the longest time between two callbacks seen
    double last_stall_gap_ms() const { return last_dry_gap_; }   // the wait that was counted last (diagnostics)
    void clear_stats() { burst_max_ = 0.0;  gap_max_ = 0.0;  last_dry_gap_ = 0.0; }

private:
    static constexpr double TOLERANCE_MS = 1.0;
    static constexpr double MAX_BURST_MS = 50.0;           // a catch-up burst after a real stall must not hide the next one
    double cap_ = 0.0, level_ = 0.0, burst_ = 0.0, burst_max_ = 0.0, gap_max_ = 0.0, last_dry_gap_ = 0.0;
    bool started_ = false;
};
