// Audio side: the shared TinySoundFont instance and the miniaudio output device.
// Only waste.cpp includes tsf.h, only audio.cpp miniaudio.h, so the other files compile faster.
#pragma once

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <cstdint>
#include <functional>
#include <vector>
#include <cmath>

#include "fx.h"
#include "fx_more.h"
#include "sampler.h"
#include "sampinst.h"
#include "timesig.h"

#include "waste.h"

// The playback engine's sample rate: 44100 or 48000, set once at start from the settings (before the audio opens) and never changed while the
// program runs. Files are always rendered at EXPORT_ENGINE_RATE (and converted when the file asks for another rate), so they do not depend on it.
constexpr int EXPORT_ENGINE_RATE = 44100;
extern int g_sample_rate;
void audio_set_sample_rate(int rate);          // 44100 or 48000; call before the audio opens (rebuilds the tempo map's frame positions)
constexpr int PPQ = 960;                       // ticks per quarter note: notes are stored in ticks
static_assert(PPQ == tsig::PPQ_T, "timesig.h counts the same ticks");

// ---- time signature ----
// g_tsmap holds the signatures of the song (timesig.h): beats per bar (1..32) of g_tsmap's denominators (1, 2, 4, 8, 16, 32): 4/4, 3/4, 6/8, ...
// It decides where the metronome accents, where bar lines and bar numbers fall and how the MIDI file is labelled. The tempo (BPM)
// always counts quarter notes. Edit it only while the transport is stopped (like the tempo map); the audio thread reads it under g_mutex.
// g_ts_num / g_ts_den are the signature at the start of the song (the first point of the map), kept for code that only needs that one.
extern tsig::Map g_tsmap;
extern std::atomic<int> g_ts_num;
extern std::atomic<int> g_ts_den;
// Positions for display: bar and beat counted from 1 ("5.3"), from the map
inline std::string ts_pos_name(int64_t tick) { const tsig::Pos p = g_tsmap.pos(tick);  return std::to_string(p.bar + 1) + "." + std::to_string(p.beat + 1); }
// ---- export delays (seconds, saved in the project) ----
// The .wav export starts with g_export_delay_start seconds of silence and ends with g_export_delay_end seconds of silence
// (after the last note and its reverb tail). Playing is not affected.
constexpr float EXPORT_DELAY_MAX = 30.0f;
extern std::atomic<float> g_export_delay_start;
extern std::atomic<float> g_export_delay_end;

void audio_set_time_sig(int num, int den);               // the signature at the start of the song; clamps (den is rounded to 1, 2, 4, 8, 16 or 32); later changes stay
void audio_set_time_sig_at_bar(int64_t bar, int num, int den);   // from this bar (counted from 0) on, until the next change
void audio_remove_time_sig(int64_t tick);                // takes away the change that starts at this tick (not the first)
void audio_set_time_sig_map(const tsig::Map& m);          // replaces the whole map (Open, Import)
void audio_reset_time_sig(int num, int den);             // the map is just this one signature (New, Open, Import)
inline int ts_beat_ticks()     { return PPQ * 4 / g_ts_den.load(); }          // ticks in one beat of the signature
inline int ts_beats_per_bar()  { return g_ts_num.load(); }
inline int ts_bar_ticks()      { return ts_beat_ticks() * g_ts_num.load(); }

// The same questions at a position in the song (the map decides; the three above only know the signature at the start).
inline int     ts_beat_ticks_at(int64_t tick)    { return g_tsmap.beat_ticks_at(tick); }
inline int     ts_bar_ticks_at(int64_t tick)     { return g_tsmap.bar_ticks_at(tick); }
inline int     ts_beats_per_bar_at(int64_t tick) { return g_tsmap.beats_per_bar_at(tick); }
inline int64_t ts_floor_bar(int64_t tick)        { return g_tsmap.bar_start(tick); }
inline int64_t ts_floor_beat(int64_t tick)       { return g_tsmap.beat_start(tick); }
inline int64_t ts_ceil_bar(int64_t tick)         { const tsig::Pos p = g_tsmap.pos(tick);  return p.bar_start == tick ? tick : p.bar_start + p.bar_len; }
inline int64_t ts_ceil_beat(int64_t tick) {
    const tsig::Pos p = g_tsmap.pos(tick);
    const int64_t b = p.bar_start + (int64_t)p.beat * tsig::beat_ticks(p.den);
    return b == tick ? tick : std::min<int64_t>(b + tsig::beat_ticks(p.den), p.bar_start + p.bar_len);
}
inline int64_t ts_round_beat(int64_t tick) { const int64_t a = ts_floor_beat(tick), b = ts_ceil_beat(tick);  return tick - a <= b - tick ? a : b; }
inline int64_t ts_round_bar(int64_t tick)  { const int64_t a = ts_floor_bar(tick),  b = ts_ceil_bar(tick);   return tick - a <= b - tick ? a : b; }
inline std::string ts_label(int64_t tick) {      // "bar.beat" (counted from 1), as the status line and the loop button write positions
    const tsig::Pos p = g_tsmap.pos(tick);
    return std::to_string(p.bar + 1) + "." + std::to_string(p.beat + 1);
}

// ---- tempo map ----
// Notes are stored in ticks; the tempo map turns ticks into audio frames and back. It is piecewise constant:
// g_tempo[i] is in force from its tick until the next point. g_tempo[0].tick is always 0 (the starting tempo).
// Edit it only while the transport is stopped and with g_mutex held (Synth::set_tempo_at does that). The GUI thread
// reads it freely (it is also the only editor); the audio thread reads it under g_mutex, and only while running.
constexpr double BPM_MIN = 10.0, BPM_MAX = 400.0;   // the tempo range of the whole program (the Tempo lane scale follows it)
struct TempoPoint { int64_t tick; double bpm; };
extern std::vector<TempoPoint> g_tempo;
void    tempo_reset(double bpm);                  // a single point at tick 0
void    tempo_set(int64_t tick, double bpm);      // add a change, or replace the one at that tick (tick 0 = start tempo)
void    tempo_assign(const std::vector<TempoPoint>& pts);   // replace the whole map (sorted, a point at tick 0 is guaranteed, bpm BPM_MIN..BPM_MAX)
bool    tempo_remove(int64_t tick);               // false for tick 0 or when there is no change there
double  tempo_at(int64_t tick);                   // bpm in force at this tick
double  tempo_frames_d(double ticks);             // ticks -> frames, fractional
double  tempo_ticks_d(double frames);             // frames -> ticks, fractional
// Playback speed (practising): 0.25..2.0, 1.0 = as written. It scales only the tick <-> frame mapping, so the song, the tempo map and the
// files stay as they are. Export code puts a SpeedScope(1.0) on its thread so files never depend on it. The speed is changed only
// through Synth::set_play_speed (it moves the playing position along); audio_play_speed() is for reading.
constexpr double PLAY_SPEED_MIN = 0.25, PLAY_SPEED_MAX = 2.0;
double  audio_play_speed();
void    audio_set_play_speed(double s);           // clamps; the caller holds g_mutex while the transport runs
// The export puts a RateScope(EXPORT_ENGINE_RATE) on its thread: tick <-> frame conversions there count frames of that rate.
struct RateScope {
    explicit RateScope(int rate);
    ~RateScope();
    RateScope(const RateScope&) = delete;
    RateScope& operator=(const RateScope&) = delete;
private:
    int prev_;
};
struct SpeedScope {                               // this thread sees the speed given (default 1.0) until the scope ends
    explicit SpeedScope(double s = 1.0);
    ~SpeedScope();
    SpeedScope(const SpeedScope&) = delete;
    SpeedScope& operator=(const SpeedScope&) = delete;
private:
    double prev_;
};
inline int64_t ticks_to_frames(int64_t ticks) { return (int64_t)std::llround(tempo_frames_d((double)ticks)); }
inline int64_t frames_to_ticks(int64_t frames) { return (int64_t)std::llround(tempo_ticks_d((double)frames)); }

// Shared with the audio thread: g_sf must only be touched while holding g_mutex
constexpr int AUDIO_CHANNELS = 16;
constexpr int TAKE_SRC0 = AUDIO_CHANNELS + 2;      // Visual sources 18 / 19: what Rec 1 / Rec 2 sound like: their takes while they play and the monitored input (Mon), after level, balance, mute, solo and the channel's equalizer
extern SfInst* g_sf[AUDIO_CHANNELS];
extern std::atomic<float> g_level[AUDIO_CHANNELS][2];
extern std::atomic<float> g_master_level[2];       // left / right peak of the final output (after master volume, limiter and metronome)
extern std::atomic<float> g_limiter_gr;            // how far the safety limiter is pulling the level down right now, in dB (0 = idle)
extern std::atomic<bool>  g_limiter_on;            // safety limiter on the master output (see limiter.h)
// ---- sound effects (see fx.h) ----
// Effects are aux buses: NUM_AUX of them, each running one effect (reverb, chorus, delay) chosen by its type. Every channel has a send amount
// for each aux (g_ch_send[c][aux], 0..1, default 0) and a pre / post switch for each send (g_ch_send_pre: tapped before the channel's fader, so it
// keeps going when the fader is down, or after it). An aux's return (its effect's sound) is added to the mix before the master volume, through its
// own mute and balance. The master equalizer works on the whole mix, also before the master volume;
// every channel can also have its own equalizer (FxSettings::ch_eq), applied to that channel before its sends.
// The settings are copied to the audio thread without ever making it wait. Change them with fx_set(); read them with fx_get().
constexpr int NUM_AUX = 4;
constexpr int FX_REVERB = 0, FX_CHORUS = 1;                  // the first two aux (they start as a reverb and a chorus; the sampler's pads send to them)
enum AuxType { AUXT_OFF = 0, AUXT_REVERB, AUXT_CHORUS, AUXT_DELAY,
               AUXT_GEN0,                                    // from here: the effects of fx_more.h, in the order of fx::GenFxId (AUXT_GEN0 + id)
               AUXT_COUNT = AUXT_GEN0 + fx::GEN_COUNT };       // new types only go at the end
constexpr int AUXT_PLUGIN = 100;                             // a CLAP plugin (clap_host.h); a fixed number, so it does not move when effects are added above
inline int aux_gen(int t) { return t >= AUXT_GEN0 && t < AUXT_COUNT ? t - AUXT_GEN0 : -1; }     // the fx::GenFxId of a type, or -1
inline const char* aux_type_name(int t) {
    if (t == AUXT_PLUGIN) return "Plugin";
    static const char* n[4] = { "Off", "Reverb", "Chorus", "Delay" };
    if (aux_gen(t) >= 0) return fx::gen_desc(aux_gen(t)).name;
    return n[t < 0 || t >= 4 ? 0 : t];
}
inline const char* aux_type_short(int t) {                  // for the narrow mixer strips
    if (t == AUXT_PLUGIN) return "Plg";
    static const char* n[4] = { "---", "Rev", "Cho", "Dly" };
    if (aux_gen(t) >= 0) return fx::gen_desc(aux_gen(t)).shortn;
    return n[t < 0 || t >= 4 ? 0 : t];
}
struct AuxCfg {
    int  type = AUXT_OFF;
    bool on = true;                                          // a quick bypass: off = nothing is sent, nothing is returned
    fx::ReverbParams rev;                                    // the settings of every type are kept, so switching the type back does not lose them
    fx::ChorusParams cho;
    fx::DelayParams  dly;
    fx::GenParams    gen;                                    // the numbers of the effects of fx_more.h (one set per effect)
    bool  mute = false;                                      // the return is not heard (the effect keeps running)
    float bal = 0.0f;                                        // the return's balance: -1 = left only, 0 = centre, +1 = right only
    int  sidechain = 0;                                      // a plugin's side-chain input: what feeds it (sidechain.h: 0 = nothing)
    bool active() const { return on && type != AUXT_OFF; }
    float level() const { return type == AUXT_PLUGIN ? 1.0f : type == AUXT_REVERB ? rev.mix : type == AUXT_CHORUS ? cho.mix : type == AUXT_DELAY ? dly.mix : aux_gen(type) >= 0 ? gen.mix(aux_gen(type)) : 0.0f; }   // the return level: each effect's own MIX
    bool operator==(const AuxCfg& o) const { return type == o.type && on == o.on && rev == o.rev && cho == o.cho && dly == o.dly && gen == o.gen && mute == o.mute && bal == o.bal && sidechain == o.sidechain; }
};
extern std::atomic<float> g_ch_send[AUDIO_CHANNELS][NUM_AUX];
extern std::atomic<bool>  g_ch_send_pre[AUDIO_CHANNELS][NUM_AUX];
extern std::atomic<bool>  g_rec_mon[2];              // Rec 1 / Rec 2: play the live input (through its gain, equalizer and sends) while the channel is armed; saved in the project
extern std::atomic<float> g_rec_send[2][NUM_AUX];       // the same for the audio channels Rec 1 / Rec 2 (their takes): [rec][aux]
extern std::atomic<bool>  g_rec_send_pre[2][NUM_AUX];
constexpr int EQ_SLOTS = AUDIO_CHANNELS + 2 + NUM_AUX;   // equalizer slots: 0..15 the channels, 16 / 17 = Rec 1 / Rec 2, 18..21 = the returns of Aux 1..4
struct FxSettings {
    AuxCfg aux[NUM_AUX];                             // the aux buses: they start as Reverb, Chorus, Delay and an empty one
    AuxCfg voc;                                      // the vocoder: its own unit next to the aux buses (type is always the vocoder; on = off by default). It takes the voice from Rec 1 / 2 and its carrier from the channels, so it needs no send.
    FxSettings() { aux[0].type = AUXT_REVERB;  aux[1].type = AUXT_CHORUS;  aux[2].type = AUXT_DELAY;  voc.type = AUXT_GEN0 + fx::GEN_VOCODER;  voc.on = false; }
    fx::EqParams eq;                                 // the master equalizer
    fx::EqParams ch_eq[EQ_SLOTS];                    // each channel's own equalizer (slots 16 and 17: Rec 1 and Rec 2, 18 to 21: the returns of Aux 1 to 4) (off by default): before the channel's sends, mute fade and meter
    bool operator==(const FxSettings& o) const {
        if (!(eq == o.eq)) return false;
        for (int k = 0; k < NUM_AUX; ++k) if (!(aux[k] == o.aux[k])) return false;
        if (!(voc == o.voc)) return false;
        for (int c = 0; c < EQ_SLOTS; ++c) if (!(ch_eq[c] == o.ch_eq[c])) return false;
        return true;
    }
};
// An older file kept the vocoder in one of the aux buses: the first one becomes the vocoder unit (its numbers, on, mute, balance), the aux is emptied.
inline void fx_move_vocoder(FxSettings& f) {
    bool moved = false;
    for (int k = 0; k < NUM_AUX; ++k) {
        AuxCfg& a = f.aux[k];
        if (aux_gen(a.type) != fx::GEN_VOCODER) continue;
        if (!moved) { for (int i = 0; i < fx::GEN_MAX; ++i) f.voc.gen.v[fx::GEN_VOCODER][i] = a.gen.v[fx::GEN_VOCODER][i];  f.voc.on = a.on;  f.voc.mute = a.mute;  f.voc.bal = a.bal;  moved = true; }
        a.type = AUXT_OFF;
    }
}
void fx_get(FxSettings& out);
void fx_set(const FxSettings& in);                   // clamps nothing: the caller keeps values in range (fx::EqParams::clamp)
void fx_reset();                                     // defaults, and every channel's sends back to 0
// The spectrum of the final output: the GUI calls this every frame it shows the spectrum; the audio thread records only then.
void spectrum_get(float* out_samples, int source = -1);   // the last fx::SPECTRUM_N mono samples, oldest first. source -1 = the final output,
                                                     // 0..15 = that channel after its own equalizer (the audio thread records only the one asked for)
// ---- loudness (ITU-R BS.1770 / EBU R128) ----
// While the GUI polls, the audio thread measures the final output (after the limiter, without the metronome) in 100 ms blocks: the mean square of the
// K-weighted left and right channel, and the largest sample. The GUI turns them into momentary / short-term / integrated loudness.
struct LoudBlock { float ms_l, ms_r, peak, tpeak; };      // mean squares after K-weighting, the sample peak and the true peak (4x oversampled)
// Appends the blocks measured since `cursor` to `out` and moves the cursor on. A cursor of 0xFFFFFFFF starts at the present; one that fell too far behind skips ahead.
// source -1 = the final output, TAKE_SRC0 + n = the takes of Rec n + 1, 0..15 = that channel after its own equalizer (before mute, pan, sends and the master), as for the spectrum.
void loudness_poll(uint32_t& cursor, std::vector<LoudBlock>& out, int source = -1);
// ---- stereo scope (the Visual tab's phase view) ----
// The last n samples of the final output, left and right apart, oldest first (n <= 8192). Like the spectrum, the audio thread records only while the GUI asks.
// source as for spectrum_get: -1 = the final output, 0..15 = one channel (after its equalizer), TAKE_SRC0 + n = the takes of Rec n + 1.
void stereo_get(float* left, float* right, int n, int source = -1);
// ---- sample instruments (see sampinst.h): a channel plays one sound on its keys instead of a soundfont instrument ----
// audio_set_channel_sample gives the channel a patch (nullptr = the soundfont plays again). The patch is kept across soundfont switches.
void audio_set_channel_sample(int ch, std::shared_ptr<const smp::Patch> p);
extern std::atomic<bool> g_compact_samples;      // Sampler sounds are kept 16 bit, and as one side when both are equal (Settings); takes effect for sounds loaded after it is changed
std::shared_ptr<const smp::Data> audio_sample_decode_file(const std::string& path, int rate, std::string* err = nullptr, double* seconds = nullptr);   // any WAV / FLAC / MP3 / OGG at the rate (up to 120 s); null (with err) when it cannot be read
// ---- sample pads (see sampler.h) ----
// A slot is bank * 9 + pad. All of these are called from the GUI thread.
// audio_sample_ensure makes the slot hold the file `path` (decoding it, 120 s at most, when it is not loaded already; "" clears the slot).
// It returns 0 = empty, 1 = loaded, 2 = failed (the reason is in *msg); a failed file is not tried again until the path changes.
std::shared_ptr<const smp::Data> audio_sample_decode(const std::string& path, int rate);   // decodes a sample file at another rate (the export); null when it cannot be read
int  audio_sample_ensure(int slot, const std::string& path, std::string* msg = nullptr, double* seconds = nullptr);
int  audio_sample_info(int slot, std::string* msg = nullptr, double* seconds = nullptr);   // the same answer without loading anything
const std::vector<float>& audio_sample_peaks(int slot);              // a waveform overview (loudness 0..1 per slice, oldest first); empty when nothing is loaded
void audio_sample_reload(int slot);                                  // the next ensure reads the file again (after a failure, once the file is back)
int64_t audio_sample_press(int slot, int mode, int sync, float gain, bool* started = nullptr);   // returns the song-clock frame it starts at (now, or the beat / bar it waits for; -1 when there is no sample); started: false when a Loop press stopped it   // sync: 0 at once, 1 next beat, 2 next bar (only while the song plays)
void audio_sample_set_sends(int slot, float a1, float a2, float a3 = 0.0f, float a4 = 0.0f);   // how much of the slot goes to aux 1..4 (0..1)
static_assert(smp::Sampler::AUX_N == NUM_AUX, "the sampler and the mixer need the same number of aux buses");
void audio_sample_release(int slot);                                 // key up (stops a Hold sample)
void audio_sample_stop_all();
void audio_sample_stop_all_locked();                                 // the same, for a caller that holds g_mutex
bool  audio_sample_any_active();                                     // a sample is playing or waiting for its beat: keep drawing frames
int   audio_sample_state(int slot);                                  // smp::IDLE / ARMED / PLAYING
float audio_sample_progress(int slot);                               // 0..1 while it plays
extern std::atomic<int>   g_vel_curve;             // how a note's velocity sets its loudness: 0 = linear, 1 = GM (concave: amplitude follows velocity squared, like fluidsynth)
inline float vel_to_gain(int velocity) {           // the value handed to tsf as the note's velocity (0..1)
    const float x = (float)std::clamp(velocity, 1, 127) / 127.0f;
    return g_vel_curve.load(std::memory_order_relaxed) == 1 ? x * x : x;
}
extern std::atomic<int>   g_voices;                // voices sounding right now, all channels together (for the Settings tab)
constexpr int MAX_VOICES_MIN = 32, MAX_VOICES_MAX = 1024, MAX_VOICES_DEFAULT = 256;
extern std::atomic<int>   g_max_voices;            // voice limit of each channel (see audio_set_max_voices)
void audio_set_max_voices(int n);                  // takes g_mutex itself; soundfonts loaded later follow g_max_voices
bool meters_active();
extern std::mutex g_mutex;
extern std::atomic<int64_t> g_song_pos;         // transport clock: frames since the transport started
extern std::atomic<bool>    g_transport_running;
extern std::atomic<bool>    g_metronome;

// Controllers (bend, modulation, sustain): per channel, a list of (tick, value) pairs in MIDI units.
enum CtlType { CTL_BEND, CTL_MOD, CTL_SUSTAIN, CTL_VOLUME, CTL_PAN,
               CTL_BRIGHT, CTL_RESONANCE, CTL_RELEASE, CTL_ATTACK, CTL_PRESSURE,      // the sound controllers of WASTE: CC 74, 71, 72, 73 and channel pressure
               CTL_EXPRESSION,                                                       // CC 11: the second volume, 0..127 (the Expression knob is what it holds before its first event)
               CTL_BREATH,                                                           // CC 2: breath controller, 0..127: multiplies the volume (127 = open, the default)
               CTL_PORTA,                                                            // CC 65: portamento (glide) on / off: 0..63 off, 64..127 on
               CTL_PORTATIME,                                                        // CC 5: the glide time, 0..127 (see porta_seconds)
               CTL_LEGATO,                                                           // CC 68: legato portamento (the glide only between overlapping keys) on / off: 0..63 off, 64..127 on
               CTL_CUSTOM0, CTL_CUSTOM1, CTL_CUSTOM2, CTL_CUSTOM3, CTL_CUSTOM4, CTL_CUSTOM5, CTL_CUSTOM6, CTL_CUSTOM7,                   // the custom lanes: each channel gives each one a CC number and a target (see CustomTarget)
               CTL_COUNT };
constexpr int NUM_CUSTOM = 8;                    // custom lanes per channel (CTL_CUSTOM0 + i)
// What a custom lane moves. Its CC number (0..127, or -1 = not used) is a setting of the channel; the number is what the lane is called in a MIDI file.
enum CustomTarget { CT_NONE = 0,                 // nothing: the lane only keeps the data (imported / exported as its CC)
                    CT_SEND1,                    // CT_SEND1 + k: how much of the channel's send to aux k+1 goes through: 127 = the send knob as it is, 0 = nothing (it can only turn a send down)
                    CT_SND0 = CT_SEND1 + 4,      // CT_SND0 + k (k = SND_BRIGHT .. SND_ATTACK): the sound controller k of the channel, as its slider in the Mixer: 64 = the middle (filter, resonance, release, attack)
                    CT_SFSEND = CT_SND0 + 4,     // the soundfont's own reverb / chorus send trim (the SF SEND knob): 0 .. 127 = -100% .. +100%
                    CT_GAIN,                     // the channel's gain (the GAIN knob): 0 .. 127 = -12 .. +24 dB
                    CT_TUNE,                     // the channel's fine tune (the TUNE knob): 0 .. 127 = -100 .. +100 cents, 64 = in tune
                    CT_LVL1,                     // CT_LVL1 + k: the channel's send to aux k+1 as a level, 0 .. 127 = 0 .. 100%, whatever the send knob says (the other way to move a send: it can also turn it up)
                    CT_RET1 = CT_LVL1 + 4,       // CT_RET1 + k: the return of aux bus k+1, 0 .. 127 = 0 .. 100% of what its MIX knob says (a fade out of an effect's sound, whatever the channels send)
                    CT_PADS = CT_RET1 + 4,       // the Pads strip's level, 0 .. 100% of the strip's level knob (all sample pads)
                    CT_MASTER,                   // the master volume, 0 .. 100% of the master volume knob (the whole output)
                    CT_COUNT };
constexpr int CUSTOM_WIDE_MAX = 16383;
inline int   custom_vmax(bool wide)   { return wide ? CUSTOM_WIDE_MAX : 127; }                                  // the top value of a custom lane
inline float custom_norm(int value, bool wide) { return wide ? (float)std::clamp(value, 0, CUSTOM_WIDE_MAX) * 127.0f / (float)CUSTOM_WIDE_MAX : (float)std::clamp(value, 0, 127); }   // a lane value on the 0..127 scale the targets use
inline int   custom_to_wide(int v7)   { return (int)std::lround(std::clamp(v7, 0, 127) * (double)CUSTOM_WIDE_MAX / 127.0); }
inline int   custom_to_narrow(int v14) { return (int)std::lround(std::clamp(v14, 0, CUSTOM_WIDE_MAX) * 127.0 / (double)CUSTOM_WIDE_MAX); }
inline bool custom_is_send(int t) { return t >= CT_SEND1 && t < CT_SND0; }
inline bool custom_is_lvl(int t)  { return t >= CT_LVL1 && t < CT_LVL1 + 4; }
inline bool custom_is_ret(int t)  { return t >= CT_RET1 && t < CT_RET1 + 4; }
inline bool custom_is_glob(int t) { return t >= CT_RET1 && t < CT_COUNT; }          // a lane that moves something of the whole mix, not of its channel (several lanes on one target: the last one to move wins)
inline float send_eff(float knob, float mul, float lvl) { return lvl >= 0.0f ? lvl : knob * mul; }   // what goes to an aux: the knob scaled by a send lane, or a level lane's value (lvl < 0 = no level lane)
inline int  custom_initial(int target) { return custom_is_send(target) ? 127 : 0; }      // what a custom lane holds before its first event (the sends; the other targets: the channel's own setting, see the Control tab)
// CC numbers a custom lane cannot take: the ones the synth (or the MIDI import) already handles, the fine halves of 14 bit controllers (32..63) and the channel mode messages (120..)
inline bool custom_cc_reserved(int cc) {
    switch (cc) { case 0: case 1: case 2: case 5: case 6: case 7: case 10: case 11: case 64: case 65: case 66: case 67: case 68: case 71: case 72: case 73: case 74:
                  case 76: case 77: case 78: case 91: case 93: case 98: case 99: case 100: case 101: return true; }
    return cc >= 32 && cc <= 63 ? true : cc >= 120;
}
inline bool  custom_wide_ok(int cc)   { return cc >= 0 && cc < 32 && !custom_cc_reserved(cc); }                  // a 14 bit lane needs the MSB number 0..31 (its LSB is cc + 32)
inline const char* custom_target_name(int t) {
    static const char* N[CT_COUNT] = { "Nothing", "Aux 1 send", "Aux 2 send", "Aux 3 send", "Aux 4 send", "Bright (filter)", "Resonance", "Release", "Attack", "SF send", "Gain", "Tune", "Aux 1 level", "Aux 2 level", "Aux 3 level", "Aux 4 level", "Aux 1 return", "Aux 2 return", "Aux 3 return", "Aux 4 return", "Pads level", "Master level" };
    return t >= 0 && t < CT_COUNT ? N[t] : N[0];
}
extern std::atomic<bool>  g_ch_custom_wide[AUDIO_CHANNELS][NUM_CUSTOM];     // a 14 bit custom lane: its values are 0..16383 (MSB = the lane's CC, LSB = CC + 32)
extern std::atomic<int>   g_ch_custom_target[AUDIO_CHANNELS][NUM_CUSTOM];   // the target of each custom lane (CustomTarget)
extern std::atomic<float> g_ch_send_lvl[AUDIO_CHANNELS][4];                 // what the custom level lanes say the sends are (< 0 = no level lane: the knobs rule)
extern std::atomic<float> g_ch_send_mul[AUDIO_CHANNELS][4];                 // what the custom lanes do to the sends (1 = the knobs as set)
constexpr int CTL_STRIP_N = 5;                   // the lanes the strip under the piano roll offers (the others are in the Control tab only)
constexpr int BEND_CENTER = 8192;                // pitch bend 0..16383 (MIDI pitch wheel), 8192 = no bend
constexpr int BEND_MAX    = 16383;               // modulation is 0..127 (CC1); sustain is 0 or 127 (CC64)
                                                 // volume is 0..127 (CC7), pan is 0..127 with 64 in the middle (CC10)
inline int   vol_to_value(float v)   { return (int)std::lround(std::clamp(v, 0.0f, 1.0f) * 127.0f); }
inline float vol_from_value(int v)   { return (float)std::clamp(v, 0, 127) / 127.0f; }
inline int   pan_to_value(float p)   { p = std::clamp(p, -1.0f, 1.0f);  return std::clamp((int)std::lround(p < 0 ? 64.0f + p * 64.0f : 64.0f + p * 63.0f), 0, 127); }
inline float pan_from_value(int v)   { v = std::clamp(v, 0, 127);  return v <= 64 ? (float)(v - 64) / 64.0f : (float)(v - 64) / 63.0f; }

// One thing for the audio thread to do at a frame: a note on / off, or (ctl >= 0) a controller change: then `note` is the value.
struct PlayEvent { int64_t frame; int channel; int note; int velocity; bool on; int ctl = -1; };   // ctl: -1 a note, 0.. a controller, PLAY_END_MARK = does nothing (marks where the last audio take ends, so playback runs that long)
constexpr int PLAY_END_MARK = -2;
constexpr int PLAY_PAD = -3;                       // a recorded sample-pad hit: channel = the sample slot, note = the mode (smp::Mode), velocity = the gain in 1/1000, on = start (press) / off (release or stop)
extern std::vector<PlayEvent> g_events;           // sorted by frame; guarded by g_mutex
extern size_t g_next_event;                       // next event to fire; guarded by g_mutex
extern std::atomic<bool> g_playback_finished;     // the audio thread fired the last event

// ---- loop region ----
// While g_loop_on, the audio thread jumps from g_loop_end_f back to g_loop_start_f (sample exact) whenever the clock reaches
// the end from before it. A playhead that starts beyond the end plays on. Set with Synth::set_loop() (it converts ticks to frames).
constexpr int64_t LOOP_MIN_FRAMES = 8192;          // shortest loop: the clock wraps at most once per audio buffer
extern std::atomic<bool>     g_loop_on;
extern std::atomic<int64_t>  g_loop_start_f, g_loop_end_f;
extern std::atomic<uint32_t> g_loop_wraps;         // counts jumps, so the GUI thread can close and reopen the notes it is recording
extern void (*g_loop_chase_hook)(size_t next_event);   // called by the audio thread (g_mutex held) after a jump: controllers as at the loop start

extern std::atomic<float> g_dsp_load;        // 0..1, fraction of the buffer time spent rendering
extern std::atomic<float> g_dsp_peak;        // same, but the worst recent block (falls slowly)
extern std::atomic<float> g_dsp_cpu_peak;    // the part of that peak that was real work (the audio thread's own CPU time), same scale, falls the same way
extern std::atomic<float> g_dsp_wait_peak;   // the part spent waiting for the program's audio lock (the GUI thread was holding it)
extern std::atomic<int>   g_late_blocks;     // blocks that took longer than the audio they made (reset by Play / Rec)
extern std::atomic<int>   g_stalls;          // callbacks that came much later than the buffer lasts (the system did not run the audio thread in time: a dropout; reset by Play / Rec)
extern std::atomic<float> g_cb_burst_ms, g_cb_gap_ms, g_cb_stall_ms;   // diagnostics since Play / Rec: the longest run of back-to-back callbacks, the longest gap between callbacks (ms)
extern std::atomic<bool>  g_cb_stats_clear;             // set by Play / Rec: the two numbers above start again
std::string audio_device_info();                        // "PulseAudio, 3 x 128 frames at 48000 Hz": what the device really gave us (empty before audio_open)
extern std::atomic<int>   g_audio_buffer;    // frames per period asked of the device by audio_open() (128 .. 2048; the default is 256)
extern std::atomic<bool> g_ch_mono[AUDIO_CHANNELS];   // true: this channel plays the same signal on both speakers
extern std::atomic<bool> g_ch_solo[AUDIO_CHANNELS];   // true: this channel is soloed (while any is, only soloed channels are heard)
extern std::atomic<bool> g_ch_muted[AUDIO_CHANNELS];  // true: this channel is silent (it still plays along, so un-muting joins in)
extern std::atomic<float> g_ch_bend[AUDIO_CHANNELS];        // pitch bend, -1..+1 of the bend range (springs back to 0 in the UI)
extern std::atomic<bool>  g_play_sustain[AUDIO_CHANNELS];   // sustain asked for by the recorded song ...
extern std::atomic<bool>  g_live_sustain[AUDIO_CHANNELS];   // ... and by the player (the pedal or the Sustain switch): either holds the notes
void audio_apply_sustain(int c);                            // caller holds g_mutex: send the combined sustain state to the channel
void apply_controller_locked(int c, int type, int value);   // caller holds g_mutex: set bend / modulation / sustain from a recorded value
extern std::atomic<float> g_ch_vol[AUDIO_CHANNELS];         // the channel volume that sounds now, 0..1 (the song may be moving it)
extern std::atomic<float> g_ch_pan[AUDIO_CHANNELS];         // the pan that sounds now, -1..+1
void audio_apply_volume(int c);                             // caller holds g_mutex: send g_ch_vol to the channel
void audio_apply_pan(int c);                                // same for g_ch_pan (the centre while the channel is mono)
constexpr float GAIN_DB_MIN = -12.0f, GAIN_DB_MAX = 24.0f;              // the GAIN knob of a channel
inline float gain_from_db(float db) { return std::pow(10.0f, db / 20.0f); }
extern std::atomic<float> g_ch_gain[AUDIO_CHANNELS];        // the channel's gain trim as a factor (1 = 0 dB), applied with the volume
extern std::atomic<float> g_ch_breath_bright[AUDIO_CHANNELS];  // how much a closed breath (CC 2) darkens the brightness: 0 = not at all (the default), 1 = fully dark at breath 0
inline float breath_dark(float snd, float breath, float amt) { return std::clamp(snd - (1.0f - breath) * amt, -1.0f, 1.0f); }   // the brightness the filter gets
extern std::atomic<float> g_ch_breath[AUDIO_CHANNELS];      // breath controller (MIDI CC 2), 0..1, multiplied with the volume and the expression (1 = open)
extern std::atomic<bool>  g_ch_porta_legato[AUDIO_CHANNELS];      // portamento only between overlapping keys (the held note slides, no new attack)
extern std::atomic<bool>  g_ch_porta[AUDIO_CHANNELS];       // portamento on (MIDI CC 65)
extern std::atomic<int>   g_ch_portatime[AUDIO_CHANNELS];   // the glide time as a MIDI value 0..127 (MIDI CC 5): 10 ms .. 3 s, see porta_seconds
inline float porta_seconds_f(float v) { return 0.01f * std::pow(300.0f, std::clamp(v, 0.0f, 127.0f) / 127.0f); }
inline float porta_seconds(int v) { return porta_seconds_f((float)v); }
extern std::atomic<int>   g_ch_portafine[AUDIO_CHANNELS];     // MIDI CC 37: the fine part (1/128 step) of the glide time, live only; a new coarse value (CC 5, the lane, the knob) clears it
void audio_set_porta_from(int ch, int key);                   // MIDI CC 84: the next note of the channel glides from this key (once; WASTE and the Sampler)
extern std::atomic<float> g_ch_expr[AUDIO_CHANNELS];        // expression: a second volume (MIDI CC 11), 0..1, multiplied with the channel volume
enum { SND_BRIGHT = WCTL_BRIGHT, SND_RES = WCTL_RES, SND_RELEASE = WCTL_RELEASE, SND_ATTACK = WCTL_ATTACK, SND_PRESSURE = WCTL_PRESSURE, SND_COUNT = WCTL_COUNT };
extern std::atomic<float> g_ch_sfsend[AUDIO_CHANNELS];   // trim of the soundfont's own reverb / chorus sends of a channel (WASTE): -1..+1, 0 = as the soundfont says, the sends are multiplied by 1 + this
extern std::atomic<float> g_ch_snd[AUDIO_CHANNELS][SND_COUNT];   // live sound controllers (WASTE): brightness, resonance, release, attack -1..+1 (0 = unchanged), pressure 0..1
// a sound controller as a lane value (0..127, 64 = unchanged for brightness, resonance, release and attack; pressure 0..127) and back
inline int   snd_to_value(int k, float x)  { return k == SND_PRESSURE ? std::clamp((int)std::lround(x * 127.0f), 0, 127) : std::clamp(64 + (int)std::lround(x * 63.0f), 1, 127); }
inline float custom_gain_db(float v)   { return GAIN_DB_MIN + (GAIN_DB_MAX - GAIN_DB_MIN) * std::clamp(v, 0.0f, 127.0f) / 127.0f; }                  // CT_GAIN: the lane's value as dB ...
inline int   custom_gain_value(float db) { return std::clamp((int)std::lround((db - GAIN_DB_MIN) / (GAIN_DB_MAX - GAIN_DB_MIN) * 127.0f), 0, 127); }  // ... and back
inline float custom_tune_centsf(float v) { return std::clamp((std::clamp(v, 0.0f, 127.0f) - 64.0f) * 100.0f / 63.0f, -100.0f, 100.0f); }     // the same, without rounding (a 14 bit lane)
inline int   custom_tune_cents(int v)  { return std::clamp((int)std::lround((std::clamp(v, 0, 127) - 64) * 100.0f / 63.0f), -100, 100); }                // CT_TUNE: the lane's value as cents ...
inline int   custom_tune_value(int cents) { return std::clamp(64 + (int)std::lround(cents * 63.0f / 100.0f), 0, 127); }                                  // ... and back
inline float snd_from_value(int k, float v)  { if (k == SND_PRESSURE) return std::clamp(v, 0.0f, 127.0f) / 127.0f; const float x = std::clamp((v - 64.0f) / 63.0f, -1.0f, 1.0f); return std::fabs(x) < 0.02f ? 0.0f : x; }
inline const char* snd_name(int k)         { static const char* n[SND_COUNT] = { "Brightness", "Resonance", "Release", "Attack", "Pressure" }; return n[k]; }
constexpr int SND_CC[4] = { 74, 71, 72, 73 };    // brightness, resonance, release, attack
extern std::atomic<float> g_ch_mod[AUDIO_CHANNELS];         // modulation (vibrato depth), 0..1
extern std::atomic<bool>  g_ch_pitchfx[AUDIO_CHANNELS];     // false for drum kits: bend and modulation are ignored there
extern std::atomic<int>  g_ch_transpose[AUDIO_CHANNELS];   // semitones added to every note this channel sounds (0 for drum kits)

// Recorded audio takes (the audio channels Rec 1 and Rec 2): a take is stereo float audio at the engine's rate, placed at a song-clock frame.
struct AudioTake { int64_t start = 0;  std::shared_ptr<const smp::Data> data;  int64_t offset = 0, frames = 0; };   // plays `frames` frames of data from `offset`
void audio_takes_set(int ch, const std::vector<AudioTake>& takes);                     // replaces the takes of audio channel ch (0 or 1)
void audio_chan_mix(int ch, float level, float balance, bool mute);                    // level 0..2, balance -1..1
extern std::atomic<bool>  g_rec_solo[2];                                              // Rec 1 / Rec 2 soloed: the solo is shared with the 16 channels (while anything is soloed, only the soloed ones are heard)
extern std::atomic<float> g_ret_trim[NUM_AUX], g_pad_trim, g_master_trim;                   // what the custom lanes with a Return / Pads / Master target say (1 = the knob as it is)
extern std::atomic<float> g_pad_level;                                                  // the Pads strip: level of every sample pad (0..1), mute and solo (the solo is shared with the channels)
extern std::atomic<bool>  g_pad_mute, g_pad_solo;
float audio_pad_peak(int side);                                                         // meter of the pads' samples (0..1)
extern std::atomic<float> g_audio_level[2][2];                                         // meter of each audio channel and side (0..1)
extern std::atomic<bool> g_plugin_pdc;               // hold the rest of the mix back by the latency of the CLAP plugins (Settings > Audio)
extern std::atomic<int> g_latency_ms;                  // output-latency compensation for recorded notes
extern std::atomic<uint16_t> g_playing[128];           // per MIDI note: bit c set while playback sounds it on channel c
void clear_play_marks();
int64_t song_pos_now_locked();                         // caller holds g_mutex; finer than the buffer size

// Load a soundfont and swap it in (also used for the first load). Returns false and keeps the old one on failure.
// `under_lock` (optional) runs right after the swap with g_mutex still held, so the audio thread never renders a note on the new
// soundfont before the channels' instruments are set (the slow loading itself happens before the lock).
// The vocoder, for the band display (read only, may be a block old).
const fx::GenFx* audio_vocoder();
bool switch_soundfont(const std::string& path, const std::function<void()>& under_lock = {});

// Which keys an instrument can play, and what the soundfont calls the sample on each one.
// name[k] is empty when the soundfont gives no usable name. Takes g_mutex itself.
struct PresetKeys { bool avail[128]; char name[128][24]; };
void preset_keys(int preset, PresetKeys& out);
bool audio_soundfont_mapped();               // the loaded soundfont is memory-mapped (Low memory mode)
void unload_soundfont();                     // call after audio_close()

bool audio_open();                           // open the default output device (stereo, g_audio_buffer-frame periods)
bool audio_start();
void audio_close();                          // stops the callback, so g_sf can be freed afterwards
// A function the audio callback calls with the finished output (after the master volume, the equalizer and the limiter, before the metronome), every
// block: `running` = the transport runs. It must not wait or allocate. nullptr = none. (The bounce input of Rec 1 / Rec 2 uses it.)
void audio_set_output_sink(void (*fn)(const float* stereo, int frames, bool running));
void audio_set_master_volume(float v);       // linear gain, 0..2 (+6 dB); applied to the instruments only, not to the metronome
extern std::atomic<int>   g_metro_sound;     // 0 = beep, 1 = wood block, 2 = click, 3 = hi-hat (METRO_SOUNDS)
extern std::atomic<float> g_metro_vol;       // 0..1, metronome loudness (independent of the master volume and mute)
