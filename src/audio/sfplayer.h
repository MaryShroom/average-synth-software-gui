// Soundfont player: wraps TinySoundFont (file loading, presets) and our own voice engine behind one set of sf_* calls.
// Both engines read the same preset/region data. Channel settings (preset, tuning, bend range, volume, pan, sustain) go to both,
// so the engine can be switched at any moment; notes and rendering go to the engine selected in Settings.
#pragma once
#include <atomic>
#include <string>

struct tsf;
namespace sfp { class Player; }

enum SfEngine { SF_ENGINE_TSF = 0, SF_ENGINE_OWN = 1 };
extern std::atomic<int> g_sf_engine;                  // read by the audio thread, written from the UI

struct SfInst {
    tsf*         t   = nullptr;
    sfp::Player* own = nullptr;
    int          cur = SF_ENGINE_TSF;                 // engine that currently holds this instance's sounding notes
};

SfInst* sf_load(const char* path);
SfInst* sf_copy(SfInst* f);                           // shares the sample data
void    sf_close(SfInst* f);
void    sf_set_output(SfInst* f, int rate);           // stereo interleaved
bool    sf_set_max_voices(SfInst* f, int n);          // also lowers the limit (voices above it end at once)

int         sf_get_presetcount(const SfInst* f);
int         sf_get_presetindex(const SfInst* f, int bank, int preset);
const char* sf_get_presetname(const SfInst* f, int preset);

void  sf_channel_set_presetindex(SfInst* f, int ch, int preset);
void  sf_channel_set_tuning(SfInst* f, int ch, float semitones);
void  sf_channel_set_pitchrange(SfInst* f, int ch, float semitones);
float sf_channel_get_pitchrange(SfInst* f, int ch);
void  sf_channel_set_pitchwheel(SfInst* f, int ch, int wheel);
void  sf_channel_set_volume(SfInst* f, int ch, float vol);
void  sf_channel_set_pan(SfInst* f, int ch, float pan);
void  sf_channel_set_sustain(SfInst* f, int ch, int on);

void  sf_channel_note_on(SfInst* f, int ch, int key, float vel);
void  sf_channel_note_off(SfInst* f, int ch, int key);
void  sf_channel_note_off_all(SfInst* f, int ch);
void  sf_channel_sounds_off_all(SfInst* f, int ch);
void  sf_note_off_all(SfInst* f);
int   sf_active_voice_count(SfInst* f);
void  sf_render_float(SfInst* f, float* stereo, int frames, int mixing);

// region info of one preset, for the key-range display
struct SfRegionInfo { int lokey, hikey; unsigned offset; };
int   sf_preset_regions(const SfInst* f, int preset, SfRegionInfo* out, int max);   // returns the count
