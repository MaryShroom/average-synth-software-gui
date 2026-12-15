// Side-chain sources of a plugin aux: what feeds the plugin's second audio input. The numbers are saved in the project.
#pragma once
#include <string>

namespace sc {
constexpr int NONE = 0;
constexpr int CH0 = 1;          // 1..16: Channel 1..16 (after its fader and mute)
constexpr int REC0 = 17;        // 17, 18: Rec 1, Rec 2 (after their level)
constexpr int PADS = 19;        // the sample pads
constexpr int MIX = 20;         // everything that plays (channels, Rec, pads), before the effects' returns
constexpr int AUX0 = 21;        // 21..24: what is sent to Aux 1..4 (their input, before the effect)
constexpr int COUNT = 25;

inline std::string name(int s) {
    if (s >= CH0 && s < REC0) return "Channel " + std::to_string(s - CH0 + 1);
    if (s == REC0 || s == REC0 + 1) return "Rec " + std::to_string(s - REC0 + 1);
    if (s == PADS) return "Pads";
    if (s == MIX) return "Everything (dry mix)";
    if (s >= AUX0 && s < COUNT) return "Aux " + std::to_string(s - AUX0 + 1) + " input";
    return "None";
}
}  // namespace sc
