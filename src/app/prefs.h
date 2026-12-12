// App preferences: a small text file in ~/.config/average-synth-software/settings.conf (or $XDG_CONFIG_HOME).
// Read once at startup, written once when the program closes. Not part of any project file.
#pragma once

#include "synth.h"

struct Prefs {
    // Kept live here: the piano roll reads and writes these directly.
    int   snap_idx = 2;          // piano roll snap (index into the Snap list; 2 = 1/16)
    float zoom     = 80.0f;      // piano roll zoom, pixels per beat
    float roll_row_h = 18.0f;    // piano roll: pixels per key row (the drum grid scales with it), 10..80
    float ch_row_h   = 112.0f;   // Channels tab: height of a channel row in pixels, 56..400
    bool  ghost    = true;       // ghost notes of the other channels
    bool  pencil   = true;       // piano roll mode: true = pencil, false = cursor
    int   follow_mode = 0;       // playhead follow while playing: 0 = Page, 1 = Smooth, 2 = Off
    int   follow_pos  = 20;      // where the playhead sits in the view after a jump / while smooth scrolling, % of the width
    int   ui_scale = 100;        // whole-window scale in %: 0 = Auto (from the display's DPI), else 75..200
    int   win_w = 0, win_h = 0;  // window size at the last exit (0 = never saved), and whether it was maximised
    bool  win_max = false;
    bool  smooth_text  = true;   // Settings > Graphics: a system font for the interface when one is found (else the built-in font)
    bool  native_frame = false;  // false = our own title bar (borderless window, the default); true = the window manager's title bar
    std::string render_driver = "auto";   // SDL render driver: "auto" = a GPU driver first, or a name from SDL (opengl, software, ...); used at the next start
    PadSet pads;                 // performance pads, read at start (prefs_apply gives them to the Synth)
    bool  pkg_font = false;      // Project tab: Export package includes the soundfont
    bool  project_font = false;  // Project tab: copy the soundfont beside a saved .asproj
    int   fps_mode = 1;          // frame rate limit while drawing: 0 = 30 fps, 1 = 60 fps, 2 = unlimited
    bool  vsync = false;         // wait for the display's refresh when presenting a frame
    bool  power_save = true;     // idle (nothing happening) = redraw only 10 times a second; off = keep drawing at the frame rate limit
    bool  compact_samples = true;   // Sampler sounds are kept in memory as 16 bit, one side when both are equal (audio_sample_decode_file)
    bool  sf_lowmem = false;     // Low memory mode: soundfonts stay on disk (memory-mapped), the samples a preset needs are read ahead (waste.h)
    bool  keep_awake = false;    // a low-priority helper thread keeps a core busy so the CPU does not clock down (cpu_awake.h)
    int   keep_awake_cores = 1;  // helper threads: 1, 2, 4, or 0 = every core
    int   keep_awake_duty = 50;  // how much of the time it is busy, 10..100 %
    bool  smp_copy = true;       // a sample put on a pad is copied into ~/AverageSynthSoftware/samples/ (the pad uses the copy)
    int   eq_curve = 0;          // equalizer graph: 0 = total curve, 1 = a curve per band, 2 = both
    int   bm_type = 0;           // Mixer bend / mod control: 0 pad bend sideways, 1 pad bend up/down, 2 sliders upright, 3 sliders flat
    int   mid_format = 1;        // Export .mid: 1 = a track per channel, 0 = one track
    bool  copy_font = true;      // Project tab: copy the soundfont beside an exported .mid

    // Collected from / applied to the live objects at startup and exit.
    float master_db  = Synth::MASTER_DB_DEFAULT;   // master volume, dB
    bool  limiter    = true;     // safety limiter on the master output
    int   vel_curve  = 1;        // velocity -> loudness: 0 = linear, 1 = GM (squared, like fluidsynth)
    int   sample_rate = 44100;   // playback engine rate: 44100 or 48000 (read at start; the audio device may convert it)
    int   audio_buffer = 256;    // frames per audio period (128 .. 2048): bigger survives CPU spikes, smaller plays with less delay; read at start
    int   max_voices = MAX_VOICES_DEFAULT;   // voice limit per channel
    int   wav_format = 1;        // Export .wav: 0 = 16 bit, 1 = 24 bit, 2 = 32 bit float
    std::string theme = "Dark";   // Settings > Theme: the name of the theme (a built in one, or a file in the themes folder)
    bool  theme_working = false; // the colours were edited and not saved: they are kept in themes/.working.theme
    bool  visual_tab = false;    // the hidden Visual tab is shown (a key sequence toggles it)
    int   ruler_snap = 0;        // what the rulers snap to (start position, loop drag, markers, hover time): 0 = the Piano Roll's snap, 1..5 = 1/4, 1/8, 1/16, 1/32, Off
    int   roll_labels = 0;       // Piano Roll keyboard: names on 0 = only C, 1 = every key, 2 = white keys, 3 = black keys
    int   audio_lossy = 0;       // Export audio: 1 = .mp3, 2 = .ogg (needs libmp3lame / libvorbis on the system); 0 = .wav / .flac
    int   audio_kbps = 192;      // ... its bit rate
    bool  audio_flac = false;    // Export audio: .flac instead of .wav
    int   wav_rate = 44100;      // Export .wav: sample rate (44100, 48000, 88200 or 96000)
    int   export_speed = 100;    // Export audio: song speed in % (25..200)
    bool  wav_normalize = false; // Export .wav: scale to -1 dBFS
    float metro_vol  = 0.8f;
    bool  metronome  = false;
    int   latency_ms = -1;       // -1 = keep the value measured from the audio device
    struct PlugBind { std::string plugin, label;  uint32_t param = 0;  int source = -1; };      // MIDI learn of a CLAP plugin parameter: by the plugin's id and the parameter's id (see midi_in.h)
    std::vector<PlugBind> plug_bind;
    std::vector<int> midi_bind;  // MIDI learn: for each function the control that moves it (-1 = none, -2 or missing = the default), see midi_in.h
    std::string audio_in[2];     // the input of Rec 1 / Rec 2 ("" = the system's default input), see arec in io/audiorec.h
    bool  sf_custom      = false;  // false = search the default SoundFont folders; true = search sf_dirs (Settings > SoundFonts)
    std::vector<std::string> sf_dirs;   // the folders searched for .sf2 files when sf_custom is on (the list may be empty)
    int   arec_arm_mask  = 1;    // which audio channels the R1 / R2 buttons last had armed (bit 0 = Rec 1, bit 1 = Rec 2)
    float arec_gain_db[2] = { 0.0f, 0.0f };   // the input gain of Rec 1 / Rec 2 in dB (for a quiet microphone; a bounce ignores it)
    int   arec_format    = 1;    // the file format of audio takes: 0 = 16-bit, 1 = 24-bit, 2 = 32-bit float (as in the .wav export)
    int   arec_offset_ms = 0;    // Settings > Audio recording: an extra shift (-250..250 ms) of recorded takes, for a sound system whose latency is not what it says
    bool  midi_takeover   = true;  // Settings > MIDI: soft takeover, a knob only takes over a value when it reaches it (no jump)
    bool  midi_follow_ch  = false; // Settings > MIDI: a note on MIDI channel n plays on channel n of the synth (false: every note plays on the selected channel)
    int   midi_hold_max_s = 0;   // Settings > MIDI: let go of a key held through MIDI after this many seconds (0 = never): a lost note-off would leave a note sounding
    std::string midi_device2;    // the second MIDI port (a control surface) to open the same way, "" = none
    std::string midi_device;     // the MIDI keyboard to open at start and when it is plugged in ("" = none), see midi_in.h
    int   metro_sound = 0;       // metronome sound: 0 beep, 1 wood block, 2 click, 3 hi-hat
    int   octave_start = 0;      // the keyboard octave at start (-5..5)
    int   autosave_secs = 30;    // seconds between autosaves of unsaved work (0 = off)
    bool  knob_image = true;     // Settings > Interface: knobs are the image icons/knob.svg (one quad, cheap) instead of the ring with live arcs
    int   knob_scale = 100;      // Settings > Interface: size of the knobs in the Mixer and Effects tabs, % (75..150)
    int   fx_min = 0;            // Effects tab: which panels are minimized (bit 0..3 = Aux 1..4, bit 4 = the Vocoder)
    int   tab_style  = 1;        // Settings > Interface: what the tabs show: 0 = names, 1 = icons (the name is in the tooltip), 2 = icons and names, 3 = icons with the name on the open tab only
    int   start_tab  = 0;        // the tab shown at start (index in the tab bar: Channels, Mixer, Effects, Rack, Piano Roll, Control, Notes, Pads, Project, Settings, Audio: the Audio tab sits after Control in the bar)
    bool  scale_shade = true;    // piano roll: shade the rows of the song key's scale (only when the song has a key)
    bool  show_seeker = true;    // the song position bar under the time readout
    int   seeker_size = 1;       // its thickness: 0 thin, 1 normal, 2 thick
    int   seeker_snap = 3;       // a click on it lands on: 0 anywhere, 1 the nearest beat, 2 the nearest bar, 3 the Ruler snap
    bool  reopen_last = false;   // open the project that was open at the last exit
    std::string last_project;    // that project's file (written at exit; "" = none or never saved)
    bool  keys       = true;     // computer-keyboard piano keys on/off (Tab)
};

extern Prefs g_prefs;

// Snap steps in ticks: the Piano Roll's Snap box (1/4, 1/8, 1/16, 1/32, Off = 1 tick) and the Ruler snap box (As roll, 1/4 .. 1/32, Off).
inline int roll_snap_ticks() {
    const int t[] = { PPQ, PPQ / 2, PPQ / 4, PPQ / 8, 1 };
    return t[g_prefs.snap_idx < 0 ? 0 : g_prefs.snap_idx > 4 ? 4 : g_prefs.snap_idx];
}
inline int ruler_snap_ticks() {
    const int t[] = { PPQ, PPQ / 2, PPQ / 4, PPQ / 8, 1 };
    const int m = g_prefs.ruler_snap < 0 ? 0 : g_prefs.ruler_snap > 5 ? 5 : g_prefs.ruler_snap;
    return m == 0 ? roll_snap_ticks() : t[m - 1];
}
extern std::vector<std::string> g_render_drivers;   // the drivers SDL offers on this machine (filled at start-up)
extern std::string g_render_gpu;      // the GPU name from OpenGL ("" = the driver does not tell, or no OpenGL)
extern bool g_render_accel, g_render_vsync;   // what the renderer reports: hardware accelerated / synced to the display
extern bool g_render_cpu_gl;          // OpenGL is there but runs on the CPU (llvmpipe / softpipe / swrast): as slow as the software renderer
extern int  g_render_maxtex;          // the largest texture the renderer takes (0 = unknown)
extern std::string g_render_active;   // the render driver SDL really gave us (set once at start-up), shown in Settings and on the splash

std::filesystem::path prefs_config_dir();   // ~/.config/average-synth-software (or under $XDG_CONFIG_HOME): settings.conf and the eq/ folder live here
void prefs_load();                    // fills g_prefs from the file (missing / bad lines keep the defaults)
void prefs_apply(Synth& s);           // call after audio_open(), before synth.apply_volume()
void prefs_save(const Synth& s);      // call before audio_close()
