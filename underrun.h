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
        if (started_) {
            level_ -= gap_ms;
            if (level_ < -TOLERANCE_MS) dry = true;        // (a millisecond of timer noise is not a dropout)
            if (level_ < 0.0) level_ = 0.0;
        }
        started_ = true;
        level_ = std::min(cap_, level_ + frames_ms);
        return dry;
    }
    double level_ms() const { return level_; }

private:
    static constexpr double TOLERANCE_MS = 1.0;
    double cap_ = 0.0, level_ = 0.0;
    bool started_ = false;
};
