// Fader link groups of the mixer: the faders of the strips with the same group move together (by the same number of dB).
// One slot per strip: 0..15 the channels, 16 and 17 Rec 1 and Rec 2, 18 the Pads. 0 = not linked, 1..MIX_LINK_GROUPS = the group (A, B, C, D).
// The mixer (ui_mixer.cpp) draws and uses them; the project file keeps them ("link" line).
#pragma once
constexpr int MIX_LINK_SLOTS = 19;
constexpr int MIX_LINK_GROUPS = 4;
inline int g_mix_link[MIX_LINK_SLOTS] = {};
