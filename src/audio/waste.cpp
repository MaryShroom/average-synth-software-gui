// WASTE (Wavetable Audio Synthesis & Transmission Engine), see waste.h. This file also holds the TinySoundFont implementation, so
// WASTE can read its preset / region data. The voice code began as a port of TinySoundFont's (MIT, Bernhard Schelling / Daniel Pierce /
// Simon Gilmour et al.) and is growing past it: step 2a = the SoundFont standard's velocity rules and better interpolation.
#include <vector>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <thread>
#include <mutex>
#include <chrono>
// tsf recomputes envelopes and LFOs once per block and holds them constant inside it; 64 (default) makes fast releases audible as crackle, 16 is finer.
#define TSF_RENDER_EFFECTSAMPLEBLOCK 16
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
#define TSF_IMPLEMENTATION
#include "tsf.h"
#include "sampinst.h"
#include "waste.h"
#include "audio.h"                                    // vel_to_gain (for TinySoundFont and the legacy test mode)

std::atomic<int> g_sf_engine{SF_ENGINE_TSF};
std::atomic<bool> g_sf_lowmem{false};
std::atomic<int> g_waste_interp{WASTE_CUBIC};
std::atomic<int> g_waste_atten{WASTE_ATTEN_FLUID};
std::atomic<int> g_waste_loopxf{WASTE_LOOPXF_OFF};
std::atomic<int> g_waste_sendlvl{100};
std::atomic<int> g_waste_steal{WASTE_STEAL_QUIET};
std::atomic<bool> g_waste_legacy{false};

namespace waste {

// Envelope (volume and modulation). Same shape as TinySoundFont's, with the SoundFont standard's rules:
//  - the volume envelope falls in dB at a constant rate, "decay" / "release" being the time for a fall of 100 dB (TinySoundFont uses 80 dB,
//    so its decays and releases fade about 20 % more slowly and its release ends abruptly at -80 dB);
//  - the modulation envelope's attack does not depend on velocity (TinySoundFont shortens it for loud notes).
// `legacy` gives TinySoundFont's behaviour back (parity tests).
static const float ENV_DB_RANGE = 11.512925f;          // ln(10^5): a fall of 100 dB in amplitude
static void env_next(tsf_voice_envelope* e, short seg, float sr, bool legacy) {
    const float K = legacy ? 9.226f : ENV_DB_RANGE;
    switch (seg) {
    case TSF_SEGMENT_NONE:
        e->samplesUntilNextSegment = (int)(e->parameters.delay * sr);
        if (e->samplesUntilNextSegment > 0) { e->segment = TSF_SEGMENT_DELAY; e->segmentIsExponential = TSF_FALSE; e->level = 0.0; e->slope = 0.0; return; }
        /* fall through */
    case TSF_SEGMENT_DELAY:
        e->samplesUntilNextSegment = (int)(e->parameters.attack * sr);
        if (e->samplesUntilNextSegment > 0) {
            if (!e->isAmpEnv && legacy) e->samplesUntilNextSegment = (int)(e->parameters.attack * ((145 - e->midiVelocity) / 144.0f) * sr);
            e->segment = TSF_SEGMENT_ATTACK; e->segmentIsExponential = TSF_FALSE; e->level = 0.0f; e->slope = 1.0f / std::max(1, e->samplesUntilNextSegment); return;
        }
        /* fall through */
    case TSF_SEGMENT_ATTACK:
        e->samplesUntilNextSegment = (int)(e->parameters.hold * sr);
        if (e->samplesUntilNextSegment > 0) { e->segment = TSF_SEGMENT_HOLD; e->segmentIsExponential = TSF_FALSE; e->level = 1.0f; e->slope = 0.0f; return; }
        /* fall through */
    case TSF_SEGMENT_HOLD:
        e->samplesUntilNextSegment = (int)(e->parameters.decay * sr);
        if (e->samplesUntilNextSegment > 0) {
            e->segment = TSF_SEGMENT_DECAY; e->level = 1.0f;
            if (e->isAmpEnv) {
                const float k = -K / e->samplesUntilNextSegment;                  // per sample, in ln(amplitude)
                e->slope = std::exp(k); e->segmentIsExponential = TSF_TRUE;
                if (e->parameters.sustain > 0.0f) e->samplesUntilNextSegment = (int)(std::log(e->parameters.sustain) / k);   // time to reach the sustain level
            } else {
                e->slope = -1.0f / e->samplesUntilNextSegment;
                e->samplesUntilNextSegment = (int)(e->parameters.decay * (1.0f - e->parameters.sustain) * sr);
                e->segmentIsExponential = TSF_FALSE;
            }
            return;
        }
        /* fall through */
    case TSF_SEGMENT_DECAY:
        e->segment = TSF_SEGMENT_SUSTAIN; e->level = e->parameters.sustain; e->slope = 0.0f; e->samplesUntilNextSegment = 0x7FFFFFFF; e->segmentIsExponential = TSF_FALSE; return;
    case TSF_SEGMENT_SUSTAIN:
        e->segment = TSF_SEGMENT_RELEASE;
        e->samplesUntilNextSegment = tsf_voice_envelope_release_samples(e, sr);
        if (e->isAmpEnv) { e->slope = std::exp(-K / std::max(1, e->samplesUntilNextSegment)); e->segmentIsExponential = TSF_TRUE; }
        else { e->slope = -e->level / std::max(1, e->samplesUntilNextSegment); e->segmentIsExponential = TSF_FALSE; }
        return;
    case TSF_SEGMENT_RELEASE:
    default:
        e->segment = TSF_SEGMENT_DONE; e->segmentIsExponential = TSF_FALSE; e->level = e->slope = 0.0f; e->samplesUntilNextSegment = 0x7FFFFFF;
    }
}
static void env_setup(tsf_voice_envelope* e, const tsf_envelope* par, int key, short vel, bool isAmp, float sr, bool legacy) {
    e->parameters = *par;
    if (e->parameters.keynumToHold)  { e->parameters.hold  += e->parameters.keynumToHold  * (60.0f - key); e->parameters.hold  = (e->parameters.hold  < -10000.0f ? 0.0f : tsf_timecents2Secsf(e->parameters.hold)); }
    if (e->parameters.keynumToDecay) { e->parameters.decay += e->parameters.keynumToDecay * (60.0f - key); e->parameters.decay = (e->parameters.decay < -10000.0f ? 0.0f : tsf_timecents2Secsf(e->parameters.decay)); }
    e->midiVelocity = vel; e->isAmpEnv = isAmp;
    env_next(e, TSF_SEGMENT_NONE, sr, legacy);
}
static void env_process(tsf_voice_envelope* e, int n, float sr, bool legacy) {
    if (e->slope) { if (e->segmentIsExponential) e->level *= std::pow(e->slope, (float)n); else e->level += e->slope * n; }
    if ((e->samplesUntilNextSegment -= n) <= 0) env_next(e, e->segment, sr, legacy);
}

struct Voice {
    int  preset = -1, key = 0, channel = 0, heldSustain = 0;
    const tsf_region* region = nullptr;
    double pitchInputTimecents = 0, pitchOutputFactor = 0, pos = 0;
    double glideCents = 0, glideStep = 0;                  // portamento: how far (cents) the note still is from its pitch, and how much of that it loses per sample
    float  noteGainDB = 0, panL = 0, panR = 0;
    bool   legacy = false;                                 // TinySoundFont rules for envelopes, pan and gain steps (tests)
    float  qDb = 0;                                        // the region's filter resonance in dB (before the standard's -3.01)
    short  vel = 127;                                      // the note's velocity (for the soundfont's modulators)
    float  pressVib = 1.0f;                                // the soundfont's channel pressure -> vibrato modulator, as a factor of the standard's 50 cents (0 = the soundfont switches it off)
    float  fcCents = 13500;                                // filter cutoff of this voice: the region's, lowered for soft notes (velocity -> cutoff)
    unsigned playIndex = 0, loopStart = 0, loopEnd = 0;
    tsf_voice_envelope ampenv{}, modenv{};
    tsf_voice_lowpass  lowpass{};
    tsf_voice_lfo      modlfo{}, viblfo{};
};

// ---- the soundfont's modulators ----
// The standard has ten default modulators; a soundfont can change them (same source, destination, amount source and transform: its amount replaces the
// default one, 0 switches it off) and add its own. tsf.h (patched) keeps each region's list. Velocity -> loudness, velocity -> cutoff and channel pressure ->
// vibrato are the engine's own, scaled by the soundfont's amount; the defaults that are the app's controls (volume, pan, expression, effect sends, pitch wheel,
// mod wheel) are left to the app; every other modulator is evaluated here for the sources the engine has (velocity, key, channel pressure, pitch wheel, the
// Sound controllers as CC 71-74) and the destinations it can move (see ModOut).
namespace modu {
struct Def { unsigned src, dest, amtSrc; };
static const Def DEFS[10] = { { 0x0502, 48, 0 }, { 0x0102, 8, 0 }, { 0x000D, 6, 0 }, { 0x0081, 6, 0 }, { 0x0587, 48, 0 },
                              { 0x028A, 17, 0 }, { 0x058B, 48, 0 }, { 0x00DB, 16, 0 }, { 0x00DD, 15, 0 }, { 0x020E, 52, 0x0010 } };
enum { D_VEL_ATT, D_VEL_FC, D_PRESS_VIB, D_MOD_VIB };
static bool same(const tsf_mod& m, const Def& d) { return m.src == d.src && m.dest == d.dest && m.amtSrc == d.amtSrc && m.trans == 0; }
static bool is_default(const tsf_mod& m) { for (const Def& d : DEFS) if (same(m, d)) return true; return false; }
// the region's amount for one of the first four defaults (def when the soundfont does not mention it)
static float amount(const tsf_region* r, int which, float def) {
    for (int i = 0; i < r->nmods; ++i) if (same(r->mods[i], DEFS[which])) return (float)r->mods[i].amount;
    return def;
}
static float concave(float x) { return x >= 1.0f ? 1.0f : x <= 0.0f ? 0.0f : std::min(1.0f, -(40.0f / 96.0f) * std::log10(1.0f - x)); }
static float curve(unsigned type, bool bipolar, bool neg, float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    if (neg) x = 1.0f - x;
    auto uni = [&](float u) { switch (type) { case 1: return concave(u); case 2: return 1.0f - concave(1.0f - u); case 3: return u >= 0.5f ? 1.0f : 0.0f; default: return u; } };
    if (!bipolar) return uni(x);
    if (type == 3) return x >= 0.5f ? 1.0f : -1.0f;
    return x >= 0.5f ? uni(2.0f * x - 1.0f) : -uni(1.0f - 2.0f * x);
}
struct Src { float key, vel, pressure, wheel, range; float cc[128]; };
// the value of one source (field of a modulator); ok = false for a source we do not have (a link to another modulator)
static float source(unsigned f, const Src& s, bool& ok) {
    ok = true;
    if (f == 0) return 1.0f;                                                  // no controller
    const unsigned idx = f & 0x7F, type = (f >> 10) & 0x3F;
    const bool cc = (f & 0x80) != 0, bipolar = (f & 0x200) != 0, neg = (f & 0x100) != 0;
    float x = 0.0f;
    if (cc) x = s.cc[idx];
    else switch (idx) {
        case 2: x = s.vel; break;
        case 3: x = s.key; break;
        case 13: x = s.pressure; break;
        case 14: x = s.wheel; break;
        case 16: x = s.range; break;
        case 10: x = 0.0f; break;
        case 127: ok = false; return 0.0f;
        default: x = 0.0f;
    }
    return curve(type, bipolar, neg, x);
}
struct Out { float fc = 0, q = 0, att = 0, pitch = 0, vib = 0, lfoPitch = 0, lfoFc = 0, lfoVol = 0; bool any = false; };   // cents, cB, cB, cents, cents, cents, cents, cB
static Out evaluate(const tsf_region* r, const Src& s) {
    Out o;
    for (int i = 0; i < r->nmods; ++i) {
        const tsf_mod& m = r->mods[i];
        if (is_default(m)) continue;
        bool ok1, ok2 = true;
        float v = source(m.src, s, ok1);
        if (!ok1) continue;
        v *= (float)m.amount;
        if (m.amtSrc) { const float a = source(m.amtSrc, s, ok2);  if (!ok2) continue;  v *= a; }
        if (m.trans == 2) v = std::fabs(v);
        switch (m.dest) {
            case 8:  o.fc += v;  break;                  // initialFilterFc
            case 9:  o.q += v;  break;                   // initialFilterQ
            case 48: o.att += v;  break;                 // initialAttenuation
            case 51: o.pitch += v * 100.0f;  break;      // coarseTune (semitones)
            case 52: o.pitch += v;  break;               // fineTune (cents)
            case 6:  o.vib += v;  break;                 // vibLfoToPitch
            case 5:  o.lfoPitch += v;  break;            // modLfoToPitch
            case 10: o.lfoFc += v;  break;               // modLfoToFilterFc
            case 13: o.lfoVol += v;  break;              // modLfoToVolume
            default: continue;
        }
        o.any = true;
    }
    return o;
}
}  // namespace modu

struct Chan {
    int   preset = 0, wheel = 8192;
    bool  sustain = false;
    float panOffset = 0, gainDB = 0, pitchRange = 2, tuning = 0;
    float ctl[WCTL_COUNT] = { 0, 0, 0, 0, 0 };            // brightness, resonance, release, attack: -1..+1; pressure 0..1
    float portaTime = 0;                                   // portamento: the glide time in seconds (0 = off)
    int   nextFrom = -1;  float nextFromSec = 0.0f;        // MIDI CC 84: the next note glides from this key (once), in this time when portamento is off
    bool  oneShot = false;                                 // one-shot keys: a key up does not end a sound that does not loop
    bool  portaLegato = false;                             // portamento only between overlapping keys, and then the same note slides (no new attack)
    int   lastKey = -1;                                    // the last key played on this channel: the next note glides from it
    smp::HeldKeys held;                                    // the keys that are down (legato portamento: the note slides back to the one before when the newest is let go)
};

class Player {
public:
    explicit Player(tsf* t) : t_(t) {}
    int  maxVoices = 0;                                   // 0 = grow on demand (not used by the app)
    void set_max(int n) {
        if (n < (int)v_.size()) for (int i = n; i < (int)v_.size(); ++i) v_[i].preset = -1;
        v_.resize(n);
        maxVoices = n;
    }
    float rate() const { return t_->outSampleRate; }

    // ---- channel state ----
    void set_preset(int ch, int p)  { c_[ch].preset = p; }
    void set_tuning(int ch, float s) { if (c_[ch].tuning == s) return; c_[ch].tuning = s; apply_pitch(ch); }
    void set_range(int ch, float r)  { if (c_[ch].pitchRange == r) return; c_[ch].pitchRange = r; if (c_[ch].wheel != 8192) apply_pitch(ch); }
    float get_range(int ch) const    { return c_[ch].pitchRange; }
    void set_wheel(int ch, int w)    { if (c_[ch].wheel == w) return; c_[ch].wheel = w; apply_pitch(ch); }
    void set_volume(int ch, float v) {
        const float db = tsf_gainToDecibels(v);
        if (db == c_[ch].gainDB) return;
        for (auto& x : v_) if (x.preset != -1 && x.channel == ch) x.noteGainDB += db - c_[ch].gainDB;
        c_[ch].gainDB = db;
    }
    void set_pan(int ch, float pan) {
        for (auto& x : v_) if (x.preset != -1 && x.channel == ch) pan_factors(x, x.region->pan + pan - 0.5f);
        c_[ch].panOffset = pan - 0.5f;
    }
    void set_porta(int ch, float seconds) { c_[ch].portaTime = seconds; }
    void set_next_from(int ch, int key, float seconds) { c_[ch].nextFrom = key;  c_[ch].nextFromSec = seconds; }
    void set_porta_legato(int ch, bool on) { c_[ch].portaLegato = on; }
    void set_oneshot(int ch, bool on) { c_[ch].oneShot = on; }
    bool oneshot(int ch) const { return c_[ch].oneShot; }
    void set_ctl(int ch, int k, float v) {
        if (k < 0 || k >= WCTL_COUNT) return;
        if (k == WCTL_PRESSURE) { c_[ch].ctl[k] = std::clamp(v, 0.0f, 1.0f); return; }
        c_[ch].ctl[k] = std::clamp(v, -1.0f, 1.0f);
    }
    void set_sustain(int ch, bool on) {
        if (c_[ch].sustain == on) return;
        c_[ch].sustain = on;
        if (on) return;
        for (auto& x : v_) if (x.preset != -1 && x.channel == ch && x.ampenv.segment < TSF_SEGMENT_RELEASE && x.heldSustain) end(x);
    }

    // ---- notes ----
    // velocity: MIDI 1..127. The SoundFont standard sets a note's loudness from it with the concave curve (attenuation = -40 log10(v/127) dB,
    // at most 96 dB) and its filter cutoff with a linear one (up to 2400 cents lower for the softest notes); the velocity layers
    // of the instrument are picked by the real velocity.
    void note_on(int ch, int key, int velocity) {
        if (velocity <= 0) { note_off(ch, key); return; }
        const int pi = c_[ch].preset;
        if (pi < 0 || pi >= t_->presetNum) return;
        velocity = std::min(velocity, 127);
        c_[ch].held.push(key);
        int prevKey = c_[ch].lastKey;  c_[ch].lastKey = key;                         // (portamento glides from it)
        float pTime = c_[ch].portaTime;
        bool fromCC = false;
        if (c_[ch].nextFrom >= 0) {                                                  // CC 84: this note glides from the key it named, once
            fromCC = true;  prevKey = c_[ch].nextFrom;  if (pTime <= 0.0f) pTime = c_[ch].nextFromSec;  c_[ch].nextFrom = -1;
        }
        const bool legacy = g_waste_legacy.load(std::memory_order_relaxed);
        const float legacyGain = legacy ? vel_to_gain(velocity) : 1.0f;      // what TinySoundFont would be given
        const short midiVel = legacy ? (short)(legacyGain * 127) : (short)velocity;
        const float velDB = legacy ? tsf_gainToDecibels(1.0f / legacyGain) : velocity_attenuation_db(velocity);
        const float velFc = legacy ? 0.0f : -2400.0f * (127 - velocity) / 127.0f;
        if (!legacy && c_[ch].portaLegato && pTime > 0.0f && prevKey >= 0 && prevKey != key) {      // legato portamento: the last key is still down, so its note (all its layers) slides to this key, with no new attack
            int moved = 0;
            for (auto& x : v_) {
                if (x.preset != pi || x.channel != ch || x.key != prevKey || x.ampenv.segment >= TSF_SEGMENT_RELEASE || x.heldSustain) continue;
                x.glideCents += (double)(prevKey - key) * 100.0;                  // (the pitch it has now, as an offset from the new key)
                x.key = key;  calc_pitch(x, shift(c_[ch]));
                x.glideStep = std::fabs(x.glideCents) / ((double)pTime * rate());
                ++moved;
            }
            if (moved) return;
        }
        const unsigned playIndex = playIndex_++;
        tsf_preset& P = t_->presets[pi];
        for (tsf_region* r = P.regions, *re = r + P.regionNum; r != re; ++r) {
            if (key < r->lokey || key > r->hikey || midiVel < r->lovel || midiVel > r->hivel) continue;
            Voice* voice = nullptr;
            if (r->group) {
                for (auto& x : v_) {
                    if (x.preset == pi && x.region->group == r->group) end_quick(x);
                    else if (x.preset == -1 && !voice) voice = &x;
                }
            } else for (auto& x : v_) if (x.preset == -1) { voice = &x; break; }
            if (!voice) {
                // every voice busy: take the one furthest into its release; failing that (WASTE_STEAL_QUIET / _OLDEST) the quietest or the oldest sounding one
                // (never a layer of this very note), otherwise this layer is not played
                int best = -999999999;
                for (auto& x : v_) if (x.ampenv.segment == TSF_SEGMENT_RELEASE) {
                    const int done = tsf_voice_envelope_release_samples(&x.ampenv, rate()) - x.ampenv.samplesUntilNextSegment;
                    if (done > best) { best = done; voice = &x; }
                }
                const int steal = g_waste_steal.load(std::memory_order_relaxed);
                if (!voice && steal != WASTE_STEAL_RELEASE) {
                    float bestLvl = 1e30f; unsigned bestAge = playIndex;
                    for (auto& x : v_) {
                        if (x.playIndex == playIndex) continue;
                        if (steal == WASTE_STEAL_QUIET) {
                            const float lvl = x.ampenv.level * tsf_decibelsToGain(x.noteGainDB);
                            if (lvl < bestLvl) { bestLvl = lvl; voice = &x; }
                        } else if (!voice || x.playIndex - bestAge > 0x7fffffffu) {     // the smallest play index = the oldest (wrap-safe)
                            bestAge = x.playIndex; voice = &x;
                        }
                    }
                }
                if (!voice) continue;
                voice->preset = -1;
            }
            Voice& v = *voice;
            v.region = r; v.preset = pi; v.key = key; v.channel = ch; v.playIndex = playIndex; v.heldSustain = 0;
            v.legacy = legacy;
            v.vel = (short)velocity;
            const float attK = legacy ? 1.0f : modu::amount(r, modu::D_VEL_ATT, 960.0f) / 960.0f;               // the soundfont's amounts for the default modulators
            const float fcK  = legacy ? 1.0f : modu::amount(r, modu::D_VEL_FC, -2400.0f) / -2400.0f;
            v.pressVib = legacy ? 1.0f : modu::amount(r, modu::D_PRESS_VIB, 50.0f) / 50.0f;
            v.noteGainDB = t_->globalGainDB - r->attenuation * atten_scale(legacy) - velDB * attK + c_[ch].gainDB;
            v.fcCents = (float)r->initialFilterFc + velFc * fcK;
            calc_pitch(v, shift(c_[ch]));
            v.glideCents = 0.0;  v.glideStep = 0.0;
            if (!legacy && pTime > 0.0f && prevKey >= 0 && prevKey != key && (!c_[ch].portaLegato || fromCC)) {     // portamento (not in Legato mode, where a note that overlaps nothing is a plain note; CC 84 still glides): the note starts at the last key's pitch and slides to its own in the glide time
                v.glideCents = (prevKey - key) * 100.0;
                v.glideStep = std::fabs(v.glideCents) / ((double)pTime * rate());
            }
            pan_factors(v, r->pan + c_[ch].panOffset);
            v.pos = r->offset;
            const bool doLoop = (r->loop_mode != TSF_LOOPMODE_NONE && r->loop_start < r->loop_end);
            v.loopStart = doLoop ? r->loop_start : 0;
            v.loopEnd   = doLoop ? r->loop_end : 0;
            tsf_envelope ae = r->ampenv, me = r->modenv;
            if (!legacy && c_[ch].ctl[WCTL_ATTACK] != 0) { const float f = std::exp2(2.0f * c_[ch].ctl[WCTL_ATTACK]); ae.attack *= f; me.attack *= f; }     // CC 73
            env_setup(&v.ampenv, &ae, key, midiVel, true,  rate(), legacy);
            env_setup(&v.modenv, &me, key, midiVel, false, rate(), legacy);
            const float fc = ((legacy ? v.fcCents <= 13500 : v.fcCents < 13500) ? tsf_cents2Hertz(v.fcCents) / rate() : 1.0f);      // 13500 cents = filter off (the standard)
            // resonance: initialFilterQ is in centibels; the standard's 0 means a flat (Butterworth) filter, Q = 0.707, i.e. 3.01 dB under TinySoundFont's reading
            v.qDb = std::min(r->initialFilterQ / 10.0f, 96.0f);
            v.lowpass.QInv = legacy ? 1.0 / std::pow(10.0, (r->initialFilterQ / 10.0f) / 20.0)
                                    : 1.0 / std::pow(10.0, (std::min(r->initialFilterQ / 10.0f, 96.0f) - 3.01f) / 20.0);
            v.lowpass.z1 = v.lowpass.z2 = 0;
            v.lowpass.active = (fc < 0.499f);
            if (v.lowpass.active) tsf_voice_lowpass_setup(&v.lowpass, fc);
            tsf_voice_lfo_setup(&v.modlfo, r->delayModLFO, r->freqModLFO, rate());
            tsf_voice_lfo_setup(&v.viblfo, r->delayVibLFO, r->freqVibLFO, rate());
        }
    }
    void note_off(int ch, int key) {
        c_[ch].held.remove(key);
        if (c_[ch].oneShot) {                                                    // one-shot keys: a note that does not loop plays out; the layers that loop end as usual
            for (auto& x : v_) {
                if (x.preset == -1 || x.channel != ch || x.key != key || x.ampenv.segment >= TSF_SEGMENT_RELEASE || x.heldSustain || x.loopStart >= x.loopEnd) continue;
                if (c_[ch].sustain) x.heldSustain = 1; else end(x);
            }
            return;
        }
        if (c_[ch].portaLegato && c_[ch].portaTime > 0.0f && c_[ch].held.n > 0 && !g_waste_legacy.load(std::memory_order_relaxed)) {      // legato: another key is still down, so the note slides back to it instead of ending
            const int top = c_[ch].held.top();  int moved = 0;
            bool topSounds = false;                                                  // the newest key has a note of its own (it did not slide): then this key's note just ends, nothing is left doubled
            for (auto& x : v_) if (x.preset != -1 && x.channel == ch && x.key == top && x.ampenv.segment < TSF_SEGMENT_RELEASE && !x.heldSustain) { topSounds = true;  break; }
            for (auto& x : v_) {
                if (topSounds) break;
                if (x.preset == -1 || x.channel != ch || x.key != key || x.ampenv.segment >= TSF_SEGMENT_RELEASE || x.heldSustain) continue;
                x.glideCents += (double)(key - top) * 100.0;
                x.key = top;  calc_pitch(x, shift(c_[ch]));
                x.glideStep = std::fabs(x.glideCents) / ((double)c_[ch].portaTime * rate());
                ++moved;
            }
            if (moved) { c_[ch].lastKey = top;  return; }
        }
        if (c_[ch].portaLegato && c_[ch].held.n == 0) {                          // legato: the last key is up, nothing is to be left sounding on its key (whatever slid there)
            for (auto& x : v_) if (x.preset != -1 && x.channel == ch && x.key == key && x.ampenv.segment < TSF_SEGMENT_RELEASE && !x.heldSustain) { if (c_[ch].sustain) x.heldSustain = 1; else end(x); }
            return;
        }
        // ends the oldest sounding note of that key (all its layers); with sustain on it is only marked as held
        Voice* first = nullptr;
        for (auto& x : v_) {
            if (x.preset == -1 || x.channel != ch || x.key != key || x.ampenv.segment >= TSF_SEGMENT_RELEASE || x.heldSustain) continue;
            if (!first || x.playIndex < first->playIndex) first = &x;
        }
        if (!first) return;
        const unsigned idx = first->playIndex;
        for (auto& x : v_) {
            if (x.preset == -1 || x.channel != ch || x.key != key || x.playIndex != idx || x.ampenv.segment >= TSF_SEGMENT_RELEASE || x.heldSustain) continue;
            if (c_[ch].sustain) x.heldSustain = 1; else end(x);
        }
    }
    // ---- TinySoundFont: portamento. TinySoundFont plays the notes; this keeps what WASTE keeps for them (the keys that are down, the last key) ----
    void clear_held(int ch) { c_[ch].held.clear(); }
    void clear_held_all()   { for (auto& c : c_) c.held.clear(); }
    // a key goes down: `cents` = how far from its own pitch the new note starts (0 = no glide), over `secs`; `legatoFrom` >= 0: the sounding note of that key should slide to this key instead
    void tsf_porta_on(int ch, int key, double& cents, double& secs, int& legatoFrom) {
        Chan& C = c_[ch];
        const bool wasHeld = C.held.n > 0;
        C.held.push(key);
        int prevKey = C.lastKey;  C.lastKey = key;
        float pTime = C.portaTime;
        if (C.nextFrom >= 0) { prevKey = C.nextFrom;  if (pTime <= 0.0f) pTime = C.nextFromSec;  C.nextFrom = -1; }
        cents = 0.0;  secs = pTime;  legatoFrom = -1;
        if (pTime <= 0.0f || prevKey < 0 || prevKey == key) return;
        if (C.portaLegato) { if (wasHeld) legatoFrom = prevKey;  return; }          // (a legato note with no key down before it does not glide)
        cents = (double)(prevKey - key) * 100.0;
    }
    // a key goes up: what to do with the notes. 0 = end that key as usual; 1 = (legato) the sounding note slides back from `from` to `to`; 2 = (legato) the last key is up: end `endKey`; 3 = nothing
    int tsf_porta_off(int ch, int key, int& from, int& to, double& secs, int& endKey) {
        Chan& C = c_[ch];
        C.held.remove(key);
        if (!C.portaLegato || C.portaTime <= 0.0f) return 0;
        if (C.held.n > 0) {
            if (key != C.lastKey) return 3;
            from = key;  to = C.held.top();  secs = C.portaTime;  C.lastKey = to;  return 1;
        }
        endKey = C.lastKey;  return 2;
    }
    void off_all(int ch)    { c_[ch].held.clear();  for (auto& x : v_) if (x.preset != -1 && x.channel == ch && x.ampenv.segment < TSF_SEGMENT_RELEASE) end(x); }
    void off_all()          { for (auto& c : c_) c.held.clear();  for (auto& x : v_) if (x.preset != -1 && x.ampenv.segment < TSF_SEGMENT_RELEASE) end(x); }
    void sounds_off(int ch) { c_[ch].held.clear();  for (auto& x : v_) if (x.preset != -1 && x.channel == ch && (x.ampenv.segment < TSF_SEGMENT_RELEASE || x.ampenv.parameters.release)) end_quick(x); }
    void kill_all()         { for (auto& c : c_) c.held.clear();  for (auto& x : v_) x.preset = -1; }
    int  active() const     { int n = 0; for (auto& x : v_) if (x.preset != -1) ++n; return n; }

    // rev / cho (optional, stereo, already cleared by the caller): the soundfont's own reverb / chorus send of every voice is added there
    // (the part of the voice that goes to the effect, before the channel's volume trim is applied by the caller). Returns true when something was sent.
    bool render(float* out, int frames, bool mixing, float* rev = nullptr, float* cho = nullptr) {
        if (!mixing) std::memset(out, 0, sizeof(float) * 2 * frames);
        wet_ = false;
        const float lvl = g_waste_sendlvl.load(std::memory_order_relaxed) * 0.00001f;   // generator (tenths of a percent, 1000 = all) / 1000 x level percent / 100
        for (auto& x : v_) if (x.preset != -1) {
            const bool own = !x.legacy;
            sr_rev_ = (own && rev) ? x.region->reverbSend * lvl : 0.0f;  sr_cho_ = (own && cho) ? x.region->chorusSend * lvl : 0.0f;
            rbuf_ = rev;  cbuf_ = cho;
            render_voice(x, out, frames);
        }
        return wet_;
    }

private:
    tsf* t_;
    float sr_rev_ = 0, sr_cho_ = 0, *rbuf_ = nullptr, *cbuf_ = nullptr; bool wet_ = false;   // the voice being rendered: its send amounts and the send buffers
    std::vector<Voice> v_;
    Chan c_[16];
    unsigned playIndex_ = 0;

    static constexpr int SINC_PHASES = 256;
    // 8-point Blackman-Harris windowed sinc: for each of 256 fractions, the weights of the points p-3 .. p+4 (each phase sums to 1)
    static const float* sinc_table() {
        static float tab[(SINC_PHASES + 1) * 8];
        static bool ready = false;
        if (!ready) {
            for (int ph = 0; ph <= SINC_PHASES; ++ph) {
                const double a = (double)ph / SINC_PHASES; double sum = 0, w[8];
                for (int j = 0; j < 8; ++j) {
                    const double x = (j - 3) - a;                                 // distance from the wanted position, -4 .. +4
                    const double sx = (std::fabs(x) < 1e-9) ? 1.0 : std::sin(M_PI * x) / (M_PI * x);
                    const double t = (x + 4.0) / 8.0;                             // 0 .. 1 across the window
                    const double win = 0.35875 - 0.48829 * std::cos(2 * M_PI * t) + 0.14128 * std::cos(4 * M_PI * t) - 0.01168 * std::cos(6 * M_PI * t);
                    w[j] = sx * win; sum += w[j];
                }
                for (int j = 0; j < 8; ++j) tab[ph * 8 + j] = (float)(w[j] / sum);
            }
            ready = true;
        }
        return tab;
    }
    // The soundfont's "initial attenuation" is in centibels. TinySoundFont reads each as 0.01 dB; the SoundFont standard says 0.1 dB;
    // FluidSynth (and the Creative engine soundfonts were tuned on) use 0.04 dB. tsf's region value is already x0.01.
    static float atten_scale(bool legacy) {
        if (legacy) return 1.0f;
        switch (g_waste_atten.load(std::memory_order_relaxed)) { case WASTE_ATTEN_TSF: return 1.0f; case WASTE_ATTEN_SPEC: return 10.0f; default: return 4.0f; }
    }
    // The same windowed sinc as a continuous table (u = -4 .. +4 zero crossings, 256 steps per unit, linear between), for the band-limited reading below
    static constexpr int KRES = 256;
    static const float* kernel_table() {
        static float tab[8 * KRES + 2];
        static bool ready = false;
        if (!ready) {
            for (int i = 0; i <= 8 * KRES; ++i) {
                const double u = (double)i / KRES - 4.0;
                const double sx = (std::fabs(u) < 1e-9) ? 1.0 : std::sin(M_PI * u) / (M_PI * u);
                const double t = (u + 4.0) / 8.0;
                tab[i] = (float)(sx * (0.35875 - 0.48829 * std::cos(2 * M_PI * t) + 0.14128 * std::cos(4 * M_PI * t) - 0.01168 * std::cos(6 * M_PI * t)));
            }
            tab[8 * KRES + 1] = 0;
            ready = true;
        }
        return tab;
    }
    static float velocity_attenuation_db(int v) { return std::min(96.0f, -40.0f * std::log10(v / 127.0f)); }
    static float shift(const Chan& c) { return c.wheel == 8192 ? c.tuning : (c.wheel / 16383.0f * c.pitchRange * 2.0f) - c.pitchRange + c.tuning; }
    void apply_pitch(int ch) { const float s = shift(c_[ch]); for (auto& x : v_) if (x.preset != -1 && x.channel == ch) calc_pitch(x, s); }
    void calc_pitch(Voice& v, float pitchShift) const {
        const tsf_region* r = v.region;
        const double note = v.key + r->transpose + r->tune / 100.0;
        double adj = r->pitch_keycenter + (note - r->pitch_keycenter) * (r->pitch_keytrack / 100.0);
        if (pitchShift) adj += pitchShift;
        v.pitchInputTimecents = adj * 100.0;
        v.pitchOutputFactor = r->sample_rate / (tsf_timecents2Secsd(r->pitch_keycenter * 100.0) * rate());
    }
    static void pan_factors(Voice& v, float pan) {          // pan -0.5 (left) .. +0.5 (right)
        if      (pan <= -0.5f) { v.panL = 1.0f; v.panR = 0.0f; }
        else if (pan >=  0.5f) { v.panL = 0.0f; v.panR = 1.0f; }
        else if (v.legacy) { v.panL = std::sqrt(0.5f - pan); v.panR = std::sqrt(0.5f + pan); }
        else { const float a = (pan + 0.5f) * 1.5707963f; v.panL = std::cos(a); v.panR = std::sin(a); }      // constant power (sine / cosine), as the standard
    }
    void end(Voice& v) {                                   // note off: go to release (a sustain-loop stops looping)
        if (!v.legacy && c_[v.channel].ctl[WCTL_RELEASE] != 0) {                              // CC 72
            const float f = std::exp2(2.0f * c_[v.channel].ctl[WCTL_RELEASE]);
            v.ampenv.parameters.release *= f; v.modenv.parameters.release *= f;
        }
        env_next(&v.ampenv, TSF_SEGMENT_SUSTAIN, rate(), v.legacy);
        env_next(&v.modenv, TSF_SEGMENT_SUSTAIN, rate(), v.legacy);
        if (v.region->loop_mode == TSF_LOOPMODE_SUSTAIN) v.loopEnd = v.loopStart;
    }
    void end_quick(Voice& v) {                             // fast fade (10 ms)
        v.ampenv.parameters.release = 0.0f; env_next(&v.ampenv, TSF_SEGMENT_SUSTAIN, rate(), v.legacy);
        v.modenv.parameters.release = 0.0f; env_next(&v.modenv, TSF_SEGMENT_SUSTAIN, rate(), v.legacy);
    }

    void render_voice(Voice& v, float* out, int n) {
        const tsf_region* region = v.region;
        const short* input = t_->fontSamples;                                      // 16-bit samples: read as short, scaled by TSF_S16_TO_FLOAT once per point
        const bool updateModEnv = (region->modEnvToPitch || region->modEnvToFilterFc);
        const Chan& chn = c_[v.channel];
        const float bright = v.legacy ? 0.0f : chn.ctl[WCTL_BRIGHT] * 2400.0f, resDb = v.legacy ? 0.0f : chn.ctl[WCTL_RES] * 12.0f, press = v.legacy ? 0.0f : chn.ctl[WCTL_PRESSURE];
        // the soundfont's own modulators (not for the TinySoundFont-identical test mode)
        modu::Out mo;
        if (!v.legacy && region->nmods > 0) {
            modu::Src ms{};
            ms.key = v.key / 127.0f;  ms.vel = v.vel / 127.0f;  ms.pressure = press;  ms.wheel = std::clamp(chn.wheel, 0, 16383) / 16383.0f;  ms.range = std::clamp(chn.pitchRange / 127.0f, 0.0f, 1.0f);
            ms.cc[71] = 0.5f * (chn.ctl[WCTL_RES] + 1.0f);  ms.cc[72] = 0.5f * (chn.ctl[WCTL_RELEASE] + 1.0f);
            ms.cc[73] = 0.5f * (chn.ctl[WCTL_ATTACK] + 1.0f);  ms.cc[74] = 0.5f * (chn.ctl[WCTL_BRIGHT] + 1.0f);
            mo = modu::evaluate(region, ms);
        }
        const float pressVibCents = 50.0f * press * v.pressVib;                  // channel pressure -> vibrato (the soundfont may change its amount)
        const float exAttDB = mo.att * 0.01f * atten_scale(v.legacy);
        const bool updateModLFO = (v.modlfo.delta && (region->modLfoToPitch || region->modLfoToFilterFc || region->modLfoToVolume || mo.lfoPitch != 0.0f || mo.lfoFc != 0.0f || mo.lfoVol != 0.0f));
        const bool updateVibLFO = (v.viblfo.delta && (region->vibLfoToPitch || pressVibCents != 0.0f || mo.vib != 0.0f));
        const bool isLooping = (v.loopStart < v.loopEnd);
        const unsigned loopStart = v.loopStart, loopEnd = v.loopEnd;
        const double sampleEnd = (double)region->end, loopEndD = (double)loopEnd + 1.0;
        double pos = v.pos;
        tsf_voice_lowpass lp = v.lowpass;
        const bool dynLp = (region->modLfoToFilterFc || region->modEnvToFilterFc || bright != 0.0f || resDb != 0.0f || mo.fc != 0.0f || mo.q != 0.0f || mo.lfoFc != 0.0f);
        const float sr = rate();
        float fc0 = 0, lfoToFc = 0, envToFc = 0;
        if (dynLp) fc0 = v.fcCents + bright + mo.fc, lfoToFc = (float)region->modLfoToFilterFc + mo.lfoFc, envToFc = (float)region->modEnvToFilterFc;
        const bool dynPitch = (v.glideCents != 0.0 || region->modLfoToPitch || region->modEnvToPitch || region->vibLfoToPitch || pressVibCents != 0.0f || mo.pitch != 0.0f || mo.vib != 0.0f || mo.lfoPitch != 0.0f);
        double ratio = 0; float lfoToPitch = 0, vibToPitch = 0, envToPitch = 0;
        if (dynPitch) lfoToPitch = (float)region->modLfoToPitch + mo.lfoPitch, vibToPitch = (float)region->vibLfoToPitch + pressVibCents + mo.vib, envToPitch = (float)region->modEnvToPitch;
        else ratio = tsf_timecents2Secsd(v.pitchInputTimecents) * v.pitchOutputFactor;
        const bool dynGain = (region->modLfoToVolume != 0 || mo.lfoVol != 0.0f);
        float noteGain = 0, lfoToVol = 0;
        if (dynGain) lfoToVol = ((float)region->modLfoToVolume + mo.lfoVol) * 0.1f; else noteGain = tsf_decibelsToGain(v.noteGainDB - exAttDB);
        float* o = out;
        float* ro = rbuf_; float* co = cbuf_; const float sRev = sr_rev_, sCho = sr_cho_;
        if (sRev > 0.0f || sCho > 0.0f) wet_ = true;
        const int interp = g_waste_legacy.load(std::memory_order_relaxed) ? WASTE_LINEAR : g_waste_interp.load(std::memory_order_relaxed);
        const float* sinc = (interp == WASTE_SINC8) ? sinc_table() : nullptr;
        auto fwd = [&](unsigned i) { return (isLooping && i > loopEnd) ? loopStart + (i - loopEnd - 1) : i; };   // the point after loopEnd is loopStart
        const float* ktab = (interp == WASTE_SINC8) ? kernel_table() : nullptr;
        const unsigned loopLen = loopEnd - loopStart + 1;
        unsigned xf = 0;                                                          // crossfade length at the loop join, in samples
        if (isLooping && !v.legacy) {
            const int m = g_waste_loopxf.load(std::memory_order_relaxed);
            if (m) xf = std::min<unsigned>((unsigned)(sr * (m == WASTE_LOOPXF_SHORT ? 0.005f : 0.020f)), loopLen / 2);
        }
        double scale = 1.0; int half = 4;                                          // band-limited reading: kernel `scale` times wider when the sample is played up
        // one point of the sample at p + a, with the loop wrap (wrap) or without
        auto rd = [&](unsigned p, float a, bool wrap) -> float {
            auto ix = [&](unsigned i) { return wrap ? fwd(i) : i; };
            if (interp == WASTE_LINEAR) {                                         // two points (as TinySoundFont)
                const unsigned np = wrap ? (p >= loopEnd && isLooping ? loopStart : p + 1) : p + 1;
                return ((float)input[p] * (1.0f - a) + (float)input[np] * a) * TSF_S16_TO_FLOAT;
            }
            if (interp == WASTE_CUBIC) {                                          // four points, Hermite (Catmull-Rom)
                const float ym = (float)input[p > 0 ? p - 1 : 0], y0 = (float)input[p], y1 = (float)input[ix(p + 1)], y2 = (float)input[ix(p + 2)];
                const float c1 = 0.5f * (y1 - ym), c2 = ym - 2.5f * y0 + 2.0f * y1 - 0.5f * y2, c3 = 0.5f * (y2 - ym) + 1.5f * (y0 - y1);
                return (((c3 * a + c2) * a + c1) * a + y0) * TSF_S16_TO_FLOAT;
            }
            float sum = 0;
            if (scale <= 1.0) {                                                   // eight points, windowed sinc (table of 256 phases)
                const float* k = sinc + (int)(a * SINC_PHASES + 0.5f) * 8;
                for (int j = 0; j < 8; ++j) { const int i = (int)p + j - 3; sum += (float)input[i < 0 ? 0 : ix((unsigned)i)] * k[j]; }
            } else {                                                              // played up: low-pass at the new Nyquist with a wider kernel, so nothing aliases
                const float inv = (float)(1.0 / scale);
                for (int j = -half + 1; j <= half; ++j) {
                    const float x = ((float)j - a) * inv * KRES + 4.0f * KRES;      // position in the kernel table
                    if (x < 0.0f || x >= 8.0f * KRES) continue;
                    const int xi = (int)x; const float xr = x - xi;
                    const float w = (ktab[xi] + (ktab[xi + 1] - ktab[xi]) * xr) * inv;
                    const int i = (int)p + j;
                    sum += (float)input[i < 0 ? 0 : ix((unsigned)i)] * w;
                }
            }
            return sum * TSF_S16_TO_FLOAT;
        };

        while (n) {
            int block = (n > TSF_RENDER_EFFECTSAMPLEBLOCK ? TSF_RENDER_EFFECTSAMPLEBLOCK : n);
            n -= block;
            // the filter's four coefficients move in a straight line from the old block's to the new block's, so a cutoff sweep has no steps
            tsf_voice_lowpass lpNew = lp; bool ramp = false;
            if (dynLp) {
                const float fres = fc0 + v.modlfo.level * lfoToFc + v.modenv.level * envToFc;
                const float f = ((v.legacy ? fres <= 13500 : fres < 13500) ? tsf_cents2Hertz(fres) / sr : 1.0f);
                if (v.legacy) {
                    lp.active = (f < 0.499f);
                    if (lp.active) tsf_voice_lowpass_setup(&lp, f);
                } else {
                    lpNew.active = (f < 0.499f);
                    lpNew.QInv = 1.0 / std::pow(10.0, (std::clamp(v.qDb + resDb + mo.q * 0.1f, 0.0f, 96.0f) - 3.01f) / 20.0);
                    if (lpNew.active) tsf_voice_lowpass_setup(&lpNew, f);
                    ramp = lp.active && lpNew.active;
                    if (!ramp) lp = lpNew;                                // switching on or off: take the new one at once
                }
            }
            const int blockN = block;
            double da0 = 0, da1 = 0, db1 = 0, db2 = 0;
            if (ramp) { da0 = (lpNew.a0 - lp.a0) / blockN; da1 = (lpNew.a1 - lp.a1) / blockN; db1 = (lpNew.b1 - lp.b1) / blockN; db2 = (lpNew.b2 - lp.b2) / blockN; }
            double ratio_glide = 0.0;
            if (v.glideCents != 0.0) {                                 // portamento: a straight slide (in cents) to the note's own pitch
                const double d = v.glideStep * blockN;
                ratio_glide = v.glideCents;
                v.glideCents = std::fabs(v.glideCents) <= d ? 0.0 : v.glideCents - std::copysign(d, v.glideCents);
            }
            if (dynPitch)
                ratio = tsf_timecents2Secsd(v.pitchInputTimecents + ratio_glide + mo.pitch + (v.modlfo.level * lfoToPitch + v.viblfo.level * vibToPitch + v.modenv.level * envToPitch)) * v.pitchOutputFactor;
            if (dynGain) noteGain = tsf_decibelsToGain(v.noteGainDB - exAttDB + v.modlfo.level * lfoToVol);
            if (interp == WASTE_SINC8) { scale = ratio > 1.05 ? std::min(ratio, 4.0) : 1.0; half = (int)std::ceil(4.0 * scale); }
            const float gainMono = noteGain * v.ampenv.level;

            env_process(&v.ampenv, block, sr, v.legacy);
            if (updateModEnv) env_process(&v.modenv, block, sr, v.legacy);
            if (updateModLFO) tsf_voice_lfo_process(&v.modlfo, block);
            if (updateVibLFO) tsf_voice_lfo_process(&v.viblfo, block);

            // the volume envelope's level moves in a straight line from this block's start to its end (TinySoundFont holds it for the whole block)
            const float gainEnd = v.legacy ? gainMono : noteGain * v.ampenv.level;
            const float dg = (gainEnd - gainMono) / blockN;
            float g = gainMono;
            while (block-- && pos < sampleEnd) {
                const float gl = g * v.panL, gr = g * v.panR;
                g += dg;
                const unsigned p = (unsigned)pos;
                const float a = (float)(pos - p);
                float val = rd(p, a, true);
                if (xf && pos >= loopEndD - xf && p >= loopLen) {                  // end of the loop: fade into the audio that comes just before the loop start
                    const float w = (float)((pos - (loopEndD - xf)) / xf);
                    val += (rd(p - loopLen, a, false) - val) * w;
                }
                if (lp.active) val = tsf_voice_lowpass_process(&lp, val);
                if (ramp) { lp.a0 += da0; lp.a1 += da1; lp.b1 += db1; lp.b2 += db2; }
                const float ol = val * gl, orr = val * gr;
                *o++ += ol;
                *o++ += orr;
                if (sRev > 0.0f) { *ro++ += ol * sRev; *ro++ += orr * sRev; }
                if (sCho > 0.0f) { *co++ += ol * sCho; *co++ += orr * sCho; }
                pos += ratio;
                if (pos >= loopEndD && isLooping) pos -= (loopEnd - loopStart + 1.0);
            }
            if (pos >= sampleEnd || v.ampenv.segment == TSF_SEGMENT_DONE) { v.preset = -1; return; }
        }
        v.pos = pos;
        if (lp.active || dynLp) v.lowpass = lp;
    }
};

} // namespace waste

// ---------------------------------------------------------------------------------------------------------------------

static void kill_tsf_voices(tsf* t) { for (int i = 0; i < t->voiceNum; ++i) t->voices[i].playingPreset = -1; }

// the engine that holds the notes may change at any time; whatever the old one was playing stops at once
static int engine(SfInst* f) {
    const int e = g_sf_engine.load(std::memory_order_relaxed);
    if (e != f->cur) {
        if (f->cur == SF_ENGINE_TSF) { kill_tsf_voices(f->t);  if (f->own) f->own->clear_held_all(); } else if (f->own) f->own->kill_all();
        f->cur = e;
    }
    return e;
}

// ---- Low memory mode: the soundfont's samples stay on disk (memory-mapped) and are brought in ahead of the notes. ----
// When a channel gets a preset (the audio thread only stores a number: nothing here can block it), this thread reads that preset's samples
// from the file (madvise + touching one byte per page), so the first note finds them in memory and the audio thread never waits for the disk.
// The registry lock is also what keeps a mapping alive while this thread reads it: sf_close unmaps under it.
static std::mutex g_warm_mx;
static std::vector<SfInst*> g_warm_insts;
static std::atomic<bool> g_warm_stop{false};
static std::thread g_warm_thread;
static bool g_warm_started = false;

static bool warm_live(SfInst* f) { return std::find(g_warm_insts.begin(), g_warm_insts.end(), f) != g_warm_insts.end(); }

static void warm_preset(SfInst* f, int preset) {
    std::vector<std::pair<size_t, size_t>> ranges;                         // byte ranges relative to the mapping
    {
        std::lock_guard<std::mutex> lk(g_warm_mx);
        if (!warm_live(f) || !f->t->mapBase || preset < 0 || preset >= f->t->presetNum) return;
        const tsf* t = f->t;
        const size_t base = (size_t)((const char*)t->fontSamples - (const char*)t->mapBase), lim = (size_t)t->mapLen;
        const tsf_preset& p = t->presets[preset];
        for (int i = 0; i < p.regionNum; ++i) {
            const size_t a = base + 2 * (size_t)p.regions[i].offset, b = std::min(lim, base + 2 * ((size_t)p.regions[i].end + 16));
            if (a < b) ranges.push_back({ a, b });
        }
    }
    std::sort(ranges.begin(), ranges.end());
    std::vector<std::pair<size_t, size_t>> merged;
    for (auto& r : ranges) { if (!merged.empty() && r.first <= merged.back().second) merged.back().second = std::max(merged.back().second, r.second); else merged.push_back(r); }
    const size_t STEP = 1u << 20;
    for (auto& r : merged) {
        for (size_t a = r.first; a < r.second && !g_warm_stop.load(); a += STEP) {
            const size_t b = std::min(r.second, a + STEP);
            std::lock_guard<std::mutex> lk(g_warm_mx);                     // one megabyte at a time, so sf_close never waits long
            if (!warm_live(f) || !f->t->mapBase) return;
            const char* m = (const char*)f->t->mapBase;
            const size_t pa = a & ~(size_t)4095;
            madvise((void*)(m + pa), b - pa, MADV_WILLNEED);
            volatile unsigned char sink = 0;
            for (size_t o = pa; o < b; o += 4096) sink = (unsigned char)(sink + m[o]);
            (void)sink;
        }
    }
}

static void warm_loop() {
    while (!g_warm_stop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        std::vector<std::pair<SfInst*, int>> todo;
        {
            std::lock_guard<std::mutex> lk(g_warm_mx);
            for (SfInst* f : g_warm_insts)
                for (int c = 0; c < 16; ++c) { const int r = f->warm[c].exchange(0); if (r > 0) todo.push_back({ f, r - 1 }); }
        }
        for (size_t i = 0; i < todo.size(); ++i) {                       // the same preset on several instances (they share the mapping): once
            bool dup = false;
            for (size_t j = 0; j < i && !dup; ++j) dup = todo[j].second == todo[i].second && todo[j].first->t->mapBase == todo[i].first->t->mapBase;
            if (!dup) warm_preset(todo[i].first, todo[i].second);
        }
    }
}
namespace { struct WarmJoin { ~WarmJoin() { g_warm_stop = true; if (g_warm_thread.joinable()) g_warm_thread.join(); } } g_warm_join; }

static SfInst* make_inst(tsf* t) {
    if (!t) return nullptr;
    SfInst* f = new SfInst;
    f->t = t;
    for (auto& w : f->warm) w.store(0);
    f->own = new waste::Player(t);
    f->samp = new smp::Keys;
    if (t->mapBase) {
        std::lock_guard<std::mutex> lk(g_warm_mx);
        g_warm_insts.push_back(f);
        if (!g_warm_started) { g_warm_started = true; g_warm_thread = std::thread(warm_loop); }
    }
    return f;
}
SfInst* sf_load(const char* path) { return make_inst(g_sf_lowmem.load() ? tsf_load_filename_mmap(path) : tsf_load_filename(path)); }
void sf_set_offline(SfInst* f, bool on) { f->samp->set_offline(on); }
SfInst* sf_copy(SfInst* f) {
    if (!f || !f->t) return nullptr;
    SfInst* c = make_inst(tsf_copy(f->t));
    if (c && f->samp && f->samp->patch()) c->samp->set_patch(f->samp->patch());
    return c;
}
void sf_set_sample(SfInst* f, std::shared_ptr<const smp::Patch> p) { if (f && f->samp) f->samp->set_patch(std::move(p)); }
bool sf_has_sample(const SfInst* f) { return f && f->samp && f->samp->active(); }
void sf_close(SfInst* f) {
    if (!f) return;
    delete f->own;
    delete f->samp;
    {
        std::lock_guard<std::mutex> lk(g_warm_mx);                       // the warm-up thread is not inside this mapping while we hold it
        g_warm_insts.erase(std::remove(g_warm_insts.begin(), g_warm_insts.end(), f), g_warm_insts.end());
        tsf_close(f->t);
    }
    delete f;
}
bool sf_is_mapped(const SfInst* f) { return f && f->t && f->t->mapBase; }
void sf_set_output(SfInst* f, int rate) { tsf_set_output(f->t, TSF_STEREO_INTERLEAVED, rate, 0.0f);  f->samp->set_rate(rate); }
bool sf_set_max_voices(SfInst* f, int n) {
    tsf* t = f->t;
    if (t->voiceNum > n) {                                  // lower limit: tsf's table only grows, so cut it down by hand
        for (int i = n; i < t->voiceNum; ++i) t->voices[i].playingPreset = -1;
        t->voiceNum = t->maxVoiceNum = n;
    } else if (!tsf_set_max_voices(t, n)) return false;
    f->own->set_max(n);
    return true;
}

int         sf_get_presetcount(const SfInst* f)                 { return tsf_get_presetcount(f->t); }
int         sf_get_presetindex(const SfInst* f, int b, int p)   { return tsf_get_presetindex(f->t, b, p); }
const char* sf_get_presetname(const SfInst* f, int p)           { return tsf_get_presetname(f->t, p); }

void  sf_channel_set_presetindex(SfInst* f, int c, int p) {
    tsf_channel_set_presetindex(f->t, c, p);  f->own->set_preset(c, p);
    if (f->t->mapBase && c >= 0 && c < 16 && p >= 0) f->warm[c].store(p + 1, std::memory_order_relaxed);   // low memory mode: bring that preset's samples in
}
void  sf_channel_set_tuning(SfInst* f, int c, float s)    { tsf_channel_set_tuning(f->t, c, s);      f->own->set_tuning(c, s);  f->samp->set_tuning(s); }
void  sf_channel_set_pitchrange(SfInst* f, int c, float r){ tsf_channel_set_pitchrange(f->t, c, r);  f->own->set_range(c, r);  f->samp->set_bend((float)(f->samp_wheel - 8192) / 8192.0f * std::max(1.0f, r)); }
float sf_channel_get_pitchrange(SfInst* f, int c)         { return f->own->get_range(c); }
void  sf_channel_set_pitchwheel(SfInst* f, int c, int w)  { tsf_channel_set_pitchwheel(f->t, c, w);  f->own->set_wheel(c, w);  f->samp_wheel = w;  f->samp->set_bend((float)(w - 8192) / 8192.0f * std::max(1.0f, f->own->get_range(c))); }
void  sf_channel_set_volume(SfInst* f, int c, float v)    { tsf_channel_set_volume(f->t, c, v);      f->own->set_volume(c, v);  f->samp->set_volume(v); }
void  sf_channel_set_pan(SfInst* f, int c, float p)       { tsf_channel_set_pan(f->t, c, p);         f->own->set_pan(c, p);  f->samp->set_pan(p); }
void  sf_channel_set_ctl(SfInst* f, int c, int k, float v) { f->own->set_ctl(c, k, v); }
void  sf_channel_set_porta(SfInst* f, int c, float seconds) { f->own->set_porta(c, seconds);  f->samp->set_porta(seconds); }
void  sf_channel_set_porta_from(SfInst* f, int c, int key, float seconds) { f->own->set_next_from(c, key, seconds);  f->samp->set_next_from(key, seconds); }
void  sf_channel_set_oneshot(SfInst* f, int c, bool on) { f->own->set_oneshot(c, on);  f->samp->set_oneshot(on); }
void  sf_channel_set_porta_legato(SfInst* f, int c, bool on) { f->own->set_porta_legato(c, on);  f->samp->set_porta_legato(on); }
void  sf_channel_set_sustain(SfInst* f, int c, int on)    { tsf_channel_set_sustain(f->t, c, on);    f->own->set_sustain(c, on != 0);  f->samp->set_sustain(on != 0); }

std::atomic<uint16_t> g_sounding[128];
static void sounding_clear(int c) { if (c < 0 || c > 15) return;  for (auto& m : g_sounding) m.fetch_and((uint16_t)~(1u << c), std::memory_order_relaxed); }
void sf_channel_note_on(SfInst* f, int c, int key, int velocity) {
    if (key >= 0 && key < 128 && c >= 0 && c < 16) g_sounding[key].fetch_or((uint16_t)(1u << c), std::memory_order_relaxed);
    struct Clear { SfInst* f; int c; ~Clear() { f->own->set_next_from(c, -1, 0.0f);  f->samp->set_next_from(-1, 0.0f); } } clear_from{ f, c };    // CC 84 is for one note: whichever engine played it, it is used up
    if (f->samp->active()) { f->samp->note_on(key, velocity);  return; }
    // TinySoundFont is handed the loudness the "Velocity response" setting makes of the velocity; WASTE takes the MIDI velocity itself
    if (engine(f) == SF_ENGINE_OWN) { f->own->note_on(c, key, velocity);  return; }
    double cents = 0.0, secs = 0.0;  int from = -1;                                 // TinySoundFont: portamento is done here (the glide is a pitch offset of the voice that tsf.h slides to zero)
    f->own->tsf_porta_on(c, key, cents, secs, from);
    if (from >= 0 && tsf_channel_glide_move(f->t, c, from, key, secs) > 0) return;   // legato: the note that sounds slides to this key, no new attack
    if (cents != 0.0 && secs > 0.0) tsf_set_next_glide(f->t, cents, std::fabs(cents) / (secs * (double)f->t->outSampleRate));
    tsf_channel_note_on(f->t, c, key, vel_to_gain(velocity));
    tsf_set_next_glide(f->t, 0.0, 0.0);
}
void sf_channel_note_off(SfInst* f, int c, int key) {
    if (key >= 0 && key < 128 && c >= 0 && c < 16) g_sounding[key].fetch_and((uint16_t)~(1u << c), std::memory_order_relaxed);
    f->samp->note_off(key);                                   // (a note that started before the sample instrument was chosen still ends)
    if (engine(f) == SF_ENGINE_OWN) { f->own->note_off(c, key);  return; }
    if (f->own->oneshot(c)) { int a1, a2, a3;  double a4;  f->own->tsf_porta_off(c, key, a1, a2, a4, a3);  tsf_channel_note_off_loops(f->t, c, key);  return; }      // (the held keys are kept up to date)
    int from = -1, to = -1, endKey = -1;  double secs = 0.0;
    switch (f->own->tsf_porta_off(c, key, from, to, secs, endKey)) {
        case 1:  if (tsf_channel_glide_move(f->t, c, from, to, secs) == 0) tsf_channel_note_off(f->t, c, key);  break;     // (nothing slid: end the key as usual)
        case 2:  tsf_channel_note_off(f->t, c, endKey);  if (endKey != key) tsf_channel_note_off(f->t, c, key);  break;  // the last key is up: whatever sounds on the key the note slid to ends
        case 3:  tsf_channel_note_off(f->t, c, key);  break;
        default: tsf_channel_note_off(f->t, c, key);  break;
    }
}
void sf_channel_note_off_all(SfInst* f, int c) {
    sounding_clear(c);
    f->samp->all_off();
    if (engine(f) == SF_ENGINE_OWN) f->own->off_all(c); else { f->own->clear_held(c);  tsf_channel_note_off_all(f->t, c); }
}
void sf_channel_sounds_off_all(SfInst* f, int c) {
    sounding_clear(c);
    f->samp->sounds_off();
    if (engine(f) == SF_ENGINE_OWN) f->own->sounds_off(c); else { f->own->clear_held(c);  tsf_channel_sounds_off_all(f->t, c); }
}
void sf_note_off_all(SfInst* f) {
    for (int c = 0; c < 16; ++c) sounding_clear(c);
    f->samp->all_off();
    if (engine(f) == SF_ENGINE_OWN) f->own->off_all(); else { f->own->clear_held_all();  tsf_note_off_all(f->t); }
}
int sf_active_voice_count(SfInst* f) {
    return f->samp->voices() + (engine(f) == SF_ENGINE_OWN ? f->own->active() : tsf_active_voice_count(f->t));
}
void sf_render_float(SfInst* f, float* out, int frames, int mixing) {
    if (f->samp->active() || f->samp->voices()) {
        if (!mixing) std::fill(out, out + 2 * (size_t)frames, 0.0f);
        f->samp->render(out, frames);
        if (f->samp->active()) return;
    }
    if (engine(f) == SF_ENGINE_OWN) f->own->render(out, frames, mixing != 0); else tsf_render_float(f->t, out, frames, mixing);
}
bool sf_render_sends(SfInst* f, float* out, int frames, float* rev, float* cho) {
    if (f->samp->active() || f->samp->voices()) {
        std::fill(out, out + 2 * (size_t)frames, 0.0f);
        f->samp->render(out, frames);
        if (f->samp->active()) return false;                 // (a sample instrument has no reverb / chorus sends of its own)
    }
    if (engine(f) == SF_ENGINE_OWN) return f->own->render(out, frames, false, rev, cho);
    tsf_render_float(f->t, out, frames, 0);
    return false;
}

int sf_preset_regions(const SfInst* f, int preset, SfRegionInfo* out, int max) {
    const tsf* t = f->t;
    if (preset < 0 || preset >= t->presetNum) return 0;
    const tsf_preset& p = t->presets[preset];
    for (int i = 0; i < p.regionNum && i < max; ++i) out[i] = { p.regions[i].lokey, p.regions[i].hikey, p.regions[i].offset };
    return std::min(p.regionNum, max);
}
