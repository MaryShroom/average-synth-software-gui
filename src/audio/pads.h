// Performance pads: Numpad 1-9 play a drum note or run an action; Numpad 0 switches the bank. Kept in the preferences (not in a project).
#pragma once

#include <cstdio>
#include <string>

constexpr int PAD_COUNT = 9;               // Numpad 1..9 (pad index 0..8)
constexpr int PAD_BANKS = 3;               // Numpad 0 cycles A, B, C
constexpr int PAD_ID_BASE = 2000;          // key id of a sounding pad note in Synth::held (piano keys use scancodes, the mouse piano 1000)

enum PadType   { PAD_NONE = 0, PAD_NOTE = 1, PAD_ACTION = 2, PAD_SAMPLE = 3 };
enum PadAction { PA_PLAY, PA_RECORD, PA_METRONOME, PA_MARK_LOOP, PA_LOOP_ON, PA_UNDO, PA_MUTE, PA_PANIC, PA_STOP, PA_COUNT };

enum PadSampleMode { PSM_ONE_SHOT = 0, PSM_HOLD = 1, PSM_LOOP = 2 };    // same numbers as smp::Mode
enum PadSampleSync { PSS_OFF = 0, PSS_BEAT = 1, PSS_BAR = 2 };          // while the song plays: start at once, on the next beat, or on the next bar

struct Pad {
    int type = PAD_NONE;
    int value = 0;                         // MIDI note (PAD_NOTE) or PadAction (PAD_ACTION)
    std::string path;                      // PAD_SAMPLE: the audio file (WAV, FLAC or MP3)
    int   mode = PSM_ONE_SHOT;             // PAD_SAMPLE: PadSampleMode
    int   sync = PSS_OFF;                  // PAD_SAMPLE: PadSampleSync
    float gain = 1.0f;                     // PAD_SAMPLE: volume, 0..1
    float send_rev = 0.0f, send_cho = 0.0f;   // PAD_SAMPLE: how much goes to aux 1 / aux 2, 0..1
    float send_x[2] = { 0.0f, 0.0f };         //             ... and to aux 3 / aux 4
    Pad() = default;
    Pad(int t, int v) : type(t), value(v) {}
};

// General MIDI percussion, notes 35..81 (short names for the pads)
inline const char* pad_drum_name(int n) {
    static const char* NAMES[] = {
        "Kick 2", "Kick", "Side Stick", "Snare", "Clap", "Snare 2", "Floor Tom L", "Hat Closed", "Floor Tom H", "Hat Pedal",
        "Tom Low", "Hat Open", "Tom Low-Mid", "Tom Hi-Mid", "Crash 1", "Tom High", "Ride 1", "China", "Ride Bell", "Tambourine",
        "Splash", "Cowbell", "Crash 2", "Vibraslap", "Ride 2", "Bongo Hi", "Bongo Lo", "Conga Mute", "Conga Hi", "Conga Lo",
        "Timbale Hi", "Timbale Lo", "Agogo Hi", "Agogo Lo", "Cabasa", "Maracas", "Whistle Short", "Whistle Long", "Guiro Short",
        "Guiro Long", "Claves", "Wood Block Hi", "Wood Block Lo", "Cuica Mute", "Cuica Open", "Triangle Mute", "Triangle Open" };
    static char buf[24];
    if (n >= 35 && n <= 81) return NAMES[n - 35];
    std::snprintf(buf, sizeof buf, "Note %d", n);
    return buf;
}

inline const char* pad_action_name(int a) {
    static const char* NAMES[PA_COUNT] = { "Play / Pause", "Record", "Metronome", "Mark loop", "Loop on/off", "Undo", "Master mute", "Panic", "Stop" };
    return a >= 0 && a < PA_COUNT ? NAMES[a] : "?";
}

// What a pad shows: the drum or action name, or "-" for an empty pad (the text lives until the next call)
inline const char* pad_label(const Pad& p) {
    if (p.type == PAD_NOTE)   return pad_drum_name(p.value);
    if (p.type == PAD_ACTION) return pad_action_name(p.value);
    if (p.type == PAD_SAMPLE) {                                    // the file name without its folder and extension
        static char buf[96];
        size_t a = p.path.find_last_of("/\\");
        a = a == std::string::npos ? 0 : a + 1;
        size_t b = p.path.find_last_of('.');
        if (b == std::string::npos || b <= a) b = p.path.size();
        std::snprintf(buf, sizeof buf, "%s", p.path.empty() ? "Sample" : p.path.substr(a, b - a).c_str());
        return buf;
    }
    return "-";
}

struct PadSet {
    Pad  pad[PAD_BANKS][PAD_COUNT];
    int  bank    = 0;                      // the bank Numpad 1-9 play now
    int  channel = -1;                     // where pad notes sound: -1 = the first channel with a drum kit (else channel 10), -2 = the selected channel, 0..15 = that channel
    bool enabled = true;                   // the Numpad keys act as pads

    PadSet() { reset(); }
    void reset() {                         // the General MIDI template; pad n is Numpad n (7 8 9 on top)
        static const int A[PAD_COUNT] = { 36, 38, 42, 45, 50, 46, 49, 51, 39 };   // kick, snare, closed hat / low tom, high tom, open hat / crash, ride, clap
        static const int B[PAD_COUNT] = { 35, 37, 44, 47, 48, 56, 55, 53, 54 };   // kick 2, side stick, pedal hat / mid toms, cowbell / splash, ride bell, tambourine
        static const int C[PAD_COUNT] = { PA_PLAY, PA_RECORD, PA_METRONOME, PA_MARK_LOOP, PA_LOOP_ON, PA_UNDO, PA_MUTE, PA_PANIC, PA_STOP };
        for (int i = 0; i < PAD_COUNT; ++i) {
            pad[0][i] = { PAD_NOTE, A[i] };
            pad[1][i] = { PAD_NOTE, B[i] };
            pad[2][i] = C[i] >= 0 ? Pad{ PAD_ACTION, C[i] } : Pad{ PAD_NONE, 0 };
        }
    }
};
