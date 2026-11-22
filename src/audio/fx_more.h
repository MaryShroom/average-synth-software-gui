// More aux effects: Flanger, Phaser, Tremolo / Auto-pan, Drive, Filter, Compressor, Bitcrusher, Ring Mod, Stereo Widener, Gate, Tape Saturator, Pitch Shifter,
// Auto-Wah, Multi-Tap Delay (key "ping"), Tilt Filter, Stereo Ensemble, Beat Repeat, Lo-Fi / Vinyl, Reverse / Shimmer.
//
// They share one description table (GenDesc): every effect has up to GEN_MAX numbers (the last one is always its MIX = the return's level),
// and the table says how each is named, ranged and shown. The settings, the project / preset files and the Effects tab all work from that
// table, so a new effect is one table entry + one processing function.
//
// Every effect reads a stereo bus and ADDS its sound (times MIX) to `out`, like the Chorus and Delay in fx.h.
// The flanger and the phaser include their own dry sound in the result (the comb / notches only exist when the delayed sound is
// mixed with the original), so give them a low send or a low MIX.
#pragma once
#include <algorithm>
#include <cmath>
#include <climits>
#include <cstring>
#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace fx {

constexpr int GEN_MAX = 18;
constexpr int VOC_BANDS = 24;                           // the vocoder: most bands
constexpr int VOC_VOICES = 12;                          // the vocoder's own synth: how many notes at once
enum GenFxId { GEN_FLANGER = 0, GEN_PHASER, GEN_TREMOLO, GEN_DRIVE, GEN_FILTER, GEN_COMP, GEN_CRUSH, GEN_RING, GEN_WIDE, GEN_GATE, GEN_TAPE, GEN_PITCH, GEN_WAH, GEN_PING, GEN_TILT, GEN_ENSEMBLE, GEN_STUTTER, GEN_LOFI, GEN_REVSH, GEN_GRAIN, GEN_VOCODER, GEN_COUNT };      // saved by key name, never by number

// The note lengths of the SYNC choice (one full sweep of the LFO lasts this long); index 0 = free running.
#define SYNC_CHOICES "Free\0" "4/1\0" "2/1\0" "1/1\0" "1/2\0" "1/4\0" "1/8\0" "1/16\0" "1/4 dotted\0" "1/8 dotted\0" "1/4 triplet\0" "1/8 triplet\0"
inline float sync_quarters(int i) {
    static const float q[12] = { 0.0f, 16.0f, 8.0f, 4.0f, 2.0f, 1.0f, 0.5f, 0.25f, 1.5f, 0.75f, 2.0f / 3.0f, 1.0f / 3.0f };
    return q[i < 0 ? 0 : i > 11 ? 11 : i];
}

struct GenParam {
    const char* key;        // in files
    const char* label;      // on the knob
    float lo, hi, def;
    bool  log;              // the knob moves in steps of the ratio (Hz, ms)
    const char* choices;    // non-null: a list of names, "A\0B\0C\0" (the value is the index)
    const char* unit;       // "Hz", "ms", "dB", "%" or ""  ("%" = value * 100)
    const char* tip;
};
struct GenDesc {
    const char* key;        // in files
    const char* name;       // in lists
    const char* shortn;     // on the narrow mixer strips
    int n;
    GenParam p[GEN_MAX];
    const char* tip;
};

inline const GenDesc& gen_desc(int g) {
    static const GenDesc d[GEN_COUNT] = {
        { "flanger", "Flanger", "Fla", 5, {
            { "rate",     "RATE",     0.05f, 5.0f, 0.3f, true,  nullptr, "Hz", "Speed of the sweep in Hz." },
            { "depth",    "DEPTH",    0.0f,  1.0f, 0.7f, false, nullptr, "%",  "How far the delay sweeps (more = a wider whoosh)." },
            { "feedback", "FEEDBACK", 0.0f,  0.9f, 0.5f, false, nullptr, "%",  "How much of the sound goes round again: more = a sharper, more metallic ring." },
            { "sync", "SYNC", 0.0f, 11.0f, 0.0f, false, SYNC_CHOICES, "", "Free: the RATE knob sets the speed. A note length: the sweep takes exactly that long, locked to the song's tempo and position (one full sweep per 1/4 = one per beat). Use it with the song playing; the sweep restarts with the song." },
            { "mix",      "MIX",      0.0f,  1.0f, 0.5f, false, nullptr, "%",  "How loud the flanger is in the output (on top of each channel's send)." } },
          "A very short delay that sweeps up and down and is mixed with the original: the jet-plane whoosh. It includes its own dry sound, so use a low send or MIX." },
        { "phaser", "Phaser", "Pha", 6, {
            { "rate",     "RATE",     0.05f, 5.0f, 0.4f, true,  nullptr, "Hz", "Speed of the sweep in Hz." },
            { "depth",    "DEPTH",    0.0f,  1.0f, 0.7f, false, nullptr, "%",  "How far the notches sweep." },
            { "feedback", "FEEDBACK", 0.0f,  0.9f, 0.4f, false, nullptr, "%",  "Feedback: sharper, more pronounced notches." },
            { "stages",   "STAGES",   0.0f,  3.0f, 2.0f, false, "2\0" "4\0" "6\0" "8\0", "", "How many all-pass stages: every two make one notch (more = a deeper, more complex sweep)." },
            { "sync", "SYNC", 0.0f, 11.0f, 0.0f, false, SYNC_CHOICES, "", "Free: the RATE knob sets the speed. A note length: the sweep takes exactly that long, locked to the song's tempo and position (one full sweep per 1/4 = one per beat). Use it with the song playing; the sweep restarts with the song." },
            { "mix",      "MIX",      0.0f,  1.0f, 0.5f, false, nullptr, "%",  "How loud the phaser is in the output (on top of each channel's send)." } },
          "Sweeping notches in the sound, from a chain of all-pass filters mixed with the original. It includes its own dry sound, so use a low send or MIX." },
        { "tremolo", "Tremolo", "Trm", 6, {
            { "rate",  "RATE",  0.1f, 20.0f, 4.0f, true,  nullptr, "Hz", "Speed in Hz." },
            { "depth", "DEPTH", 0.0f, 1.0f,  0.6f, false, nullptr, "%",  "How far the volume (or the pan) swings." },
            { "shape", "SHAPE", 0.0f, 2.0f,  0.0f, false, "Sine\0" "Triangle\0" "Square\0", "", "The shape of the swing." },
            { "pan",   "PAN",   0.0f, 1.0f,  0.0f, false, nullptr, "%",  "0 = tremolo (the volume wobbles); 100 = auto-pan (the sound moves between left and right)." },
            { "sync", "SYNC", 0.0f, 11.0f, 0.0f, false, SYNC_CHOICES, "", "Free: the RATE knob sets the speed. A note length: the sweep takes exactly that long, locked to the song's tempo and position (one full sweep per 1/4 = one per beat). Use it with the song playing; the sweep restarts with the song." },
            { "mix",   "MIX",   0.0f, 1.0f,  0.6f, false, nullptr, "%",  "How loud the result is in the output (on top of each channel's send)." } },
          "A wobbling volume (tremolo), or with PAN up a sound that travels left and right (auto-pan). Use a high send and a high MIX to hear it clearly." },
        { "drive", "Drive", "Drv", 5, {
            { "type",  "TYPE",  0.0f, 2.0f, 0.0f, false, "Soft\0" "Hard\0" "Fold\0", "", "Soft: warm tube-like saturation. Hard: a harsher clip. Fold: the wave folds back on itself (a bright, buzzy tone)." },
            { "oversample", "QUALITY", 0.0f, 1.0f, 1.0f, false, "Normal\0" "High (4x)\0", "", "High: the distortion runs at 4 times the sample rate, so bright sounds at high drive do not get the harsh, metallic aliasing (a little more CPU, the effect is about 0.5 ms later). Normal: no oversampling." },
            { "drive", "DRIVE", 0.0f, 1.0f, 0.4f, false, nullptr, "%",  "How hard the sound is pushed into the distortion." },
            { "tone",  "TONE",  0.0f, 1.0f, 0.6f, false, nullptr, "%",  "Brightness after the distortion (low = dark, high = bright)." },
            { "mix",   "MIX",   0.0f, 1.0f, 0.5f, false, nullptr, "%",  "How loud the distortion is in the output (on top of each channel's send)." } },
          "Overdrive / distortion. QUALITY High runs it at 4x the sample rate to keep the highs clean at high drive." },
        { "filter", "Filter", "Flt", 7, {
            { "type",     "TYPE",   0.0f,  2.0f,     0.0f,    false, "Low-pass\0" "High-pass\0" "Band-pass\0", "", "Low-pass lets the lows through, high-pass the highs, band-pass a band around the cutoff." },
            { "cutoff",   "CUTOFF", 40.0f, 16000.0f, 1200.0f, true,  nullptr, "Hz", "The frequency where the filter starts to cut." },
            { "reso",     "RESO",   0.0f,  1.0f,     0.3f,    false, nullptr, "%",  "Resonance: a peak at the cutoff (high = a sharp, whistling ring)." },
            { "lforate",  "RATE",   0.05f, 10.0f,    0.5f,    true,  nullptr, "Hz", "Speed of the automatic sweep of the cutoff in Hz." },
            { "lfodepth", "SWEEP",  0.0f, 1.0f,     0.0f,    false, nullptr, "%",  "How far the cutoff sweeps by itself (0 = a still filter; 100 = three octaves up and down: auto-wah)." },
            { "sync", "SYNC", 0.0f, 11.0f, 0.0f, false, SYNC_CHOICES, "", "Free: the RATE knob sets the speed. A note length: the sweep takes exactly that long, locked to the song's tempo and position (one full sweep per 1/4 = one per beat). Use it with the song playing; the sweep restarts with the song." },
            { "mix",      "MIX",    0.0f,  1.0f,     0.7f,    false, nullptr, "%",  "How loud the filtered sound is in the output (on top of each channel's send)." } },
          "A resonant filter with an optional automatic sweep (auto-wah)." },
        { "comp", "Compressor", "Cmp", 6, {
            { "thresh",  "THRESH",  -48.0f, 0.0f,   -18.0f, false, nullptr, "dB", "Above this level the sound is turned down." },
            { "ratio",   "RATIO",   1.0f,   20.0f,  4.0f,   false, nullptr, "",   "How much: 4 means every 4 dB over the threshold becomes 1 dB." },
            { "attack",  "ATTACK",  0.5f,   100.0f, 10.0f,  true,  nullptr, "ms", "How fast it reacts to a loud sound." },
            { "release", "RELEASE", 20.0f,  1000.0f, 150.0f, true, nullptr, "ms", "How fast it lets go again." },
            { "makeup",  "MAKEUP",  0.0f,   24.0f,  6.0f,   false, nullptr, "dB", "Gain added after the compression." },
            { "mix",     "MIX",     0.0f,   1.0f,   0.7f,   false, nullptr, "%",  "How loud the compressed sound is in the output. On an aux bus this is parallel compression: the send adds a squashed copy under the original." } },
          "A compressor on the aux bus: the squashed copy is added under the original (parallel compression), which thickens a sound without losing its attack." },
        { "crush", "Bitcrusher", "Bit", 4, {
            { "bits", "BITS", 1.0f, 16.0f, 8.0f, false, nullptr, "", "How many bits each sample keeps (16 = clean, 8 = crunchy, 3 = a grainy old game console, 1 = harsh)." },
            { "rate", "RATE", 500.0f, 48000.0f, 12000.0f, true, nullptr, "Hz", "The sample rate it is reduced to: the lower, the more the highs fold back as metallic, gritty tones (this is the lo-fi sound)." },
            { "tone", "TONE", 1000.0f, 16000.0f, 8000.0f, true, nullptr, "Hz", "A low-pass after the crusher that takes the edge off (turn it up for the raw sound)." },
            { "mix",  "MIX",  0.0f, 1.0f, 0.5f, false, nullptr, "%", "How loud the crushed sound is in the output (on top of each channel's send)." } },
          "Lo-fi: fewer bits and a lower sample rate. A high send and MIX gives a gritty, retro sound." },
        { "ring", "Ring Mod", "Rng", 4, {
            { "wave",  "WAVE",  0.0f, 2.0f, 0.0f, false, "Sine\0" "Square\0" "Triangle\0", "", "The shape of the tone the sound is multiplied with. Sine is bell-like, square is harsher." },
            { "freq",  "FREQ",  20.0f, 5000.0f, 440.0f, true, nullptr, "Hz", "The pitch of that tone: low = a wobble or growl, high = metallic, bell-like, robot sounds." },
            { "depth", "DEPTH", 0.0f, 1.0f, 1.0f, false, nullptr, "%", "100 = a pure ring modulator (the original pitch disappears), lower = a shimmering tremolo-like mix with the original." },
            { "mix",   "MIX",   0.0f, 1.0f, 0.5f, false, nullptr, "%", "How loud the result is in the output (on top of each channel's send)." } },
          "Multiplies the sound with a tone: bells, robot voices and metallic, inharmonic sounds." },
        { "widen", "Stereo Widener", "Wid", 3, {
            { "width", "WIDTH", 0.0f, 3.0f, 1.5f, false, nullptr, "%", "100 = nothing changes. Above: the left / right difference of the sound that is sent here is made larger (wider). Below: smaller (narrower, 0 = mono)." },
            { "bass",  "BASS",  20.0f, 500.0f, 120.0f, true, nullptr, "Hz", "Below this frequency the sound is left alone, so the bass stays in the middle." },
            { "mix",   "MIX",   0.0f, 1.0f, 1.0f, false, nullptr, "%", "How strongly the change is added to the output (on top of each channel's send)." } },
          "Makes the sent sound wider or narrower. It changes only what is sent to this bus, so use a high send: the dry sound stays as it is, the difference is added." },
        { "gate", "Gate", "Gat", 6, {
            { "thresh",  "THRESH",  -60.0f, 0.0f, -30.0f, false, nullptr, "dB", "Under this level the gate closes." },
            { "attack",  "ATTACK",  0.1f, 50.0f, 1.0f, true, nullptr, "ms", "How fast it opens when the sound gets louder than the threshold." },
            { "hold",    "HOLD",    0.0f, 500.0f, 50.0f, false, nullptr, "ms", "How long it stays open after the sound dropped below the threshold." },
            { "release", "RELEASE", 5.0f, 1000.0f, 100.0f, true, nullptr, "ms", "How fast it closes again." },
            { "range",   "RANGE",   -80.0f, 0.0f, -80.0f, false, nullptr, "dB", "How much it turns the closed sound down (-80 = silence, 0 = it does not close at all)." },
            { "mix",     "MIX",     0.0f, 1.0f, 1.0f, false, nullptr, "%", "How loud the gated sound is in the output (on top of each channel's send)." } },
          "A noise gate: it closes when the sound is quiet. On an aux bus it gives a tidied copy, or with a short HOLD and RELEASE a chopped, rhythmic sound." },
        { "tape", "Tape Saturator", "Tap", 5, {
            { "drive", "DRIVE", 0.0f, 24.0f, 8.0f, false, nullptr, "dB", "How hard the tape is pushed: more = more warm compression and harmonics (a loud sound stays about as loud, a quiet one gets louder)." },
            { "bump",  "BUMP",  0.0f, 6.0f, 2.0f, false, nullptr, "dB", "The head bump: a soft boost of the low end around 90 Hz, like a tape machine has." },
            { "highs", "HIGHS", 1500.0f, 20000.0f, 9000.0f, true, nullptr, "Hz", "Where the highs roll off, as old tape does (lower = darker and duller)." },
            { "wow",   "WOW",   0.0f, 1.0f, 0.25f, false, nullptr, "%", "Wow and flutter: a slow, small wobble of the pitch (0 = a perfect machine)." },
            { "mix",   "MIX",   0.0f, 1.0f, 0.5f, false, nullptr, "%", "How loud the tape sound is in the output (on top of each channel's send)." } },
          "Tape: soft saturation, a low-end bump, rolled-off highs and a slight wobble. Use a high send for a warm, glued sound, or a low MIX to add colour." },
        { "pitch", "Pitch Shifter", "Pit", 5, {
            { "shift", "SHIFT", -24.0f, 24.0f, 12.0f, false, nullptr, "", "The change in semitones: +12 = an octave up, -12 = an octave down, +7 = a fifth up. Try it with a low MIX for a thicker sound." },
            { "fine",  "FINE",  -50.0f, 50.0f, 0.0f, false, nullptr, "", "A fine adjustment in cents (100 = one semitone). A few cents with a low MIX gives a chorus-like thickening." },
            { "grain", "GRAIN", 10.0f, 80.0f, 40.0f, false, nullptr, "ms", "Fast mode only: the length of the pieces the sound is cut into: short = clean pitch but a roughness on low notes, long = smoother but with a little echo." },
            { "mode",  "MODE",  0.0f, 1.0f, 1.0f, false, "Fast\0" "Smooth\0", "", "Smooth: shifts every frequency on its own (a phase vocoder): chords and full sounds stay clean, but it answers about 35 ms late and can sound a little phasey. Fast: cuts the sound into pieces (GRAIN): almost no delay, best on single notes." },
            { "mix",   "MIX",   0.0f, 1.0f, 0.5f, false, nullptr, "%", "How loud the shifted sound is in the output (on top of each channel's send)." } },
          "Shifts the pitch up or down without changing the speed (an octaver, a harmonizer with one voice). Smooth mode also handles chords; Fast mode is quicker and best on single notes." },
        { "wah", "Auto-Wah", "Wah", 7, {
            { "sens",  "SENS",  0.0f, 1.0f, 0.5f, false, nullptr, "%", "How strongly the loudness of the sound moves the filter: a louder note opens it further." },
            { "low",   "LOW",   100.0f, 1500.0f, 350.0f, true, nullptr, "Hz", "The lowest frequency of the sweep (the filter at rest)." },
            { "high",  "HIGH",  500.0f, 6000.0f, 2500.0f, true, nullptr, "Hz", "The highest frequency of the sweep (the filter fully open)." },
            { "reso",  "RESO",  1.0f, 12.0f, 4.0f, false, nullptr, "", "The sharpness of the filter: more = a more vocal 'wow'." },
            { "decay", "DECAY", 20.0f, 600.0f, 150.0f, true, nullptr, "ms", "How slowly the filter closes after a note." },
            { "dir",   "DIR",   0.0f, 1.0f, 0.0f, false, "Up\0" "Down\0", "", "Up: a note opens the filter. Down: a note closes it." },
            { "mix",   "MIX",   0.0f, 1.0f, 0.8f, false, nullptr, "%", "How loud the filtered sound is in the output (on top of each channel's send)." } },
          "An envelope filter: the louder you play, the further a narrow band-pass filter sweeps. Funky 'wow' sounds on keys and bass. Works best with notes that have a clear attack." },
        { "ping", "Multi-Tap Delay", "MTD", 6, {
            { "time",     "TIME",     20.0f, 1500.0f, 375.0f, true, nullptr, "ms", "The time between echoes (when SYNC is Free)." },
            { "sync",     "SYNC",     0.0f, 11.0f, 0.0f, false, SYNC_CHOICES, "", "Free: the TIME knob sets it. A note length: the echoes follow the song's tempo (1/4 = one echo per beat)." },
            { "feedback", "FEEDBACK", 0.0f, 0.95f, 0.5f, false, nullptr, "%", "How many echoes: more = they last longer." },
            { "mode",     "MODE",     0.0f, 1.0f, 1.0f, false, "Ping-pong\0" "Multi-tap\0", "", "Multi-tap: three echoes at once (1x, 2x, 3x the time), spread left and right, that then repeat. Ping-pong: single echoes that jump left, right, left..." },
            { "tone",     "TONE",     500.0f, 16000.0f, 5000.0f, true, nullptr, "Hz", "Each repeat gets duller (a low-pass in the feedback): lower = the echoes fade into the background." },
            { "mix",      "MIX",      0.0f, 1.0f, 0.4f, false, nullptr, "%", "How loud the echoes are in the output (on top of each channel's send)." } },
          "A stereo delay with three echoes per note spread across the stereo field (Multi-tap), or echoes that bounce left and right (Ping-pong). The normal Delay has a Ping-pong box too; this one adds the three taps and glides smoothly when you change the time." },
        { "tilt", "Tilt Filter", "Tlt", 3, {
            { "tilt",  "TILT",  -12.0f, 12.0f, 4.0f, false, nullptr, "dB", "The see-saw: above 0 the low end gets louder and the high end quieter by this many dB (warmer, darker); below 0 the other way round (brighter, thinner)." },
            { "pivot", "PIVOT", 200.0f, 4000.0f, 1000.0f, true, nullptr, "Hz", "The frequency the see-saw turns around: it stays at the same level. The tilt works smoothly over several octaves on both sides of it." },
            { "mix",   "MIX",   0.0f, 1.0f, 1.0f, false, nullptr, "%", "How much of the tilt is added to the output (on top of each channel's send)." } },
          "Tilts the whole sound like a see-saw: warmer and darker, or brighter and thinner, with one knob. It adds only the change, so use a high send: the dry sound stays as it is and the tilt is added to it." },
        { "ens", "Stereo Ensemble", "Ens", 5, {
            { "voices", "VOICES", 0.0f, 3.0f, 2.0f, false, "2\0" "3\0" "4\0" "6\0", "", "How many detuned copies sing together: more = a thicker, more lush ensemble." },
            { "rate",   "RATE",   0.1f, 3.0f, 0.6f, true, nullptr, "Hz", "The speed of the slow pitch drift of the copies." },
            { "depth",  "DEPTH",  0.0f, 1.0f, 0.5f, false, nullptr, "%", "How far each copy drifts: more = more detuned and wider." },
            { "spread", "SPREAD", 0.0f, 1.0f, 1.0f, false, nullptr, "%", "How far the copies are spread between left and right (0 = all in the middle)." },
            { "mix",    "MIX",    0.0f, 1.0f, 0.6f, false, nullptr, "%", "How loud the ensemble is in the output (on top of each channel's send)." } },
          "A string-machine ensemble: several copies of the sound, each with its own slow drift, spread across the stereo field. Wide and lush on pads and chords." },
        { "stutter", "Beat Repeat", "Rpt", 5, {
            { "size",    "SIZE",    0.0f, 5.0f, 1.0f, false, "1/4\0" "1/8\0" "1/16\0" "1/32\0" "1/8 triplet\0" "1/16 triplet\0", "", "The length of the piece that is repeated (a note length at the song's tempo)." },
            { "every",   "EVERY",   0.0f, 3.0f, 2.0f, false, "1 beat\0" "2 beats\0" "1 bar\0" "2 bars\0", "", "How often a repeat starts, locked to the song's position (a bar is 4 beats). It grabs the last SIZE of sound just before." },
            { "hold",    "HOLD",    0.1f, 1.0f, 0.5f, false, nullptr, "%", "How long the repeat lasts, as a part of EVERY." },
            { "reverse", "REVERSE", 0.0f, 1.0f, 0.0f, false, "Off\0" "On\0", "", "Plays the repeated piece backwards." },
            { "mix",     "MIX",     0.0f, 1.0f, 0.8f, false, nullptr, "%", "How loud the repeats are in the output (on top of each channel's send; the original sound goes on playing)." } },
          "A beat repeat: every so often it grabs the last bit of the sound and repeats it. It adds the repeats to the original, so lower the channel or use a high send and a short HOLD for a stutter." },
        { "lofi", "Lo-Fi / Vinyl", "Lof", 5, {
            { "wobble",  "WOBBLE",  0.0f, 1.0f, 0.35f, false, nullptr, "%", "A slow, uneven wobble of the pitch, like a warped record or a worn tape." },
            { "tone",    "TONE",    1000.0f, 12000.0f, 4500.0f, true, nullptr, "Hz", "Where the highs are cut: lower = duller. The lows below about 90 Hz are cut too." },
            { "hiss",    "HISS",    0.0f, 1.0f, 0.2f, false, nullptr, "%", "A constant soft hiss." },
            { "crackle", "CRACKLE", 0.0f, 1.0f, 0.35f, false, nullptr, "%", "Pops and clicks of dust on a record: more = more of them." },
            { "mix",     "MIX",     0.0f, 1.0f, 0.8f, false, nullptr, "%", "How loud the lo-fi sound (with its noise) is in the output (on top of each channel's send)." } },
          "An old-record or cassette sound in one effect: wobbling pitch, dull highs, a little saturation, hiss and crackle. The noise is only there while sound is sent to it." },
        { "revsh", "Reverse / Shimmer", "Rvs", 6, {
            { "time",     "TIME",     50.0f, 1500.0f, 500.0f, true, nullptr, "ms", "Reverse: the length of the piece that is played backwards. Shimmer: the time between the echoes (when SYNC is Free)." },
            { "sync",     "SYNC",     0.0f, 11.0f, 0.0f, false, SYNC_CHOICES, "", "Free: the TIME knob sets it. A note length: it follows the song's tempo." },
            { "feedback", "FEEDBACK", 0.0f, 0.9f, 0.4f, false, nullptr, "%", "How much of the result goes round again: more = it builds up and lasts longer (careful above 80%)." },
            { "mode",     "MODE",     0.0f, 1.0f, 0.0f, false, "Reverse\0" "Shimmer\0", "", "Reverse: a backwards echo (the sound swells up into the next note). Shimmer: echoes that go up an octave each time they go round, blurred together." },
            { "tone",     "TONE",     1000.0f, 16000.0f, 6000.0f, true, nullptr, "Hz", "Each trip round gets duller: lower = the build-up stays soft." },
            { "mix",      "MIX",      0.0f, 1.0f, 0.5f, false, nullptr, "%", "How loud the effect is in the output (on top of each channel's send)." } },
          "Reverse: a reverse delay, the sound comes back backwards and swells. Shimmer: a glowing tail of echoes climbing an octave each time. Both ring out for several seconds." },
        { "grain", "Granular", "Grn", 7, {
            { "size",    "SIZE",    10.0f, 500.0f, 80.0f, true, nullptr, "ms", "The length of each grain, a tiny piece of the sound: short = a fine, buzzy dust, long = you can hear what the sound was." },
            { "density", "DENSITY", 1.0f, 100.0f, 20.0f, true, nullptr, "", "How many grains start every second: few = scattered blips, many = a smooth, thick cloud." },
            { "pos",     "POSITION", 20.0f, 1200.0f, 250.0f, true, nullptr, "ms", "How far back in time the grains are taken from (the effect keeps the last 1.2 seconds of what is sent to it)." },
            { "scatter", "SCATTER", 0.0f, 1.0f, 0.4f, false, nullptr, "%", "Randomness: each grain is taken from a slightly different time and placed at a different spot between left and right. 0 = a steady, repeating texture." },
            { "pitch",   "PITCH",   -24.0f, 24.0f, 0.0f, false, nullptr, "", "The pitch of the grains in semitones (+12 = an octave up). Grains that are played faster or slower also change the sound's colour." },
            { "freeze",  "FREEZE",  0.0f, 1.0f, 0.0f, false, "Off\0" "On\0", "", "On: stops listening and keeps the last moment of sound; the grains go on playing it as a held, shimmering cloud (even after the notes end). Off again to listen to new sound." },
            { "mix",     "MIX",     0.0f, 1.0f, 0.6f, false, nullptr, "%", "How loud the grain cloud is in the output (on top of each channel's send; the original sound goes on playing)." } },
          "Granular: the sound is cut into tiny grains that are played back scattered, stretched or shifted: clouds, textures, glitchy stutters. FREEZE holds a moment of sound as an endless pad. Use a high send; it adds the cloud to the original." },
        { "vocoder", "Vocoder", "Voc", 18, {
            { "src",     "VOICE",   0.0f, 1.0f, 0.0f, false, "Rec 1\0" "Rec 2\0", "", "Which Rec channel's sound is the voice (the modulator): its live input (monitor on) or its takes, after the channel's equalizer. FADER decides if it is taken before or after the channel's level." },
            { "tap",     "FADER",   0.0f, 1.0f, 0.0f, false, "Pre\0" "Post\0", "", "Where the voice (and, with the Channel carrier, the channels' sound) is taken: Pre = before the strip's fader, so the fader does not change the vocoder (you can pull it down and still use it); Post = after the fader, so the fader fades the vocoder too. The Rec channel's equalizer is always before it." },
            { "carrier", "CARRIER", 0.0f, 3.0f, 1.0f, false, "Channel\0" "Saw\0" "Pulse\0" "Whisper\0", "", "The sound the voice is put on. Channel = the real sound of the channel(s) PLAYS picks (a pad, strings...), no send needed. Saw / Pulse = a built-in synth that plays the notes you hold (or the song plays), no send needed. Whisper = noise: a whispering voice, no notes needed." },
            { "pitch",   "PITCH",   0.0f, 2.0f, 0.0f, false, "Keys\0" "Voice\0" "Snap\0", "", "What sets the pitch of the Saw / Pulse carrier. Keys = the keys you hold (PLAYS picks the channels). Voice = the pitch you sing or play into the voice, followed live: a robot that sings what you sing (no keys needed; OCTAVE moves it). Snap = the same, but moved to the nearest note of the scale (a hard auto-tune robot). The voice must be one clear pitch at a time (one voice, no chords); in a pause or on a hissy sound the last pitch is held." },
            { "plays",   "PLAYS",   0.0f, 16.0f, 0.0f, false, "All\0" "Ch 1\0" "Ch 2\0" "Ch 3\0" "Ch 4\0" "Ch 5\0" "Ch 6\0" "Ch 7\0" "Ch 8\0" "Ch 9\0" "Ch 10\0" "Ch 11\0" "Ch 12\0" "Ch 13\0" "Ch 14\0" "Ch 15\0" "Ch 16\0", "", "Whose sound the vocoder uses: with Channel, those channels' audio; with Saw / Pulse (and PITCH = Keys), whose notes the built-in synth plays. All = every channel, or one channel (then, with DRY SOUND = Mute, you hear only the vocoder)." },
            { "bands",   "BANDS",   8.0f, 24.0f, 16.0f, false, nullptr, "", "How many frequency bands the voice is split into: few = a rough, robotic sound, many = clearer words." },
            { "attack",  "ATTACK",  1.0f, 50.0f, 4.0f, true, nullptr, "ms", "How fast a band opens when the voice gets louder: short = crisp consonants, long = smeared." },
            { "release", "RELEASE", 5.0f, 500.0f, 50.0f, true, nullptr, "ms", "How fast a band closes when the voice gets quieter: short = choppy, long = a smooth, sustained robot." },
            { "formant", "FORMANT", -12.0f, 12.0f, 0.0f, false, nullptr, "", "Moves the bands of the carrier up or down (semitones) against the voice: + = a smaller, brighter throat, - = a bigger, darker one." },
            { "octave",  "OCTAVE",  -2.0f, 2.0f, 0.0f, false, nullptr, "", "Saw / Pulse: moves the built-in synth's notes up or down in octaves (whole steps)." },
            { "hiss",    "HISS",    0.0f, 1.0f, 0.4f, false, nullptr, "%", "Adds noise that follows the voice's high 's' and 't' sounds, so words stay understandable even when the carrier has little treble." },
            { "dry",     "DRY SOUND", 0.0f, 1.0f, 1.0f, false, "Keep\0" "Mute\0", "", "Mute: while this vocoder is on, the voice (the Rec channel) and, with Channel / Saw / Pulse, the channels PLAYS picks are not heard on their own, only through the vocoder (their sends to effects stay). Keep: they play as usual, with the vocoder added on top." },
            { "pw",      "PULSE W", 0.05f, 0.95f, 0.5f, false, nullptr, "%", "Pulse carrier: how wide the high part of each wave is (50% = a square wave, hollow; a narrow pulse is thin and nasal). Not used by Saw." },
            { "glide",   "GLIDE",   0.0f, 500.0f, 0.0f, false, nullptr, "ms", "How long the carrier takes to slide most of the way from one pitch to the next (a time constant: about 3 times this to arrive). 0 = no glide (a quick step). Saw / Pulse with PITCH = Keys: a key pressed while another one sounds slides from it (like the Porta button); PITCH = Voice / Snap: how fast the carrier follows the voice's pitch (0 = fast, 12 ms; Snap 4 ms)." },
            { "scale",   "SCALE",   0.0f, 8.0f, 0.0f, false, "Chromatic\0" "Major\0" "Minor\0" "Major pent.\0" "Minor pent.\0" "Blues\0" "Harm. minor\0" "Dorian\0" "Whole tone\0", "", "PITCH = Snap: the notes the carrier may be moved to. Chromatic = every note; the others only the notes of the scale in the KEY below, so a speaking voice is tuned to a song's key." },
            { "key",     "KEY",     0.0f, 11.0f, 0.0f, false, "C\0" "C#\0" "D\0" "D#\0" "E\0" "F\0" "F#\0" "G\0" "G#\0" "A\0" "A#\0" "B\0", "", "The root note of the SCALE for Snap (not used with Chromatic)." },
            { "level",   "CAR LEVEL", -24.0f, 12.0f, 0.0f, false, nullptr, "dB", "How loud the carrier (the sound that is shaped by the voice) is going into the bands, for every CARRIER: below 0 dB the vocoded voice is softer and cleaner, above it is louder and more pushed (the output is soft-limited, so a very hot carrier gets denser, not louder without end). MIX is the level of the whole output." },
            { "mix",     "MIX",     0.0f, 1.0f, 1.0f, false, nullptr, "%", "How loud the vocoded voice is in the output (on top of each channel's send; the original sound goes on playing, so lower that send's dry level if you want only the robot)." } },
          "Vocoder: the shape of a voice (Rec 1 or Rec 2) is put on another sound: a talking synth. CARRIER Saw or Pulse is a built-in synth that plays the notes you hold: switch the Rec channel's monitor on, hold a chord and talk or sing into the microphone. CARRIER Channel uses the real sound of a channel instead (a pad or strings, held chords). The vocoder is its own unit, not one of Aux 1-4: it takes the voice from Rec 1 / Rec 2 and the carrier from the channels directly, so it needs no sends. GLIDE slides the carrier between notes; with PITCH = Snap, SCALE and KEY keep the carrier in a song's key; PULSE W shapes the Pulse carrier, CAR LEVEL sets how hard the carrier drives the bands." },
    };
    return d[g < 0 || g >= GEN_COUNT ? 0 : g];
}

// The numbers of one effect: p[0..n-1] as in the table (kept as plain floats, so saving, comparing and the UI are the same for all).
struct GenParams {
    float v[GEN_COUNT][GEN_MAX];
    GenParams() { reset(); }
    void reset() { for (int g = 0; g < GEN_COUNT; ++g) reset(g); }
    void reset(int g) { const GenDesc& d = gen_desc(g);  for (int i = 0; i < GEN_MAX; ++i) v[g][i] = i < d.n ? d.p[i].def : 0.0f; }
    void clamp() { for (int g = 0; g < GEN_COUNT; ++g) { const GenDesc& d = gen_desc(g);  for (int i = 0; i < d.n; ++i) v[g][i] = std::clamp(std::isfinite(v[g][i]) ? v[g][i] : d.p[i].def, d.p[i].lo, d.p[i].hi); } }
    float mix(int g) const { return v[g][gen_desc(g).n - 1]; }
    bool operator==(const GenParams& o) const { return std::memcmp(v, o.v, sizeof v) == 0; }
};

// Files: one line per effect that is not at its defaults: "auxgen <aux> <effect key> <param key>=<value> ..." (the effect is found by its key, so
// the order of the effects can change; unknown keys are skipped, a missing value keeps the default).
inline void gen_write(std::ostream& o, int aux, const GenParams& gp) {
    for (int g = 0; g < GEN_COUNT; ++g) {
        GenParams def;  bool same = true;
        const GenDesc& d = gen_desc(g);
        for (int i = 0; i < d.n; ++i) same = same && gp.v[g][i] == def.v[g][i];
        if (same) continue;
        o << "auxgen " << aux << ' ' << d.key;
        for (int i = 0; i < d.n; ++i) o << ' ' << d.p[i].key << '=' << gp.v[g][i];
        o << "\n";
    }
}
inline bool gen_read(GenParams& gp, const std::string& effect_key, const std::map<std::string, double>& kv) {
    for (int g = 0; g < GEN_COUNT; ++g) {
        const GenDesc& d = gen_desc(g);
        if (effect_key != d.key) continue;
        for (int i = 0; i < d.n; ++i) {
            auto it = kv.find(d.p[i].key);
            if (it != kv.end() && std::isfinite(it->second)) gp.v[g][i] = (float)std::clamp(it->second, (double)d.p[i].lo, (double)d.p[i].hi);
        }
        return true;
    }
    return false;
}

// ------------------------------------------------------------------ the processing (one instance per aux bus: it holds the state of every effect)

class GenFx {
public:
    GenFx() { clear(); }
    // The song's position (in quarter notes; < 0 = not playing) and the length of a quarter note (seconds) at the start of the block to process.
    void set_beat(double q_pos, double q_sec) { q_pos_ = q_pos;  q_sec_ = std::clamp(q_sec, 0.01, 6.0); }
    // The voice for the vocoder: one block of interleaved stereo (the Rec channel's sound), valid until the next call; null = silence.
    void set_modulator(const float* stereo, int frames) { mod_ = stereo;  mod_n_ = frames; }
    // The keys (MIDI note numbers, ascending) that the vocoder's own synth plays during the next block.
    void set_notes(const int* keys, int count) {
        vc_nn_ = std::min(count, VC_V);  for (int i = 0; i < vc_nn_; ++i) vc_notes_[i] = keys[i];
        for (VcVoice& v : vc_v_) { v.on = false;  for (int i = 0; i < vc_nn_; ++i) if (v.note == vc_notes_[i]) v.on = true; }
        for (int i = 0; i < vc_nn_; ++i) {
            bool have = false;  for (const VcVoice& v : vc_v_) have = have || (v.on && v.note == vc_notes_[i]);
            if (have) continue;
            VcVoice* t = nullptr;  for (VcVoice& v : vc_v_) if (v.note < 0) { t = &v;  break; }
            if (!t) { t = &vc_v_[0];  for (VcVoice& v : vc_v_) if (!v.on && v.g < t->g) t = &v; }
            bool other = false;  for (const VcVoice& v : vc_v_) other = other || (&v != t && v.note >= 0 && (v.on || v.g > 0.02f));
            t->note = vc_notes_[i];  t->on = true;  t->g = 0.0f;  t->phl = t->phr = 0.0f;
            t->nc = other && vc_last_note_ >= 0 ? (float)vc_last_note_ : (float)t->note;                 // (GLIDE: a key pressed while another sounds slides from the last one)
            vc_last_note_ = t->note;
        }
    }
    void set_rate(float sr) { sr_ = std::clamp(sr, 8000.0f, 96000.0f); }
    void clear() {
        vis_n = 0;  std::memset(vis_in, 0, sizeof vis_in);  std::memset(vis_out, 0, sizeof vis_out);
        std::memset(fl_buf_, 0, sizeof fl_buf_);  fl_w_ = 0;  fl_fb_[0] = fl_fb_[1] = 0.0f;
        std::memset(ph_z_, 0, sizeof ph_z_);  ph_fb_[0] = ph_fb_[1] = 0.0f;
        std::memset(dr_lp_, 0, sizeof dr_lp_);  std::memset(dr_dc_, 0, sizeof dr_dc_);  std::memset(os_up_, 0, sizeof os_up_);  std::memset(os_dn_, 0, sizeof os_dn_);
        std::memset(sv_, 0, sizeof sv_);  pt_reset();
        cp_env_ = 0.0f;  cp_gain_ = 1.0f;
        cr_ph_ = 1.0f;  cr_hold_[0] = cr_hold_[1] = 0.0f;  cr_lp_[0] = cr_lp_[1] = 0.0f;
        wd_lp_ = 0.0f;  gt_env_ = 0.0f;  gt_gain_ = 0.0f;  gt_hold_ = 0;
        std::memset(tp_buf_, 0, sizeof tp_buf_);  tp_w_ = 0;  std::memset(tp_lp_, 0, sizeof tp_lp_);  std::memset(tp_bump_, 0, sizeof tp_bump_);  tp_fph_ = 0.0f;
        std::memset(ps_buf_, 0, sizeof ps_buf_);  ps_w_ = 0;  ps_p_ = 0.0f;
        std::memset(pv_in_, 0, sizeof pv_in_);  std::memset(pv_out_, 0, sizeof pv_out_);  std::memset(pv_acc_, 0, sizeof pv_acc_);  std::memset(pv_last_, 0, sizeof pv_last_);  std::memset(pv_sum_, 0, sizeof pv_sum_);  pv_rover_ = PV_N - PV_N / PV_OS;  pv_first_ = true;  std::memset(pv_dl_, 0, sizeof pv_dl_);  pv_dp_ = 0;  pv_ei_ = pv_eo_ = 0.0f;
        wh_env_ = 0.0f;  std::memset(wh_low_, 0, sizeof wh_low_);  std::memset(wh_band_, 0, sizeof wh_band_);
        if (pp_buf_[0].empty()) { pp_buf_[0].assign(PP_N, 0.0f);  pp_buf_[1].assign(PP_N, 0.0f); }
        else { std::fill(pp_buf_[0].begin(), pp_buf_[0].end(), 0.0f);  std::fill(pp_buf_[1].begin(), pp_buf_[1].end(), 0.0f); }
        pp_w_ = 0;  pp_d_ = -1.0f;  pp_lp_ = 0.0f;
        std::memset(tl_s_, 0, sizeof tl_s_);
        std::memset(en_buf_, 0, sizeof en_buf_);  en_w_ = 0;  for (int v = 0; v < 6; ++v) en_ph_[v] = (float)v / 6.0f;
        if (st_ring_[0].empty()) for (int c = 0; c < 2; ++c) { st_ring_[c].assign(ST_N, 0.0f);  st_slice_[c].assign(ST_N, 0.0f); }
        else for (int c = 0; c < 2; ++c) { std::fill(st_ring_[c].begin(), st_ring_[c].end(), 0.0f);  std::fill(st_slice_[c].begin(), st_slice_[c].end(), 0.0f); }
        st_w_ = 0;  st_last_ = INT_MIN;  st_len_ = 0;  st_pos_ = 0;  st_free_q_ = 0.0;
        std::memset(lf_buf_, 0, sizeof lf_buf_);  lf_w_ = 0;  std::memset(lf_lp_, 0, sizeof lf_lp_);  std::memset(lf_hp_, 0, sizeof lf_hp_);  std::memset(lf_pop_, 0, sizeof lf_pop_);  lf_drift_ = 0.0f;  lf_prev_[0] = lf_prev_[1] = 0.0f;
        if (rv_buf_[0].empty()) { rv_buf_[0].assign(RV_N, 0.0f);  rv_buf_[1].assign(RV_N, 0.0f); }
        else { std::fill(rv_buf_[0].begin(), rv_buf_[0].end(), 0.0f);  std::fill(rv_buf_[1].begin(), rv_buf_[1].end(), 0.0f); }
        rv_w_ = 0;  rv_p_ = 0.0f;  rv_len_ = -1.0f;  std::memset(rv_lp_, 0, sizeof rv_lp_);  std::memset(sh_buf_, 0, sizeof sh_buf_);  sh_w_ = 0;  sh_p_ = 0.0f;  std::memset(ap_buf_, 0, sizeof ap_buf_);  std::memset(ap_w_, 0, sizeof ap_w_);
        if (gr_ring_[0].empty()) { gr_ring_[0].assign(GR_N, 0.0f);  gr_ring_[1].assign(GR_N, 0.0f); }
        else { std::fill(gr_ring_[0].begin(), gr_ring_[0].end(), 0.0f);  std::fill(gr_ring_[1].begin(), gr_ring_[1].end(), 0.0f); }
        gr_w_ = 0;  gr_wait_ = 0.0f;  for (Grain& g : gr_g_) g.on = false;
        std::memset(vc_a_, 0, sizeof vc_a_);  std::memset(vc_s_, 0, sizeof vc_s_);  std::memset(vc_env_, 0, sizeof vc_env_);  std::memset(vc_hp_, 0, sizeof vc_hp_);  vc_henv_ = 0.0f;  vc_nb_ = 0;  vc_hn_[0] = vc_hn_[1] = 0.0f;  for (VcVoice& v : vc_v_) v = VcVoice();  vc_nn_ = 0;
        for (float& p : phase_) p = 0.0f;
    }
    // Processes one block of effect `g` with the numbers `p` (the table's order): ADDS the result times MIX to out.
    void process(int g, const float* p, const float* in, float* out, int frames) {
        switch (g) {
            case GEN_FLANGER: flanger(p, in, out, frames);  break;
            case GEN_PHASER:  phaser(p, in, out, frames);   break;
            case GEN_TREMOLO: tremolo(p, in, out, frames);  break;
            case GEN_DRIVE:   drive(p, in, out, frames);    break;
            case GEN_FILTER:  filter(p, in, out, frames);   break;
            case GEN_COMP:    comp(p, in, out, frames);     break;
            case GEN_CRUSH:   crush(p, in, out, frames);    break;
            case GEN_RING:    ring(p, in, out, frames);     break;
            case GEN_WIDE:    widen(p, in, out, frames);    break;
            case GEN_GATE:    gate(p, in, out, frames);     break;
            case GEN_TAPE:    tape(p, in, out, frames);     break;
            case GEN_PITCH:   pitch(p, in, out, frames);    break;
            case GEN_WAH:     wah(p, in, out, frames);      break;
            case GEN_PING:    ping(p, in, out, frames);     break;
            case GEN_TILT:    tilt(p, in, out, frames);     break;
            case GEN_ENSEMBLE: ensemble(p, in, out, frames); break;
            case GEN_STUTTER: stutter(p, in, out, frames);  break;
            case GEN_LOFI:    lofi(p, in, out, frames);     break;
            case GEN_REVSH:   revsh(p, in, out, frames);    break;
            case GEN_GRAIN:   grain(p, in, out, frames);    break;
            case GEN_VOCODER: vocoder(p, in, out, frames);  break;
            default: break;
        }
    }

private:
    static constexpr float PI = 3.14159265358979f;
    static constexpr int FL_N = 2048;                    // 2048 frames: 21 ms at 96 kHz
    float sr_ = 44100.0f;
    double q_pos_ = -1.0, q_sec_ = 0.5;
    float phase_[GEN_COUNT] = {};                        // each effect's own LFO

    // The speed of an LFO: the RATE knob, or (SYNC on) one sweep per note length at the song's tempo. With the song playing the phase is also taken from the
    // song position (a sweep always starts on its beat); stopped (q_pos_ < 0) it runs free at the tempo's speed.
    float lfo_hz(int g, float rate, float sync) {
        const int s = (int)(sync + 0.5f);
        if (s <= 0) return rate;
        const double q = (double)sync_quarters(s);
        if (q_pos_ >= 0.0) { const double x = q_pos_ / q;  phase_[g] = (float)(x - std::floor(x)); }
        return (float)(1.0 / (q * q_sec_));
    }
    float advance(int g, float hz) { float& ph = phase_[g];  const float r = ph;  ph += hz / sr_;  if (ph >= 1.0f) ph -= 1.0f;  return r; }

    // ---- flanger: a delay of 0.4 .. 4.4 ms, swept by a sine (right side a quarter turn later), with feedback; the result is (dry + delayed) / 2
    float fl_buf_[2][FL_N];  int fl_w_ = 0;  float fl_fb_[2];
    void flanger(const float* p, const float* in, float* out, int n) {
        const float rate = p[0], depth = p[1], fb = std::min(p[2], 0.9f), mix = p[4];
        const float hz = lfo_hz(GEN_FLANGER, rate, p[3]);
        for (int i = 0; i < n; ++i) {
            const float ph = advance(GEN_FLANGER, hz);
            for (int c = 0; c < 2; ++c) {
                float q = ph + 0.25f * (float)c;  q -= std::floor(q);
                const float d = (0.4f + 4.0f * depth * (0.5f + 0.5f * std::sin(2.0f * PI * q))) * 0.001f * sr_;
                float rp = (float)fl_w_ - d;  if (rp < 0.0f) rp += (float)FL_N;
                const int i0 = (int)rp;  const float fr = rp - (float)i0;
                const int i1 = i0 + 1 >= FL_N ? 0 : i0 + 1;
                const float dl = fl_buf_[c][i0] * (1.0f - fr) + fl_buf_[c][i1] * fr;
                const float x = in[2 * i + c];
                fl_buf_[c][fl_w_] = x + fb * dl;
                out[2 * i + c] += mix * 0.5f * (x + dl);
            }
            if (++fl_w_ >= FL_N) fl_w_ = 0;
        }
    }

    // ---- phaser: first-order all-pass stages whose break frequency sweeps (200 Hz .. about 3 kHz at full depth); result (dry + chain) / 2
    static constexpr int PH_MAX = 8;
    float ph_z_[2][PH_MAX];  float ph_fb_[2];
    void phaser(const float* p, const float* in, float* out, int n) {
        const float rate = p[0], depth = p[1], fb = std::min(p[2], 0.9f), mix = p[5];
        const float hz = lfo_hz(GEN_PHASER, rate, p[4]);
        const int stages = 2 + 2 * std::clamp((int)(p[3] + 0.5f), 0, 3);
        for (int i = 0; i < n; ++i) {
            const float ph = advance(GEN_PHASER, hz);
            for (int c = 0; c < 2; ++c) {
                float q = ph + 0.25f * (float)c;  q -= std::floor(q);
                const float f = 200.0f * std::exp2(depth * 4.0f * (0.5f + 0.5f * std::sin(2.0f * PI * q)));
                const float t = std::tan(PI * std::min(f, 0.45f * sr_) / sr_);
                const float a = (t - 1.0f) / (t + 1.0f);
                float x = in[2 * i + c] + fb * ph_fb_[c];
                for (int s = 0; s < stages; ++s) { const float y = a * x + ph_z_[c][s];  ph_z_[c][s] = x - a * y;  x = y; }   // y = a x + z; z = x - a y
                ph_fb_[c] = x;
                out[2 * i + c] += mix * 0.5f * (in[2 * i + c] + x);
            }
        }
    }

    // ---- tremolo / auto-pan
    void tremolo(const float* p, const float* in, float* out, int n) {
        const float rate = p[0], depth = p[1], pan = p[3], mix = p[5];
        const float hz = lfo_hz(GEN_TREMOLO, rate, p[4]);
        const int shape = std::clamp((int)(p[2] + 0.5f), 0, 2);
        for (int i = 0; i < n; ++i) {
            const float ph = advance(GEN_TREMOLO, hz);
            const float s = std::sin(2.0f * PI * ph);
            const float m = shape == 0 ? s : shape == 1 ? (2.0f / PI) * std::asin(s) : std::tanh(8.0f * s);     // -1 .. 1 (the square is rounded a little: no clicks)
            const float gt = 1.0f - depth * 0.5f * (1.0f - m);                                                // tremolo: both sides together
            const float gl = 1.0f - depth * 0.5f * (1.0f + m), gr = 1.0f - depth * 0.5f * (1.0f - m);         // auto-pan: the sides move against each other
            out[2 * i]     += mix * in[2 * i]     * ((1.0f - pan) * gt + pan * gl);
            out[2 * i + 1] += mix * in[2 * i + 1] * ((1.0f - pan) * gt + pan * gr);
        }
    }

    // ---- drive: gain, a shaper, a tone low-pass, and a gain that keeps the loudness about the same.
    // QUALITY High: the shaper runs at 4x the sample rate (a linear-phase FIR up, the shaper on four points, the same FIR down), so the harmonics
    // above the Nyquist frequency are removed before they fold back as aliasing. The FIR has 96 taps (Kaiser window): cutoff at the old Nyquist frequency.
    static constexpr int OS = 4, OS_TAPS = 96, OS_PH = OS_TAPS / OS;
    static const float* os_fir() {
        static float h[OS_TAPS];
        static bool built = false;
        if (!built) {
            auto i0 = [](double x) { double s = 1.0, t = 1.0;  for (int k = 1; k < 40; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k));  s += t; }  return s; };
            const double beta = 8.0, c = (OS_TAPS - 1) * 0.5;
            double sum = 0.0;
            for (int n = 0; n < OS_TAPS; ++n) {
                const double x = n - c, a = 0.25 * x * PI;                                // cutoff 0.125 cycles per sample at 4x = the old Nyquist frequency
                const double sinc = std::fabs(a) < 1e-9 ? 1.0 : std::sin(a) / a;
                const double r = 2.0 * n / (OS_TAPS - 1) - 1.0;
                h[n] = (float)(0.25 * sinc * i0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0(beta));
                sum += h[n];
            }
            for (float& v : h) v = (float)(h[&v - h] / sum);                              // unit gain at DC
            built = true;
        }
        return h;
    }
    float os_up_[2][OS_PH] = {};                      // the last input samples (newest first), per channel
    float os_dn_[2][OS_TAPS] = {};                    // the last shaped samples at 4x (newest first)
    static float shape(int type, float x) {
        if (type == 0) return std::tanh(x);
        if (type == 1) return std::clamp(x, -1.0f, 1.0f);
        return std::sin(std::clamp(x, -12.0f, 12.0f) * 1.2f);                          // fold: the wave keeps turning back
    }
    float dr_lp_[2], dr_dc_[2];
    void drive(const float* p, const float* in, float* out, int n) {
        const int type = std::clamp((int)(p[0] + 0.5f), 0, 2);
        const bool hq = p[1] > 0.5f;
        const float drv = p[2], tone = p[3], mix = p[4];
        const float g = std::pow(10.0f, drv * 1.5f);                                  // 1 .. 31.6 (0 .. 30 dB)
        const float og = 1.0f / (1.0f + 1.6f * std::sqrt(g - 1.0f));                 // the louder the drive the lower the output
        const float fc = 1000.0f * std::pow(12.0f, tone);                             // 1 kHz .. 12 kHz
        const float k = 1.0f - std::exp(-2.0f * PI * std::min(fc, 0.45f * sr_) / sr_);
        const float* h = os_fir();
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < 2; ++c) {
                float y;
                if (!hq) {
                    y = shape(type, in[2 * i + c] * g);
                } else {
                    float* up = os_up_[c];
                    for (int m = OS_PH - 1; m > 0; --m) up[m] = up[m - 1];
                    up[0] = in[2 * i + c];
                    float* dn = os_dn_[c];
                    for (int m = OS_TAPS - 1; m >= OS; --m) dn[m] = dn[m - OS];            // make room for the four new points
                    for (int ph = 0; ph < OS; ++ph) {                                      // polyphase interpolation: 4 points per input sample
                        float u = 0.0f;
                        for (int m = 0; m < OS_PH; ++m) u += h[OS * m + ph] * up[m];
                        dn[OS - 1 - ph] = shape(type, (float)OS * u * g);                  // (newest first: phase 3 is the newest point)
                    }
                    y = 0.0f;
                    for (int m = 0; m < OS_TAPS; ++m) y += h[m] * dn[m];                   // low-pass and keep every 4th point
                }
                dr_lp_[c] += k * (y - dr_lp_[c]);
                dr_dc_[c] += 0.0005f * (dr_lp_[c] - dr_dc_[c]);                       // a tiny DC blocker (the shapers are symmetric, so this is only a safety)
                out[2 * i + c] += mix * og * (dr_lp_[c] - dr_dc_[c]);
            }
    }

    // ---- bitcrusher: sample-and-hold at a lower rate, then fewer amplitude steps, then a tone low-pass
    float cr_ph_ = 1.0f, cr_hold_[2] = {}, cr_lp_[2] = {};
    void crush(const float* p, const float* in, float* out, int n) {
        const float levels = std::exp2(std::clamp(p[0], 1.0f, 16.0f) - 1.0f), step = std::min(p[1], sr_) / sr_, mix = p[3];
        const float k = 1.0f - std::exp(-2.0f * PI * std::min(p[2], 0.45f * sr_) / sr_);
        for (int i = 0; i < n; ++i) {
            cr_ph_ += step;
            if (cr_ph_ >= 1.0f) {
                cr_ph_ -= std::floor(cr_ph_);
                for (int c = 0; c < 2; ++c) cr_hold_[c] = std::round(std::clamp(in[2 * i + c], -1.0f, 1.0f) * levels) / levels;
            }
            for (int c = 0; c < 2; ++c) {
                cr_lp_[c] += k * (cr_hold_[c] - cr_lp_[c]);
                out[2 * i + c] += mix * cr_lp_[c];
            }
        }
    }

    // ---- ring modulator: the sound times a sine / square / triangle tone; depth blends it with the original
    void ring(const float* p, const float* in, float* out, int n) {
        const int wave = std::clamp((int)(p[0] + 0.5f), 0, 2);
        const float freq = p[1], depth = p[2], mix = p[3];
        for (int i = 0; i < n; ++i) {
            const float ph = advance(GEN_RING, freq);
            float cw;
            if (wave == 0) cw = std::sin(2.0f * PI * ph);
            else if (wave == 1) cw = std::tanh(6.0f * std::sin(2.0f * PI * ph));              // a square with slightly rounded edges (no clicks)
            else cw = 4.0f * std::fabs(ph - 0.5f) - 1.0f;
            const float m = 1.0f - depth + depth * cw;
            out[2 * i]     += mix * in[2 * i]     * m;
            out[2 * i + 1] += mix * in[2 * i + 1] * m;
        }
    }

    // ---- stereo widener: adds (width - 1) times the side signal (left minus right, without the bass) with opposite signs on the two sides
    float wd_lp_ = 0.0f;
    void widen(const float* p, const float* in, float* out, int n) {
        const float amt = p[0] - 1.0f, mix = p[2];
        const float k = 1.0f - std::exp(-2.0f * PI * std::min(p[1], 0.45f * sr_) / sr_);
        for (int i = 0; i < n; ++i) {
            const float s = 0.5f * (in[2 * i] - in[2 * i + 1]);
            wd_lp_ += k * (s - wd_lp_);
            const float side = (s - wd_lp_) * amt * mix;                                  // the side without its bass
            out[2 * i]     += side;
            out[2 * i + 1] -= side;
        }
    }

    // ---- gate: a peak detector, a hysteresis (closes at 80% of the threshold), a hold time and a smooth gain
    float gt_env_ = 0.0f, gt_gain_ = 0.0f;  int gt_hold_ = 0;
    void gate(const float* p, const float* in, float* out, int n) {
        const float thr = std::pow(10.0f, p[0] / 20.0f), floor_g = std::pow(10.0f, p[4] / 20.0f), mix = p[5];
        const float ka = 1.0f - std::exp(-1.0f / (std::max(p[1], 0.05f) * 0.001f * sr_)), kr = 1.0f - std::exp(-1.0f / (std::max(p[3], 1.0f) * 0.001f * sr_));
        const float kd = 1.0f - std::exp(-1.0f / (0.002f * sr_));                         // the detector lets go after 2 ms
        const int hold = (int)(p[2] * 0.001f * sr_);
        for (int i = 0; i < n; ++i) {
            const float x = std::max(std::fabs(in[2 * i]), std::fabs(in[2 * i + 1]));
            gt_env_ = x > gt_env_ ? x : gt_env_ + kd * (x - gt_env_);
            const bool open = gt_gain_ > 0.5f * (1.0f + floor_g);
            if (gt_env_ > thr || (open && gt_env_ > 0.8f * thr)) gt_hold_ = hold;
            const float target = (gt_env_ > thr || gt_hold_ > 0 || (open && gt_env_ > 0.8f * thr)) ? 1.0f : floor_g;
            if (gt_hold_ > 0 && gt_env_ <= thr) --gt_hold_;
            gt_gain_ += (target > gt_gain_ ? ka : kr) * (target - gt_gain_);
            out[2 * i]     += mix * in[2 * i]     * gt_gain_;
            out[2 * i + 1] += mix * in[2 * i + 1] * gt_gain_;
        }
    }

    // ---- filter: a state-variable filter (TPT), cutoff moved by a sine sweep of up to +-3 octaves
    float sv_[2][2];
    void filter(const float* p, const float* in, float* out, int n) {
        const int type = std::clamp((int)(p[0] + 0.5f), 0, 2);
        const float cutoff = p[1], reso = p[2], lrate = p[3], ldepth = p[4], mix = p[6];
        const float hz = ldepth > 0.0f ? lfo_hz(GEN_FILTER, lrate, p[5]) : 0.0f;
        const float k = 2.0f * (1.0f - 0.95f * reso);                                 // damping: Q from 0.5 to 10
        for (int i = 0; i < n; ++i) {
            float fc = cutoff;
            if (ldepth > 0.0f) fc *= std::exp2(ldepth * 3.0f * std::sin(2.0f * PI * advance(GEN_FILTER, hz)));
            const float g = std::tan(PI * std::clamp(fc, 20.0f, 0.45f * sr_) / sr_);
            const float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
            for (int c = 0; c < 2; ++c) {
                const float x = in[2 * i + c];
                const float v3 = x - sv_[c][1];
                const float v1 = a1 * sv_[c][0] + a2 * v3;
                const float v2 = sv_[c][1] + a2 * sv_[c][0] + a3 * v3;
                sv_[c][0] = 2.0f * v1 - sv_[c][0];
                sv_[c][1] = 2.0f * v2 - sv_[c][1];
                const float y = type == 0 ? v2 : type == 1 ? x - k * v1 - v2 : v1;
                out[2 * i + c] += mix * y;
            }
        }
    }

    // ---- compressor: a peak detector on the louder side (both sides get the same gain), 6 dB soft knee
    float cp_env_, cp_gain_;
    void comp(const float* p, const float* in, float* out, int n) {
        const float thr = p[0], ratio = std::max(p[1], 1.0f), makeup = p[4], mix = p[5];
        const float ca = std::exp(-1.0f / (std::max(p[2], 0.1f) * 0.001f * sr_)), cr = std::exp(-1.0f / (std::max(p[3], 1.0f) * 0.001f * sr_));
        const float slope = 1.0f - 1.0f / ratio, knee = 6.0f;
        for (int i = 0; i < n; ++i) {
            const float lev = std::max(std::fabs(in[2 * i]), std::fabs(in[2 * i + 1]));
            cp_env_ = lev > cp_env_ ? ca * cp_env_ + (1.0f - ca) * lev : cr * cp_env_ + (1.0f - cr) * lev;
            const float db = 20.0f * std::log10(cp_env_ + 1e-9f);
            const float over = db - thr;
            float red;                                                                  // gain reduction in dB (>= 0)
            if (over <= -0.5f * knee) red = 0.0f;
            else if (over >= 0.5f * knee) red = over * slope;
            else { const float t = over + 0.5f * knee;  red = slope * t * t / (2.0f * knee); }
            const float gdb = makeup - red;
            const float g = std::pow(10.0f, gdb / 20.0f);
            out[2 * i]     += mix * in[2 * i]     * g;
            out[2 * i + 1] += mix * in[2 * i + 1] * g;
        }
    }
    // ---- tape: a short wobbling delay (wow and flutter), a low shelf (the head bump), a soft clip with a little asymmetry, then the highs roll off (two poles)
    static constexpr int TP_N = 512;
    float tp_buf_[2][TP_N];  int tp_w_ = 0;  float tp_lp_[2][2], tp_bump_[2], tp_fph_ = 0.0f;
    void tape(const float* p, const float* in, float* out, int n) {
        const float g = std::pow(10.0f, p[0] / 20.0f), bump = std::pow(10.0f, p[1] / 20.0f) - 1.0f, wow = p[3], mix = p[4];
        const float kb = 1.0f - std::exp(-2.0f * PI * 90.0f / sr_), kt = 1.0f - std::exp(-2.0f * PI * std::min(p[2], 0.45f * sr_) / sr_);
        const float norm = 0.5f / std::tanh(0.5f * g), bias = 0.1f, bias_out = std::tanh(bias);
        for (int i = 0; i < n; ++i) {
            const float s1 = std::sin(2.0f * PI * advance(GEN_TAPE, 0.6f)), s2 = std::sin(2.0f * PI * tp_fph_);
            tp_fph_ += 7.3f / sr_;  if (tp_fph_ >= 1.0f) tp_fph_ -= 1.0f;
            const float d = (1.5f + wow * (1.2f * s1 + 0.25f * s2)) * 0.001f * sr_;
            float rp = (float)tp_w_ - d;  if (rp < 0.0f) rp += (float)TP_N;
            const int i0 = (int)rp;  const float fr = rp - (float)i0;
            const int i1 = i0 + 1 >= TP_N ? 0 : i0 + 1;
            for (int c = 0; c < 2; ++c) {
                tp_buf_[c][tp_w_] = in[2 * i + c];
                const float xd = tp_buf_[c][i0] * (1.0f - fr) + tp_buf_[c][i1] * fr;
                tp_bump_[c] += kb * (xd - tp_bump_[c]);
                const float x = xd + bump * tp_bump_[c];
                const float y = (std::tanh(g * x + bias) - bias_out) * norm;
                tp_lp_[c][0] += kt * (y - tp_lp_[c][0]);
                tp_lp_[c][1] += kt * (tp_lp_[c][0] - tp_lp_[c][1]);
                out[2 * i + c] += mix * tp_lp_[c][1];
            }
            if (++tp_w_ >= TP_N) tp_w_ = 0;
        }
    }

    // ---- pitch shifter: two taps of a delay line whose delay slides (grows to lower the pitch, shrinks to raise it); each tap fades in and out with a sine window,
    // the two a half turn apart, so one of them always carries the sound and the jump of the other is silent.
    static constexpr int PS_N = 8192;
    float ps_buf_[2][PS_N];  int ps_w_ = 0;  float ps_p_ = 0.0f;
    void pitch(const float* p, const float* in, float* out, int n) {
        if (p[3] > 0.5f) { pitch_smooth(p, in, out, n);  return; }
        const float ratio = std::exp2((p[0] + p[1] / 100.0f) / 12.0f), mix = p[4];
        const float W = std::clamp(p[2] * 0.001f * sr_, 32.0f, (float)(PS_N - 8));
        const float inc = (1.0f - ratio) / W;
        for (int i = 0; i < n; ++i) {
            float q = ps_p_ + 0.5f;  q -= std::floor(q);
            const float d1 = ps_p_ * W, d2 = q * W, w1 = std::sin(PI * ps_p_), w2 = std::sin(PI * q);
            for (int c = 0; c < 2; ++c) {
                ps_buf_[c][ps_w_] = in[2 * i + c];
                float y = 0.0f;
                for (int t = 0; t < 2; ++t) {
                    float rp = (float)ps_w_ - (t ? d2 : d1);  if (rp < 0.0f) rp += (float)PS_N;
                    const int i0 = (int)rp;  const float fr = rp - (float)i0;
                    const int i1 = i0 + 1 >= PS_N ? 0 : i0 + 1;
                    y += (t ? w2 : w1) * (ps_buf_[c][i0] * (1.0f - fr) + ps_buf_[c][i1] * fr);
                }
                out[2 * i + c] += mix * y;
            }
            if (++ps_w_ >= PS_N) ps_w_ = 0;
            ps_p_ += inc;  ps_p_ -= std::floor(ps_p_);
        }
    }

    // ---- auto-wah: an envelope follower (fast attack, DECAY release) moves the centre of a resonant band-pass (a state-variable filter, one per side) between LOW and HIGH
    float wh_env_ = 0.0f, wh_low_[2], wh_band_[2];
    void wah(const float* p, const float* in, float* out, int n) {
        const float gain = std::pow(10.0f, p[0] * 2.0f - 0.5f), lo = p[1], hi = std::max(p[2], p[1] * 1.05f), damp = 1.0f / std::max(p[3], 1.0f), mix = p[6];
        const bool down = p[5] > 0.5f;
        const float ka = 1.0f - std::exp(-1.0f / (0.002f * sr_)), kr = 1.0f - std::exp(-1.0f / (std::max(p[4], 5.0f) * 0.001f * sr_));
        const float ratio = std::log(hi / lo), fmax = 0.18f * sr_;
        for (int i = 0; i < n; ++i) {
            const float x = std::max(std::fabs(in[2 * i]), std::fabs(in[2 * i + 1]));
            wh_env_ += (x > wh_env_ ? ka : kr) * (x - wh_env_);
            float e = std::clamp(wh_env_ * gain, 0.0f, 1.0f);
            if (down) e = 1.0f - e;
            const float fc = std::min(lo * std::exp(ratio * e), fmax);
            const float f = 2.0f * std::sin(PI * fc / sr_);
            for (int c = 0; c < 2; ++c) {
                wh_low_[c] += f * wh_band_[c];
                const float high = in[2 * i + c] - wh_low_[c] - damp * wh_band_[c];
                wh_band_[c] += f * high;
                out[2 * i + c] += mix * 2.0f * damp * wh_band_[c];
            }
        }
    }

    // ---- ping-pong / multi-tap delay. Ping-pong: the mono input enters line A (left); line B (right) is fed by A, and A again by B (through the tone filter and FEEDBACK), so the
    // echoes alternate left, right, left. Multi-tap: line A has three taps (1x, 2x, 3x the time) spread left / right; the last one feeds back. The time glides (no clicks).
    static constexpr int PP_N = 262144;
    std::vector<float> pp_buf_[2];  int pp_w_ = 0;  float pp_d_ = -1.0f, pp_lp_ = 0.0f;
    float pp_read(const std::vector<float>& b, float d) const {
        float rp = (float)pp_w_ - d;  if (rp < 0.0f) rp += (float)PP_N;
        const int i0 = (int)rp;  const float fr = rp - (float)i0;
        return b[i0 & (PP_N - 1)] * (1.0f - fr) + b[(i0 + 1) & (PP_N - 1)] * fr;
    }
    void ping(const float* p, const float* in, float* out, int n) {
        const int sync = (int)(p[1] + 0.5f);
        const bool multi = p[3] > 0.5f;
        const float fb = std::min(p[2], 0.95f), mix = p[5];
        float target = sync > 0 ? sync_quarters(sync) * (float)q_sec_ * sr_ : p[0] * 0.001f * sr_;
        target = std::clamp(target, 16.0f, multi ? (float)(PP_N - 8) / 3.0f : (float)(PP_N - 8));
        if (pp_d_ < 0.0f) pp_d_ = target;
        const float kg = 1.0f - std::exp(-1.0f / (0.05f * sr_)), kt = 1.0f - std::exp(-2.0f * PI * std::min(p[4], 0.45f * sr_) / sr_);
        std::vector<float>& A = pp_buf_[0];  std::vector<float>& B = pp_buf_[1];
        for (int i = 0; i < n; ++i) {
            pp_d_ += kg * (target - pp_d_);
            const float d = pp_d_, mono = 0.5f * (in[2 * i] + in[2 * i + 1]);
            if (!multi) {
                const float ta = pp_read(A, d), tb = pp_read(B, d);
                pp_lp_ += kt * (tb - pp_lp_);
                A[pp_w_] = mono + fb * pp_lp_;
                B[pp_w_] = ta;
                out[2 * i]     += mix * ta;
                out[2 * i + 1] += mix * tb;
            } else {
                const float t1 = pp_read(A, d), t2 = pp_read(A, 2.0f * d), t3 = pp_read(A, 3.0f * d);
                pp_lp_ += kt * (t3 - pp_lp_);
                A[pp_w_] = mono + fb * pp_lp_;
                out[2 * i]     += mix * (t1 + 0.55f * t3);
                out[2 * i + 1] += mix * (0.75f * t2 + 0.55f * t3);
            }
            pp_w_ = (pp_w_ + 1) & (PP_N - 1);
        }
    }
    // ---- tilt: the sound is split by one pole into a low and a high part (they add up to the original); the low part is turned up by TILT dB and the high part down by
    // the same, and only the difference to the input is added. The split frequency is the PIVOT divided by the low gain: that puts the point where the level does not
    // change (the gain is 1) exactly at the PIVOT.
    float tl_s_[2];                                      // the state of the one-pole split (trapezoidal, so its corner is exact up to the highs)
    void tilt(const float* p, const float* in, float* out, int n) {
        const float G = std::pow(10.0f, p[0] / 20.0f), gl = G - 1.0f, gh = 1.0f / G - 1.0f, mix = p[2];
        const float tg = std::tan(PI * std::min(p[1] / G, 0.45f * sr_) / sr_), k = tg / (1.0f + tg);
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < 2; ++c) {
                const float x = in[2 * i + c];
                const float v = (x - tl_s_[c]) * k, lp = v + tl_s_[c];
                tl_s_[c] = lp + v;
                out[2 * i + c] += mix * (gl * lp + gh * (x - lp));
            }
    }
    // ---- pitch shifter, Smooth mode: a phase vocoder (the well-known "smbPitchShift" scheme). A 2048-point FFT every 512 samples (4x overlap, Hann window) gives each
    // bin's magnitude and true frequency (from the phase change between frames); the bins are moved to ratio x their place with their frequencies scaled; new phases are
    // summed up from those frequencies and the frames are overlap-added. It answers PV_N - PV_N / PV_OS = 1536 samples (35 ms) late.
    static constexpr int PV_N = 2048, PV_OS = 4, PV_H = PV_N / 2;
    float pv_in_[2][PV_N], pv_out_[2][PV_N], pv_acc_[2][2 * PV_N], pv_last_[2][PV_H + 1], pv_sum_[2][PV_H + 1];
    int pv_rover_ = PV_N - PV_N / PV_OS;  bool pv_first_ = true;
    static constexpr int PV_LAT = PV_N - PV_N / PV_OS;
    float pv_dl_[PV_LAT], pv_ei_ = 0.0f, pv_eo_ = 0.0f;  int pv_dp_ = 0;
    float pv_ws_[2 * PV_N], pv_am_[PV_H + 1], pv_af_[PV_H + 1], pv_sm_[PV_H + 1], pv_sf_[PV_H + 1];
    static void pv_fft(float* d, int sign) {                       // in place, interleaved re / im, PV_N points (sign -1 forward, +1 inverse)
        static float cs[PV_N / 2], sn[PV_N / 2];  static bool init = false;
        if (!init) { for (int i = 0; i < PV_N / 2; ++i) { cs[i] = std::cos(2.0f * PI * (float)i / (float)PV_N);  sn[i] = std::sin(2.0f * PI * (float)i / (float)PV_N); }  init = true; }
        for (int i = 1, j = 0; i < PV_N; ++i) {                     // bit reversal
            int bit = PV_N >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) { std::swap(d[2 * i], d[2 * j]);  std::swap(d[2 * i + 1], d[2 * j + 1]); }
        }
        for (int len = 2; len <= PV_N; len <<= 1) {
            const int half = len >> 1, step = PV_N / len;
            for (int i = 0; i < PV_N; i += len)
                for (int k = 0; k < half; ++k) {
                    const float wr = cs[k * step], wi = sign * sn[k * step];
                    const int a = 2 * (i + k), b = 2 * (i + k + half);
                    const float tr = d[b] * wr - d[b + 1] * wi, ti = d[b] * wi + d[b + 1] * wr;
                    d[b] = d[a] - tr;  d[b + 1] = d[a + 1] - ti;
                    d[a] += tr;  d[a + 1] += ti;
                }
        }
    }
    void pitch_smooth(const float* p, const float* in, float* out, int n) {
        const float ratio = std::exp2((p[0] + p[1] / 100.0f) / 12.0f), mix = p[4];
        const int step = PV_N / PV_OS, latency = PV_N - step;
        const float ke = 1.0f - std::exp(-1.0f / (0.15f * sr_));
        const float freq_bin = sr_ / (float)PV_N, expct = 2.0f * PI * (float)step / (float)PV_N;
        for (int i = 0; i < n; ++i) {
            float yv[2], e_y = 0.0f;
            for (int c = 0; c < 2; ++c) {
                pv_in_[c][pv_rover_] = in[2 * i + c];
                yv[c] = pv_out_[c][pv_rover_ - latency];
                e_y += 0.5f * yv[c] * yv[c];
            }
            // Moving the bins apart or together does not keep the level (the frames no longer add up in phase): the output is levelled to the input level, measured over
            // about 150 ms, with the input delayed by the same 35 ms as the output so a new note does not cause a jump.
            const float e_x = 0.5f * (in[2 * i] * in[2 * i] + in[2 * i + 1] * in[2 * i + 1]), e_xd = pv_dl_[pv_dp_];
            pv_dl_[pv_dp_] = e_x;  if (++pv_dp_ >= PV_LAT) pv_dp_ = 0;
            pv_ei_ += ke * (e_xd - pv_ei_);  pv_eo_ += ke * (e_y - pv_eo_);
            const float lv = std::clamp(std::sqrt((pv_ei_ + 1.0e-9f) / (pv_eo_ + 1.0e-9f)), 0.5f, 2.0f);
            for (int c = 0; c < 2; ++c) out[2 * i + c] += mix * lv * yv[c];
            if (++pv_rover_ < PV_N) continue;
            pv_rover_ = latency;
            for (int c = 0; c < 2; ++c) {
                for (int k = 0; k < PV_N; ++k) {                      // window, forward transform
                    const float w = -0.5f * std::cos(2.0f * PI * (float)k / (float)PV_N) + 0.5f;
                    pv_ws_[2 * k] = pv_in_[c][k] * w;  pv_ws_[2 * k + 1] = 0.0f;
                }
                pv_fft(pv_ws_, -1);
                for (int k = 0; k <= PV_H; ++k) {                     // analysis: the true frequency of each bin
                    const float re = pv_ws_[2 * k], im = pv_ws_[2 * k + 1];
                    const float magn = 2.0f * std::sqrt(re * re + im * im), phase = std::atan2(im, re);
                    float tmp = phase - pv_last_[c][k];  pv_last_[c][k] = phase;
                    tmp -= (float)k * expct;
                    long qpd = (long)(tmp / PI);
                    qpd += qpd >= 0 ? (qpd & 1) : -(qpd & 1);
                    tmp -= PI * (float)qpd;
                    tmp = (float)PV_OS * tmp / (2.0f * PI);
                    pv_am_[k] = magn;  pv_af_[k] = (float)k * freq_bin + tmp * freq_bin;
                }
                if (pv_first_) for (int k = 0; k <= PV_H; ++k) pv_sum_[c][k] = pv_last_[c][k];     // the first frame has no frame before it: it only gives the start phases (no output)
                else {
                    std::fill(pv_sm_, pv_sm_ + PV_H + 1, 0.0f);  std::fill(pv_sf_, pv_sf_ + PV_H + 1, 0.0f);
                    for (int k = 0; k <= PV_H; ++k) {                     // the shift: the bin moves to ratio x its place
                        const long idx = (long)((float)k * ratio);
                        if (idx >= 0 && idx <= PV_H) { pv_sm_[idx] += pv_am_[k];  pv_sf_[idx] = pv_af_[k] * ratio; }
                    }
                    if (ratio < 1.0f) {                                   // moving bins closer adds their magnitudes up: keep the energy of the frame
                        float ei = 0.0f, eo = 0.0f;
                        for (int k = 0; k <= PV_H; ++k) { ei += pv_am_[k] * pv_am_[k];  eo += pv_sm_[k] * pv_sm_[k]; }
                        if (eo > ei && eo > 1.0e-12f) { const float g = std::sqrt(ei / eo);  for (int k = 0; k <= PV_H; ++k) pv_sm_[k] *= g; }
                    }
                    for (int k = 0; k <= PV_H; ++k) {                     // synthesis: the phases are summed up from the new frequencies
                        float tmp = pv_sf_[k] - (float)k * freq_bin;
                        tmp /= freq_bin;
                        tmp = 2.0f * PI * tmp / (float)PV_OS + (float)k * expct;
                        pv_sum_[c][k] += tmp;
                        pv_sum_[c][k] -= 2.0f * PI * std::floor(pv_sum_[c][k] / (2.0f * PI) + 0.5f);     // kept small: a long note does not lose the precision of its phases
                        const float ph = pv_sum_[c][k];
                        pv_ws_[2 * k] = pv_sm_[k] * std::cos(ph);  pv_ws_[2 * k + 1] = pv_sm_[k] * std::sin(ph);
                    }
                    for (int k = PV_H + 2; k < 2 * PV_N; ++k) pv_ws_[k] = 0.0f;
                    pv_fft(pv_ws_, +1);
                    for (int k = 0; k < PV_N; ++k) {
                        const float w = -0.5f * std::cos(2.0f * PI * (float)k / (float)PV_N) + 0.5f;
                        pv_acc_[c][k] += 2.0f * w * pv_ws_[2 * k] / ((float)PV_H * (float)PV_OS * 1.5f);   // (1.5 = the sum of the squared Hann windows at 4x overlap)
                    }
                }
                for (int k = 0; k < step; ++k) pv_out_[c][k] = pv_acc_[c][k];
                std::memmove(pv_acc_[c], pv_acc_[c] + step, PV_N * sizeof(float));
                for (int k = 0; k < latency; ++k) pv_in_[c][k] = pv_in_[c][k + step];
            }
            pv_first_ = false;
        }
    }
    // ---- ensemble: the mono sum goes through V short delays that each wobble slowly with their own phase and speed; each copy sits at its own place between left and right
    static constexpr int EN_N = 4096;
    float en_buf_[EN_N];  int en_w_ = 0;  float en_ph_[6];
    void ensemble(const float* p, const float* in, float* out, int n) {
        static const int VOICES[4] = { 2, 3, 4, 6 };
        const int V = VOICES[std::clamp((int)(p[0] + 0.5f), 0, 3)];
        const float rate = p[1], depth = p[2], spread = p[3], mix = p[4], norm = 1.2f / std::sqrt((float)V);
        float gl[6], gr[6];
        for (int v = 0; v < V; ++v) { const float pan = spread * (2.0f * (float)v / (float)(V - 1) - 1.0f);  gl[v] = std::cos((pan + 1.0f) * PI * 0.25f);  gr[v] = std::sin((pan + 1.0f) * PI * 0.25f); }
        for (int i = 0; i < n; ++i) {
            en_buf_[en_w_] = 0.5f * (in[2 * i] + in[2 * i + 1]);
            float l = 0.0f, r = 0.0f;
            for (int v = 0; v < V; ++v) {
                float& ph = en_ph_[v];
                ph += rate * (1.0f + 0.11f * (float)v) / sr_;  if (ph >= 1.0f) ph -= 1.0f;
                const float d = (14.0f + depth * 5.0f * (std::sin(2.0f * PI * ph) + 0.3f * std::sin(2.0f * PI * ph * 3.1f)) / 1.3f) * 0.001f * sr_;
                float rp = (float)en_w_ - d;  if (rp < 0.0f) rp += (float)EN_N;
                const int i0 = (int)rp;  const float fr = rp - (float)i0;
                const float t = en_buf_[i0] * (1.0f - fr) + en_buf_[i0 + 1 >= EN_N ? 0 : i0 + 1] * fr;
                l += gl[v] * t;  r += gr[v] * t;
            }
            out[2 * i] += mix * norm * l;  out[2 * i + 1] += mix * norm * r;
            if (++en_w_ >= EN_N) en_w_ = 0;
        }
    }

    // ---- beat repeat: the last 2^17 samples are kept; at the start of every EVERY (song position, or a free clock when stopped) the last SIZE of them is copied and then
    // played over and over for HOLD x EVERY, with short fades at the ends of the piece
    static constexpr int ST_N = 131072;
    std::vector<float> st_ring_[2], st_slice_[2];  int st_w_ = 0, st_last_ = INT_MIN, st_len_ = 0, st_pos_ = 0;  double st_free_q_ = 0.0;
    void stutter(const float* p, const float* in, float* out, int n) {
        static const double SIZE_Q[6] = { 1.0, 0.5, 0.25, 0.125, 1.0 / 3.0, 1.0 / 6.0 }, EVERY_Q[4] = { 1.0, 2.0, 4.0, 8.0 };
        const double size_q = SIZE_Q[std::clamp((int)(p[0] + 0.5f), 0, 5)], every_q = EVERY_Q[std::clamp((int)(p[1] + 0.5f), 0, 3)];
        const double hold = p[2];
        const bool rev = p[3] > 0.5f;
        const float mix = p[4];
        const double dq = 1.0 / ((double)sr_ * q_sec_);
        const int len = (int)std::clamp(size_q * q_sec_ * (double)sr_, 64.0, (double)(ST_N - 8));
        for (int i = 0; i < n; ++i) {
            st_ring_[0][st_w_] = in[2 * i];  st_ring_[1][st_w_] = in[2 * i + 1];
            st_w_ = (st_w_ + 1) & (ST_N - 1);
            const double q = q_pos_ >= 0.0 ? q_pos_ + (double)i * dq : st_free_q_;
            st_free_q_ += dq;
            const double x = q / every_q;
            const int idx = (int)std::floor(x);
            if (idx != st_last_) {                                        // a new interval: grab the last SIZE of sound
                st_last_ = idx;  st_len_ = len;  st_pos_ = 0;
                for (int c = 0; c < 2; ++c) for (int j = 0; j < len; ++j) st_slice_[c][j] = st_ring_[c][(st_w_ - len + j) & (ST_N - 1)];
            }
            if (st_len_ > 0 && x - (double)idx < hold) {
                const int j = rev ? st_len_ - 1 - st_pos_ : st_pos_;
                const float f = (float)std::min({ st_pos_, st_len_ - 1 - st_pos_, 48 }) / 48.0f;
                out[2 * i] += mix * f * st_slice_[0][j];  out[2 * i + 1] += mix * f * st_slice_[1][j];
                if (++st_pos_ >= st_len_) st_pos_ = 0;
            }
        }
    }

    // ---- lo-fi: a wobbling short delay (a slow wave, a faster one and a random drift), a 2-pole low-pass at TONE, a one-pole high-pass at 90 Hz, a soft clip, hiss (noise,
    // slightly high-passed) and crackle (random clicks that die away in about 1.5 ms)
    static constexpr int LF_N = 1024;
    float lf_buf_[2][LF_N];  int lf_w_ = 0;  float lf_lp_[2][3], lf_hp_[2], lf_pop_[2], lf_drift_ = 0.0f, lf_prev_[2];  unsigned lf_rng_ = 2463534242u;  float lf_ph_[2] = { 0.0f, 0.0f };
    float lf_rand() { lf_rng_ ^= lf_rng_ << 13;  lf_rng_ ^= lf_rng_ >> 17;  lf_rng_ ^= lf_rng_ << 5;  return (float)(lf_rng_ & 0xFFFFFF) / 8388608.0f - 1.0f; }   // -1..1
    void lofi(const float* p, const float* in, float* out, int n) {
        const float wob = p[0], hiss = p[2] * 0.02f, mix = p[4];
        const float kt = 1.0f - std::exp(-2.0f * PI * std::min(p[1], 0.45f * sr_) / sr_), kh = 1.0f - std::exp(-2.0f * PI * 90.0f / sr_);
        const float pop_p = p[3] * 50.0f / sr_, pop_k = std::exp(-1.0f / (0.0015f * sr_));
        for (int i = 0; i < n; ++i) {
            lf_ph_[0] += 0.55f / sr_;  if (lf_ph_[0] >= 1.0f) lf_ph_[0] -= 1.0f;
            lf_ph_[1] += 5.1f / sr_;   if (lf_ph_[1] >= 1.0f) lf_ph_[1] -= 1.0f;
            lf_drift_ = std::clamp(lf_drift_ + 0.0004f * lf_rand(), -1.0f, 1.0f);
            const float d = (3.0f + wob * (1.4f * std::sin(2.0f * PI * lf_ph_[0]) + 0.3f * std::sin(2.0f * PI * lf_ph_[1]) + 0.8f * lf_drift_)) * 0.001f * sr_;
            float rp = (float)lf_w_ - d;  if (rp < 0.0f) rp += (float)LF_N;
            const int i0 = (int)rp;  const float fr = rp - (float)i0;
            const int i1 = i0 + 1 >= LF_N ? 0 : i0 + 1;
            for (int c = 0; c < 2; ++c) {
                lf_buf_[c][lf_w_] = in[2 * i + c];
                float y = lf_buf_[c][i0] * (1.0f - fr) + lf_buf_[c][i1] * fr;
                lf_lp_[c][0] += kt * (y - lf_lp_[c][0]);  lf_lp_[c][1] += kt * (lf_lp_[c][0] - lf_lp_[c][1]);  y = lf_lp_[c][1];
                lf_hp_[c] += kh * (y - lf_hp_[c]);  y -= lf_hp_[c];
                y = std::tanh(1.6f * y) / 1.6f;
                const float nz = lf_rand();  const float h = (nz - lf_prev_[c]) * 0.5f * hiss;  lf_prev_[c] = nz;
                if (pop_p > 0.0f && 0.5f * (lf_rand() + 1.0f) < pop_p) lf_pop_[c] = (lf_rand() > 0.0f ? 1.0f : -1.0f) * (0.1f + 0.4f * 0.5f * (lf_rand() + 1.0f));
                const float pp = lf_pop_[c];  lf_pop_[c] *= pop_k;
                out[2 * i + c] += mix * (y + h + pp);
            }
            if (++lf_w_ >= LF_N) lf_w_ = 0;
        }
    }

    // ---- reverse / shimmer. One ring per side (2^18). Reverse: two taps whose delay grows by 2 samples per sample (so they read backwards through the last LEN samples), a
    // half turn apart and faded with sine windows; the result is fed back (FEEDBACK, TONE). Shimmer: a feedback echo (TIME) whose feedback goes through an octave-up
    // shifter (two taps, 40 ms) and a low-pass; the input is smeared by two all-pass filters first.
    static constexpr int RV_N = 262144, SH_N = 4096;
    std::vector<float> rv_buf_[2];  int rv_w_ = 0;  float rv_p_ = 0.0f, rv_len_ = -1.0f, rv_lp_[2];
    float sh_buf_[2][SH_N];  int sh_w_ = 0;  float sh_p_ = 0.0f;
    float ap_buf_[2][2][1024];  int ap_w_[2] = { 0, 0 };
    float rv_read(const std::vector<float>& b, float d) const {
        float rp = (float)rv_w_ - d;  if (rp < 0.0f) rp += (float)RV_N;
        const int i0 = (int)rp;  const float fr = rp - (float)i0;
        return b[i0 & (RV_N - 1)] * (1.0f - fr) + b[(i0 + 1) & (RV_N - 1)] * fr;
    }
    void revsh(const float* p, const float* in, float* out, int n) {
        const int sync = (int)(p[1] + 0.5f);
        const bool shimmer = p[3] > 0.5f;
        const float fb = std::min(p[2], 0.9f), mix = p[5];
        float target = sync > 0 ? sync_quarters(sync) * (float)q_sec_ * sr_ : p[0] * 0.001f * sr_;
        target = std::clamp(target, 64.0f, shimmer ? (float)(RV_N - 8) : (float)(RV_N / 2 - 8));
        if (rv_len_ < 0.0f) rv_len_ = target;
        const float kg = 1.0f - std::exp(-1.0f / (0.05f * sr_)), kt = 1.0f - std::exp(-2.0f * PI * std::min(p[4], 0.45f * sr_) / sr_);
        const float W = std::min(0.04f * sr_, (float)(SH_N - 8));
        const int ap_len[2] = { std::min(1000, (int)(0.0079f * sr_)), std::min(1000, (int)(0.0023f * sr_)) };
        for (int i = 0; i < n; ++i) {
            rv_len_ += kg * (target - rv_len_);
            const float L = rv_len_;
            if (!shimmer) {
                float q = rv_p_ + 0.5f;  q -= std::floor(q);
                const float d1 = 2.0f * L * rv_p_, d2 = 2.0f * L * q, w1 = std::sin(PI * rv_p_), w2 = std::sin(PI * q);
                for (int c = 0; c < 2; ++c) {
                    const float wet = w1 * rv_read(rv_buf_[c], d1) + w2 * rv_read(rv_buf_[c], d2);
                    rv_lp_[c] += kt * (wet - rv_lp_[c]);
                    rv_buf_[c][rv_w_] = in[2 * i + c] + fb * rv_lp_[c];
                    out[2 * i + c] += mix * wet;
                }
                rv_p_ += 1.0f / L;  rv_p_ -= std::floor(rv_p_);
            } else {
                float q = sh_p_ + 0.5f;  q -= std::floor(q);                          // the octave-up shifter: the delay shrinks by 1 sample per sample
                const float d1 = sh_p_ * W, d2 = q * W, w1 = std::sin(PI * sh_p_) * std::sin(PI * sh_p_), w2 = std::sin(PI * q) * std::sin(PI * q);
                for (int c = 0; c < 2; ++c) {
                    const float tap = rv_read(rv_buf_[c], L);
                    sh_buf_[c][sh_w_] = tap;
                    float y = 0.0f;
                    for (int t = 0; t < 2; ++t) {
                        float rp = (float)sh_w_ - (t ? d2 : d1);  if (rp < 0.0f) rp += (float)SH_N;
                        const int i0 = (int)rp;  const float fr = rp - (float)i0;
                        y += (t ? w2 : w1) * (sh_buf_[c][i0] * (1.0f - fr) + sh_buf_[c][i0 + 1 >= SH_N ? 0 : i0 + 1] * fr);
                    }
                    rv_lp_[c] += kt * (y - rv_lp_[c]);
                    float x = in[2 * i + c];                                              // two all-pass filters smear the input (g = 0.5)
                    for (int a = 0; a < 2; ++a) {
                        float& bw = ap_buf_[c][a][ap_w_[a]];
                        const float z = bw;  const float v = x - 0.5f * z;  bw = v;  x = z + 0.5f * v;
                    }
                    rv_buf_[c][rv_w_] = x + fb * rv_lp_[c];
                    out[2 * i + c] += mix * tap;
                }
                for (int a = 0; a < 2; ++a) if (++ap_w_[a] >= ap_len[a]) ap_w_[a] = 0;
                if (++sh_w_ >= SH_N) sh_w_ = 0;
                sh_p_ -= 1.0f / W;  sh_p_ -= std::floor(sh_p_);                      // (ratio 2: inc = (1 - 2) / W)
            }
            rv_w_ = (rv_w_ + 1) & (RV_N - 1);
        }
    }

    // ---- granular: the last GR_N frames of the input are kept in a ring; grains (a Hann-windowed piece of the ring, read at the PITCH speed) start at random times at
    // DENSITY per second, from POSITION ms back (+ SCATTER of random), at a random spot between left and right (SCATTER). FREEZE stops writing the ring. At most 64 grains
    // sound at once. The sum is scaled by the number of grains that overlap, so the level stays about the same whatever SIZE and DENSITY are.
    static constexpr int GR_N = 131072, GR_MAX = 64;
    struct Grain { bool on = false;  double pos = 0.0, inc = 1.0;  int t = 0, len = 1;  float gl = 1.0f, gr = 1.0f; };
    std::vector<float> gr_ring_[2];  int gr_w_ = 0;  float gr_wait_ = 0.0f;  Grain gr_g_[GR_MAX];  unsigned gr_rng_ = 2463534242u;
    float gr_rand() { gr_rng_ ^= gr_rng_ << 13;  gr_rng_ ^= gr_rng_ >> 17;  gr_rng_ ^= gr_rng_ << 5;  return (float)(gr_rng_ & 0xFFFFFF) / 16777216.0f; }          // 0..1
    void grain(const float* p, const float* in, float* out, int n) {
        const float size_ms = p[0], dens = p[1], pos_ms = p[2], scat = p[3], semi = p[4], mix = p[6];
        const bool frozen = p[5] > 0.5f;
        const double r = std::pow(2.0, (double)semi / 12.0);
        const float norm = 1.0f / std::sqrt(std::max(1.0f, 0.5f * dens * size_ms * 0.001f));
        for (int i = 0; i < n; ++i) {
            if (!frozen) { gr_ring_[0][gr_w_] = in[2 * i];  gr_ring_[1][gr_w_] = in[2 * i + 1];  gr_w_ = (gr_w_ + 1) & (GR_N - 1); }
            gr_wait_ -= 1.0f;
            if (gr_wait_ <= 0.0f) {
                gr_wait_ += (sr_ / dens) * (0.5f + gr_rand());                                  // the next grain: about 1 / DENSITY later, a little random
                Grain* g = nullptr;  for (Grain& q : gr_g_) if (!q.on) { g = &q;  break; }
                if (g) {
                    double len = (double)size_ms * 0.001 * (double)sr_;
                    double d = (double)pos_ms * 0.001 * (double)sr_ * (1.0 + (double)scat * 1.5 * ((double)gr_rand() - 0.5) * 2.0 * 0.5) + (double)scat * (double)gr_rand() * 0.15 * (double)sr_;
                    const double reach = frozen ? r : std::max(0.0, r - 1.0);                   // how fast the read point catches up with the write point: keep it behind
                    d = std::max(d, reach * len + 64.0);
                    if (d > (double)(GR_N - 16)) { d = (double)(GR_N - 16);  len = std::min(len, (d - 64.0) / std::max(reach, 0.001)); }
                    g->len = std::max(16, (int)len);  g->t = 0;
                    g->pos = (double)gr_w_ - d;  while (g->pos < 0.0) g->pos += (double)GR_N;
                    g->inc = r;
                    const float pan = scat * (gr_rand() * 2.0f - 1.0f);
                    g->gl = std::min(1.0f, 1.0f - pan);  g->gr = std::min(1.0f, 1.0f + pan);
                    g->on = true;
                }
            }
            float al = 0.0f, ar = 0.0f;
            for (Grain& g : gr_g_) {
                if (!g.on) continue;
                const float x = (float)g.t / (float)g.len, w = 0.5f - 0.5f * std::cos(2.0f * PI * x);
                const int i0 = (int)g.pos & (GR_N - 1), i1 = (i0 + 1) & (GR_N - 1);
                const float fr = (float)(g.pos - std::floor(g.pos));
                al += w * g.gl * (gr_ring_[0][i0] * (1.0f - fr) + gr_ring_[0][i1] * fr);
                ar += w * g.gr * (gr_ring_[1][i0] * (1.0f - fr) + gr_ring_[1][i1] * fr);
                g.pos += g.inc;  if (g.pos >= (double)GR_N) g.pos -= (double)GR_N;
                if (++g.t >= g.len) g.on = false;
            }
            out[2 * i] += mix * norm * al;  out[2 * i + 1] += mix * norm * ar;
        }
    }

    // ---- vocoder: the voice (modulator) is split into VC_B band-pass bands, each one followed by an envelope; the sent sound (carrier) goes through the same bands
    // (shifted by FORMANT) and each band is scaled by the voice's envelope of that band. A noise path follows the voice's treble for the consonants.
    static constexpr int VC_B = VOC_BANDS;
    struct Svf { float ic1 = 0.0f, ic2 = 0.0f; };
    Svf vc_a_[VC_B][2];  Svf vc_s_[2][VC_B][2];  float vc_env_[VC_B];  float vc_pk_[VC_B] = {};  float vc_hp_[4];  float vc_henv_ = 0.0f;  float vc_hn_[2] = {};
    float vc_ca_[VC_B][3], vc_cs_[VC_B][3], vc_k_ = 1.0f;  int vc_nb_ = 0;  float vc_form_ = 1e9f;  unsigned vc_rng_ = 1234567u;
    const float* mod_ = nullptr;  int mod_n_ = 0;
public:
    // For the band display (read by the window, a torn read only shows a slightly old bar): the voice's level in each band, and the level that comes out of it
    // (the largest in the last block, after the soft limit). vis_n = bands in use, 0 = the vocoder has not run.
    float vis_in[VC_B] = {};  float vis_out[VC_B] = {};  volatile int vis_n = 0;
    volatile float vis_f0 = 0.0f;                                            // the voice's pitch in Hz the carrier follows (PITCH = Voice / Snap), 0 = none yet
private:
    struct VcVoice { int note = -1;  bool on = false;  float g = 0.0f, phl = 0.0f, phr = 0.0f, nc = 0.0f; };       // nc: the pitch now (MIDI note, fractional) while it glides to `note`
    static constexpr int VC_V = VOC_VOICES;
    VcVoice vc_v_[VC_V];  int vc_notes_[VC_V] = {};  int vc_nn_ = 0;  int vc_last_note_ = -1;
    int snap_scale_ = 0, snap_key_ = 0;                                         // SCALE and KEY for Snap (set by vocoder() each block)
    // ---- the voice's pitch (YIN): the voice is averaged down to about 12 kHz, and every PT_HOP input samples the last 512 of those are searched for the lag where
    //      the signal best repeats itself (70 .. 800 Hz). Three estimates are kept and the middle one used, so one wrong reading does not jump the carrier.
    static constexpr int PT_N = 512, PT_W = 256, PT_HOP = 512;
    float pt_buf_[PT_N] = {};  int pt_w_ = 0, pt_dec_ = 1, pt_cnt_ = 0, pt_hop_ = 0;  float pt_acc_ = 0.0f;
    float pt_hist_[3] = {};  float pt_f_ = 0.0f, pt_t_ = 0.0f, pt_s_ = 0.0f;                  // pt_t_: the pitch the carrier is gliding to (Hz, 0 = none); pt_f_: where it is now
    float pt_g_ = 0.0f, pt_phl_ = 0.0f, pt_phr_ = 0.0f;  bool pt_loud_ = false;
    void pt_reset() { std::memset(pt_buf_, 0, sizeof pt_buf_);  pt_w_ = pt_cnt_ = pt_hop_ = 0;  pt_acc_ = 0.0f;  pt_hist_[0] = pt_hist_[1] = pt_hist_[2] = 0.0f;  pt_f_ = pt_t_ = pt_s_ = 0.0f;  pt_g_ = 0.0f;  pt_phl_ = pt_phr_ = 0.0f;  pt_loud_ = false;  vis_f0 = 0.0f; }
    void pt_estimate() {
        const float sr = sr_ / (float)pt_dec_;
        const int tmin = std::max(2, (int)(sr / 800.0f)), tmax = std::min(PT_N - PT_W - 2, (int)(sr / 70.0f));
        float x[PT_N];  for (int i = 0; i < PT_N; ++i) x[i] = pt_buf_[(pt_w_ + i) % PT_N];     // oldest first
        float e = 0.0f;  for (int i = PT_N - PT_W; i < PT_N; ++i) e += x[i] * x[i];
        pt_loud_ = e / (float)PT_W > 1e-5f;                                                      // above about -50 dB
        if (!pt_loud_ || tmax <= tmin + 2) return;
        const float* b0 = x + (PT_N - PT_W);
        float d[PT_N] = {};  float run = 0.0f;
        for (int t = 1; t <= tmax; ++t) {
            float sum = 0.0f;
            for (int j = 0; j < PT_W; ++j) { const float df = b0[j] - b0[j - t]; sum += df * df; }
            run += sum;  d[t] = sum * (float)t / std::max(run, 1e-12f);                          // the cumulative mean normalized difference
        }
        int best = -1;
        for (int t = tmin; t <= tmax; ++t) if (d[t] < 0.15f) { while (t + 1 <= tmax && d[t + 1] < d[t]) ++t;  best = t;  break; }
        if (best < 0) { float m = 1e9f;  for (int t = tmin; t <= tmax; ++t) if (d[t] < m) { m = d[t];  best = t; }  if (m > 0.3f) return; }    // no clear pitch: keep the last
        float tau = (float)best;
        if (best > 1 && best < tmax) {                                                          // parabolic refinement
            const float s0 = d[best - 1], s1 = d[best], s2 = d[best + 1], den = s0 - 2.0f * s1 + s2;
            if (std::fabs(den) > 1e-9f) tau += std::clamp(0.5f * (s0 - s2) / den, -0.5f, 0.5f);
        }
        const float f = sr / tau;
        pt_hist_[0] = pt_hist_[1];  pt_hist_[1] = pt_hist_[2];  pt_hist_[2] = f;
        float h0 = pt_hist_[0] > 0.0f ? pt_hist_[0] : f, h1 = pt_hist_[1] > 0.0f ? pt_hist_[1] : f;
        const float med = std::max(std::min(h0, h1), std::min(std::max(h0, h1), f));
        pt_t_ = med;  vis_f0 = med;
        pt_s_ = snap_hz(med);
    }
    // The note of the SCALE (in the KEY) that is nearest to f (Hz), in Hz.
    float snap_hz(float f) const {
        static const unsigned MASK[9] = { 0xFFFu, 0xAB5u, 0x5ADu, 0x295u, 0x4A9u, 0x4E9u, 0x9ADu, 0x6ADu, 0x555u };      // bit n = the note n semitones above the root (see below)
        const float m = 69.0f + 12.0f * std::log2(f / 440.0f);
        const unsigned mk = MASK[std::clamp(snap_scale_, 0, 8)];
        const int r = (int)std::lround(m);
        int best = r;  float bd = 1e9f;
        for (int n = r - 6; n <= r + 6; ++n) {
            const int deg = (((n - snap_key_) % 12) + 12) % 12;
            if (!(mk >> deg & 1u)) continue;
            const float d = std::fabs((float)n - m);
            if (d < bd) { bd = d;  best = n; }
        }
        return 440.0f * std::exp2((float)(best - 69) / 12.0f);
    }
    void pt_push(float m) {                                                                      // one input sample
        pt_acc_ += m;
        if (++pt_cnt_ < pt_dec_) return;
        pt_buf_[pt_w_] = pt_acc_ / (float)pt_dec_;  pt_w_ = (pt_w_ + 1) % PT_N;  pt_cnt_ = 0;  pt_acc_ = 0.0f;
        if (++pt_hop_ >= PT_HOP / pt_dec_) { pt_hop_ = 0;  pt_estimate(); }
    }
    static float blep(float t, float dt) { if (t < dt) { t /= dt;  return t + t - t * t - 1.0f; }  if (t > 1.0f - dt) { t = (t - 1.0f) / dt;  return t * t + t + t + 1.0f; }  return 0.0f; }
    static float vc_osc(bool pulse, float ph, float dt, float w = 0.5f) {    // a saw or a pulse (width w), with the edges smoothed (PolyBLEP): little aliasing
        if (!pulse) return 2.0f * ph - 1.0f - blep(ph, dt);
        const float p2 = ph + 1.0f - w - (ph >= w ? 1.0f : 0.0f);               // (the falling edge is at w, the rising one at 0)
        return (ph < w ? 1.0f : -1.0f) + blep(ph, dt) - blep(p2 >= 1.0f ? p2 - 1.0f : p2, dt) - (2.0f * w - 1.0f);    // (minus the DC a narrow pulse has)
    }
    static float svf_bp(Svf& s, const float (&c)[3], float k, float x) {
        const float v3 = x - s.ic2, v1 = c[0] * s.ic1 + c[1] * v3, v2 = s.ic2 + c[1] * s.ic1 + c[2] * v3;
        s.ic1 = 2.0f * v1 - s.ic1;  s.ic2 = 2.0f * v2 - s.ic2;
        return k * v1;                                                          // (unity gain at the centre)
    }
    static void svf_coef(float (&c)[3], float fc, float k, float sr) {
        const float g = std::tan(PI * std::min(fc, 0.45f * sr) / sr);
        c[0] = 1.0f / (1.0f + g * (g + k));  c[1] = g * c[0];  c[2] = g * c[1];
    }
    void vocoder(const float* p, const float* in, float* out, int n) {
        const int nb = std::clamp((int)std::lround(p[5]), 8, VC_B), cm = std::clamp((int)std::lround(p[2]), 0, 3), oct = std::clamp((int)std::lround(p[9]), -2, 2);
        const int pm = cm == 1 || cm == 2 ? std::clamp((int)std::lround(p[3]), 0, 2) : 0;       // the carrier's pitch: 0 = keys, 1 = the voice, 2 = the voice moved to the nearest note
        const float form = p[8], mix = p[17], hiss = p[10], pw = std::clamp(p[12], 0.05f, 0.95f), glide_ms = std::clamp(p[13], 0.0f, 500.0f), clv = std::pow(10.0f, std::clamp(p[16], -24.0f, 12.0f) / 20.0f);
        snap_scale_ = std::clamp((int)std::lround(p[14]), 0, 8);  snap_key_ = std::clamp((int)std::lround(p[15]), 0, 11);
        if (nb != vc_nb_ || form != vc_form_) {                                 // the bands: log-spaced 100 Hz .. 8 kHz; the carrier's bands are moved by FORMANT
            vc_nb_ = nb;  vc_form_ = form;
            const double oct = std::log2(80.0) / nb;
            const float q = 0.7f / (float)(2.0 * std::sinh(0.5 * std::log(2.0) * oct));
            vc_k_ = 1.0f / std::max(0.5f, q);
            const float ratio = std::pow(2.0f, form / 12.0f);
            for (int b = 0; b < nb; ++b) {
                const float fc = 100.0f * (float)std::pow(80.0, (b + 0.5) / nb);
                svf_coef(vc_ca_[b], fc, vc_k_, sr_);  svf_coef(vc_cs_[b], fc * ratio, vc_k_, sr_);
            }
        }
        const float ca = std::exp(-1.0f / (p[6] * 0.001f * sr_)), cr = std::exp(-1.0f / (p[7] * 0.001f * sr_));
        const float hpa = std::exp(-2.0f * PI * 5000.0f / sr_), hpn = std::exp(-2.0f * PI * 4000.0f / sr_);
        const float GAIN = 50.0f * std::pow((float)nb / 16.0f, 0.77f);                // (about the level of the sent sound for a voice that is as loud as it)
        const bool have = mod_ && mod_n_ >= n;
        pt_dec_ = std::max(1, (int)std::lround(sr_ / 12000.0f));
        const float ofac = std::exp2((float)oct), gk = 1.0f - std::exp(-1.0f / ((glide_ms > 0.0f ? glide_ms * 0.001f : pm == 2 ? 0.004f : 0.012f) * sr_)),
                    gg = glide_ms > 0.0f ? 1.0f - std::exp(-1.0f / (glide_ms * 0.001f * sr_)) : 1.0f;
        if (pm == 0 && (pt_t_ > 0.0f || pt_g_ > 0.0f)) pt_reset();
        for (int i = 0; i < n; ++i) {
            const float dn = (i & 1) ? 1e-15f : -1e-15f;                        // (keeps the filters out of the slow denormal numbers)
            const float m = have ? 0.5f * (mod_[2 * i] + mod_[2 * i + 1]) + dn : dn;
            for (int b = 0; b < nb; ++b) {
                const float y = svf_bp(vc_a_[b][1], vc_ca_[b], vc_k_, svf_bp(vc_a_[b][0], vc_ca_[b], vc_k_, m));
                const float a = std::fabs(y), c = a > vc_env_[b] ? ca : cr;
                vc_env_[b] = a + c * (vc_env_[b] - a);
            }
            // the treble of the voice (two one-pole high-passes at 5 kHz) and its envelope
            vc_hp_[0] = hpa * vc_hp_[0] + (1.0f - hpa) * m;  const float h1 = m - vc_hp_[0];
            vc_hp_[1] = hpa * vc_hp_[1] + (1.0f - hpa) * h1;  const float h2 = h1 - vc_hp_[1];
            { const float a = std::fabs(h2), c = a > vc_henv_ ? ca : cr;  vc_henv_ = a + c * (vc_henv_ - a); }
            float nz = 0.0f;
            if (hiss > 0.0f) {
                vc_rng_ ^= vc_rng_ << 13;  vc_rng_ ^= vc_rng_ >> 17;  vc_rng_ ^= vc_rng_ << 5;
                const float w = (float)(vc_rng_ & 0xFFFFFF) / 8388608.0f - 1.0f;
                vc_hn_[0] = hpn * vc_hn_[0] + (1.0f - hpn) * w;  nz = (w - vc_hn_[0]) * vc_henv_ * hiss * 12.0f;
            }
            float cs[2] = { 0.0f, 0.0f };                                            // the built-in carrier (CARRIER is not Send)
            if (cm == 3) { for (int c = 0; c < 2; ++c) { vc_rng_ ^= vc_rng_ << 13;  vc_rng_ ^= vc_rng_ >> 17;  vc_rng_ ^= vc_rng_ << 5;  cs[c] = 0.3f * ((float)(vc_rng_ & 0xFFFFFF) / 8388608.0f - 1.0f); } }
            else if (cm > 0 && pm > 0) {                                                // the carrier sings what the voice sings
                pt_push(m);
                const float tgt = (pm == 2 ? pt_s_ : pt_t_) * ofac;
                if (tgt > 0.0f) pt_f_ = pt_f_ > 0.0f ? pt_f_ + (tgt - pt_f_) * gk : tgt;
                pt_g_ += ((pt_loud_ && pt_f_ > 0.0f ? 1.0f : 0.0f) - pt_g_) * 0.004f;
                if (pt_g_ > 0.0005f && pt_f_ > 0.0f) {
                    const float il = pt_f_ * 0.9985f / sr_, ir = pt_f_ * 1.0015f / sr_;
                    pt_phl_ += il;  if (pt_phl_ >= 1.0f) pt_phl_ -= 1.0f;  pt_phr_ += ir;  if (pt_phr_ >= 1.0f) pt_phr_ -= 1.0f;
                    cs[0] = 0.3f * pt_g_ * vc_osc(cm == 2, pt_phl_, il, pw);  cs[1] = 0.3f * pt_g_ * vc_osc(cm == 2, pt_phr_, ir, pw);
                }
            }
            else if (cm > 0) {
                for (VcVoice& v : vc_v_) {
                    if (v.note < 0) continue;
                    v.g += ((v.on ? 1.0f : 0.0f) - v.g) * 0.004f;
                    if (!v.on && v.g < 0.0005f) { v.note = -1;  continue; }
                    v.nc += ((float)v.note - v.nc) * gg;                                                       // (GLIDE: the pitch moves to the key)
                    const float f = 440.0f * std::exp2((v.nc + (float)(12 * oct - 69)) / 12.0f);
                    const float il = f * 0.9985f / sr_, ir = f * 1.0015f / sr_;             // a hair apart left / right: a wider sound
                    v.phl += il;  if (v.phl >= 1.0f) v.phl -= 1.0f;  v.phr += ir;  if (v.phr >= 1.0f) v.phr -= 1.0f;
                    cs[0] += 0.3f * v.g * vc_osc(cm == 2, v.phl, il, pw);  cs[1] += 0.3f * v.g * vc_osc(cm == 2, v.phr, ir, pw);
                }
            }
            for (int c = 0; c < 2; ++c) {
                const float x = (cm == 0 ? in[2 * i + c] : cs[c]) * clv + dn;
                float acc = 0.0f;
                for (int b = 0; b < nb; ++b) {
                    const float yb = svf_bp(vc_s_[c][b][1], vc_cs_[b], vc_k_, svf_bp(vc_s_[c][b][0], vc_cs_[b], vc_k_, x)) * vc_env_[b];
                    acc += yb;
                    if (c == 0) { const float ay = std::fabs(yb); if (ay > vc_pk_[b]) vc_pk_[b] = ay; }
                }
                out[2 * i + c] += mix * (std::tanh(GAIN * acc) + nz);            // (soft limit: a held tone in a band the voice is loud in must not blast)
            }
        }
        for (int b = 0; b < nb; ++b) { vis_in[b] = vc_env_[b];  vis_out[b] = std::tanh(GAIN * vc_pk_[b]);  vc_pk_[b] = 0.0f; }
        vis_n = nb;
    }
};

}   // namespace fx
