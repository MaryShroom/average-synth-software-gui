// WASTE, the Wavetable Audio Synthesis & Transmission Engine: our own soundfont voice engine. This file wraps it and TinySoundFont
// (which still loads the files and holds the presets) behind one set of sf_* calls.
// Both engines read the same preset/region data. Channel settings (preset, tuning, bend range, volume, pan, sustain) go to both,
// so the engine can be switched at any moment; notes and rendering go to the engine selected in Settings.
#pragma once
#include <atomic>
#include <memory>
#include <string>

struct tsf;
namespace waste { class Player; }
namespace smp { class Keys; struct Patch; }

enum SfEngine { SF_ENGINE_TSF = 0, SF_ENGINE_OWN = 1 };         // 1 = WASTE
enum WasteInterp { WASTE_LINEAR = 0, WASTE_CUBIC = 1, WASTE_SINC8 = 2 };
extern std::atomic<int> g_sf_engine;                  // read by the audio thread, written from the UI
enum WasteAtten { WASTE_ATTEN_TSF = 0, WASTE_ATTEN_FLUID = 1, WASTE_ATTEN_SPEC = 2 };   // how strongly an instrument's "initial attenuation" cuts its loudness
enum WasteLoopXf { WASTE_LOOPXF_OFF = 0, WASTE_LOOPXF_SHORT = 1, WASTE_LOOPXF_LONG = 2 };   // crossfade across the join of a sample loop: none, 5 ms, 20 ms
enum WasteSteal { WASTE_STEAL_RELEASE = 0, WASTE_STEAL_QUIET = 1, WASTE_STEAL_OLDEST = 2 };   // when every voice is busy: only voices in their release (as TinySoundFont) / then the quietest / then the oldest
extern std::atomic<int> g_waste_steal;
extern std::atomic<int> g_waste_loopxf;
extern std::atomic<int> g_waste_sendlvl;              // percent (0..200): how much of the soundfont's own reverb / chorus sends reaches the Reverb / Chorus effects (WASTE), 100 = as the soundfont says
extern std::atomic<int> g_waste_atten;
extern std::atomic<int> g_waste_interp;               // how WASTE reads between two samples of the soundfont
extern std::atomic<bool> g_sf_lowmem;                 // Low memory mode: the next soundfont that is loaded stays on disk (memory-mapped) and its samples come in when a note needs them
extern std::atomic<bool> g_waste_legacy;              // tests only: WASTE takes the velocity the way TinySoundFont does (parity with it)

struct SfInst {
    tsf*         t   = nullptr;
    waste::Player* own = nullptr;
    smp::Keys*   samp = nullptr;                      // the sample instrument (sampinst.h): while it has a patch, this instance plays it instead of the soundfont
    int          samp_wheel = 8192;
    int          cur = SF_ENGINE_TSF;                 // engine that currently holds this instance's sounding notes
    std::atomic<int> warm[16];                        // low memory mode: the preset (+1) a channel just got, 0 = none; the warm-up thread reads and clears it
};

// live sound controllers of a channel (WASTE only): brightness (CC 74, filter cutoff +-2400 cents), resonance (CC 71, +-12 dB), release time (CC 72, x0.25 .. x4),
// attack time (CC 73, x0.25 .. x4) take -1..+1 with 0 = unchanged; pressure (channel aftertouch: vibrato up to 50 cents) takes 0..1 with 0 = none
enum WasteCtl { WCTL_BRIGHT = 0, WCTL_RES, WCTL_RELEASE, WCTL_ATTACK, WCTL_PRESSURE, WCTL_COUNT };

SfInst* sf_load(const char* path);
void    sf_set_offline(SfInst* f, bool on);           // an export: the Sampler starts all its notes at once (no real time budget)
SfInst* sf_copy(SfInst* f);                           // shares the sample data
void    sf_close(SfInst* f);
bool    sf_is_mapped(const SfInst* f);                // the samples are memory-mapped (low memory mode)
void    sf_set_sample(SfInst* f, std::shared_ptr<const smp::Patch> p);   // the channel of this instance plays a sample instrument (null: the soundfont again); sf_copy carries it over
bool    sf_has_sample(const SfInst* f);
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
void  sf_channel_set_ctl(SfInst* f, int ch, int which, float v);        // WasteCtl; TinySoundFont ignores them
void  sf_channel_set_oneshot(SfInst* f, int ch, bool on);             // one-shot keys: a key up does not end a sound that does not loop (soundboard / sound effects); both engines and the Sampler
void  sf_channel_set_porta_legato(SfInst* f, int ch, bool on);          // portamento only between overlapping keys: the held note itself slides (WASTE and the Sampler)
void  sf_channel_set_porta_from(SfInst* f, int ch, int key, float seconds);   // MIDI CC 84: the next note of the channel glides from this key (once), in `seconds` when portamento is off
void  sf_channel_set_porta(SfInst* f, int ch, float seconds);           // portamento: the glide time in seconds, 0 = off (WASTE and the Sampler; TinySoundFont ignores it)

void  sf_channel_note_on(SfInst* f, int ch, int key, int velocity);   // MIDI velocity 1..127: TinySoundFont gets it through vel_to_gain, WASTE uses it as it is
void  sf_channel_note_off(SfInst* f, int ch, int key);
void  sf_channel_note_off_all(SfInst* f, int ch);
extern std::atomic<uint16_t> g_sounding[128];   // per key: bit c is set while channel c holds that key down (played by hand, by MIDI or by the song); the vocoder's own synth plays these
void  sf_channel_sounds_off_all(SfInst* f, int ch);
void  sf_note_off_all(SfInst* f);
int   sf_active_voice_count(SfInst* f);
void  sf_render_float(SfInst* f, float* stereo, int frames, int mixing);
bool  sf_render_sends(SfInst* f, float* stereo, int frames, float* rev, float* cho);   // like sf_render_float (mixing off); WASTE also adds the voices' own reverb / chorus sends to rev / cho (stereo, cleared by the caller, may be null); true when it did


// region info of one preset, for the key-range display
struct SfRegionInfo { int lokey, hikey; unsigned offset; };
int   sf_preset_regions(const SfInst* f, int preset, SfRegionInfo* out, int max);   // returns the count
