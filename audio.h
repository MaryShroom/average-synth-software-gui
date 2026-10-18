// Audio side: the shared TinySoundFont instance and the miniaudio output device.
// Only audio.cpp (and synth.cpp) include tsf.h / miniaudio.h, so the other files compile faster.
#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <cstdint>
#include <vector>
#include <cmath>

struct tsf;                                  // TinySoundFont's opaque type

constexpr int SAMPLE_RATE = 44100;
constexpr int PPQ = 960;                       // ticks per quarter note: notes are stored in ticks
constexpr int BEATS_PER_BAR = 4;               // 4/4 for now

// ---- tempo map ----
// Notes are stored in ticks; the tempo map turns ticks into audio frames and back. It is piecewise constant:
// g_tempo[i] is in force from its tick until the next point. g_tempo[0].tick is always 0 (the starting tempo).
// Edit it only while the transport is stopped and with g_mutex held (Synth::set_tempo_at does that). The GUI thread
// reads it freely (it is also the only editor); the audio thread reads it under g_mutex, and only while running.
struct TempoPoint { int64_t tick; double bpm; };
extern std::vector<TempoPoint> g_tempo;
void    tempo_reset(double bpm);                  // a single point at tick 0
void    tempo_set(int64_t tick, double bpm);      // add a change, or replace the one at that tick (tick 0 = start tempo)
bool    tempo_remove(int64_t tick);               // false for tick 0 or when there is no change there
double  tempo_at(int64_t tick);                   // bpm in force at this tick
double  tempo_frames_d(double ticks);             // ticks -> frames, fractional
double  tempo_ticks_d(double frames);             // frames -> ticks, fractional
inline int64_t ticks_to_frames(int64_t ticks) { return (int64_t)std::llround(tempo_frames_d((double)ticks)); }
inline int64_t frames_to_ticks(int64_t frames) { return (int64_t)std::llround(tempo_ticks_d((double)frames)); }

// Shared with the audio thread: g_sf must only be touched while holding g_mutex
constexpr int AUDIO_CHANNELS = 16;
extern tsf* g_sf[AUDIO_CHANNELS];
extern std::atomic<float> g_level[AUDIO_CHANNELS][2];
extern std::atomic<float> g_master_level[2];       // left / right peak of the final output (after master volume and metronome)
bool meters_active();
extern std::mutex g_mutex;
extern std::atomic<int64_t> g_song_pos;         // transport clock: frames since the transport started
extern std::atomic<bool>    g_transport_running;
extern std::atomic<bool>    g_metronome;

struct PlayEvent { int64_t frame; int channel; int note; int velocity; bool on; };
extern std::vector<PlayEvent> g_events;           // sorted by frame; guarded by g_mutex
extern size_t g_next_event;                       // next event to fire; guarded by g_mutex
extern std::atomic<bool> g_playback_finished;     // the audio thread fired the last event

extern std::atomic<float> g_dsp_load;        // 0..1, fraction of the buffer time spent rendering
extern std::atomic<float> g_dsp_peak;        // same, but the worst recent block (falls slowly)
extern std::atomic<int>   g_late_blocks;     // blocks that took longer than the audio they made (reset by Play / Rec)
extern std::atomic<bool> g_ch_mono[AUDIO_CHANNELS];   // true: this channel plays the same signal on both speakers
extern std::atomic<bool> g_ch_solo[AUDIO_CHANNELS];   // true: this channel is soloed (while any is, only soloed channels are heard)
extern std::atomic<bool> g_ch_muted[AUDIO_CHANNELS];  // true: this channel is silent (it still plays along, so un-muting joins in)
extern std::atomic<float> g_ch_bend[AUDIO_CHANNELS];        // pitch bend, -1..+1 of the bend range (springs back to 0 in the UI)
extern std::atomic<float> g_ch_mod[AUDIO_CHANNELS];         // modulation (vibrato depth), 0..1
extern std::atomic<bool>  g_ch_pitchfx[AUDIO_CHANNELS];     // false for drum kits: bend and modulation are ignored there
extern std::atomic<int>  g_ch_transpose[AUDIO_CHANNELS];   // semitones added to every note this channel sounds (0 for drum kits)

extern std::atomic<int> g_latency_ms;                  // output-latency compensation for recorded notes
extern std::atomic<uint16_t> g_playing[128];           // per MIDI note: bit c set while playback sounds it on channel c
void clear_play_marks();
int64_t song_pos_now_locked();                         // caller holds g_mutex; finer than the buffer size

// Load a soundfont and swap it in (also used for the first load). Returns false and keeps the old one on failure.
bool switch_soundfont(const std::string& path);

// Which keys an instrument can play, and what the soundfont calls the sample on each one.
// name[k] is empty when the soundfont gives no usable name. Takes g_mutex itself.
struct PresetKeys { bool avail[128]; char name[128][24]; };
void preset_keys(int preset, PresetKeys& out);
void unload_soundfont();                     // call after audio_close()

bool audio_open();                           // open the default output device (stereo, 256-frame periods)
bool audio_start();
void audio_close();                          // stops the callback, so g_sf can be freed afterwards
void audio_set_master_volume(float v);       // 0..1, linear; applied to the instruments only, not to the metronome
extern std::atomic<float> g_metro_vol;       // 0..1, metronome loudness (independent of the master volume and mute)
