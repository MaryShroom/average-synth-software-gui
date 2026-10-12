// Audio side: the shared TinySoundFont instance and the miniaudio output device.
// Only audio.cpp (and synth.cpp) include tsf.h / miniaudio.h, so the other files compile faster.
#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <cstdint>
#include <vector>

struct tsf;                                  // TinySoundFont's opaque type

constexpr int SAMPLE_RATE = 44100;

// Shared with the audio thread: g_sf must only be touched while holding g_mutex
constexpr int AUDIO_CHANNELS = 16;
extern tsf* g_sf[AUDIO_CHANNELS];
extern std::atomic<float> g_level[AUDIO_CHANNELS][2];
bool meters_active();
extern std::mutex g_mutex;
extern std::atomic<int64_t> g_song_pos;         // transport clock: frames since the transport started
extern std::atomic<bool>    g_transport_running;

struct PlayEvent { int64_t frame; int channel; int note; int velocity; bool on; };
extern std::vector<PlayEvent> g_events;           // sorted by frame; guarded by g_mutex
extern size_t g_next_event;                       // next event to fire; guarded by g_mutex
extern std::atomic<bool> g_playback_finished;     // the audio thread fired the last event

extern std::atomic<float> g_dsp_load;        // 0..1, fraction of the buffer time spent rendering
extern std::atomic<bool>  g_mono;            // true: both speakers get the same signal

// Load a soundfont and swap it in (also used for the first load). Returns false and keeps the old one on failure.
bool switch_soundfont(const std::string& path);
void unload_soundfont();                     // call after audio_close()

bool audio_open();                           // open the default output device (stereo, 256-frame periods)
bool audio_start();
void audio_close();                          // stops the callback, so g_sf can be freed afterwards
void audio_set_master_volume(float v);       // 0..1, linear
