// More aux effects: Flanger, Phaser, Tremolo / Auto-pan, Drive, Filter, Compressor, Bitcrusher, Ring Mod, Stereo Widener, Gate.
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
#include <cstring>
#include <map>
#include <ostream>
#include <string>

namespace fx {

constexpr int GEN_MAX = 7;
enum GenFxId { GEN_FLANGER = 0, GEN_PHASER, GEN_TREMOLO, GEN_DRIVE, GEN_FILTER, GEN_COMP, GEN_CRUSH, GEN_RING, GEN_WIDE, GEN_GATE, GEN_COUNT };      // saved by key name, never by number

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
    void set_rate(float sr) { sr_ = std::clamp(sr, 8000.0f, 96000.0f); }
    void clear() {
        std::memset(fl_buf_, 0, sizeof fl_buf_);  fl_w_ = 0;  fl_fb_[0] = fl_fb_[1] = 0.0f;
        std::memset(ph_z_, 0, sizeof ph_z_);  ph_fb_[0] = ph_fb_[1] = 0.0f;
        std::memset(dr_lp_, 0, sizeof dr_lp_);  std::memset(dr_dc_, 0, sizeof dr_dc_);  std::memset(os_up_, 0, sizeof os_up_);  std::memset(os_dn_, 0, sizeof os_dn_);
        std::memset(sv_, 0, sizeof sv_);
        cp_env_ = 0.0f;  cp_gain_ = 1.0f;
        cr_ph_ = 1.0f;  cr_hold_[0] = cr_hold_[1] = 0.0f;  cr_lp_[0] = cr_lp_[1] = 0.0f;
        wd_lp_ = 0.0f;  gt_env_ = 0.0f;  gt_gain_ = 0.0f;  gt_hold_ = 0;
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
};

}   // namespace fx
