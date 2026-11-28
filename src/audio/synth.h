// Everything the GUI thread owns: settings per channel, held notes, status text, and the operations on them.
// The audio thread only ever touches g_sf (see audio.h), always under g_mutex.
#pragma once

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>
#include <map>
#include <cstdint>
#include <deque>
#include <memory>
#include "audio.h"
#include "pads.h"

namespace fs = std::filesystem;

// One recorded note. Times are in ticks (PPQ per quarter note), so they follow the tempo.
struct NoteEvent {
    int64_t start;
    int64_t length;       // ticks; -1 while the key is still down
    int     note;
    int     velocity;
    bool    selected = false;     // piano roll selection (not saved in the project)
    bool    pasted   = false;     // just pasted: drawn green until the selection changes
};

// One controller change: its time and a value in MIDI units (see CtlType in audio.h). A lane is sorted by tick and each
// value holds until the next event, like MIDI controller data.
struct CtlEvent {
    int64_t tick;
    int     value;
};

struct Track {
    std::vector<NoteEvent> notes;
    std::vector<CtlEvent>  ctl[CTL_COUNT];   // bend, modulation, sustain
};

// A named flag on the song's ruler (Verse, Chorus ...). Saved in the project, written to / read from a .mid as a marker.
struct SongMarker { int64_t tick; std::string name; };
constexpr int MAX_MARKERS = 1000;

// The song's key: a tonic (0 = C ... 11 = B) and major or minor; root -1 = no key. It is information (and the scale shading of the piano roll),
// it never changes a note. MIDI key signatures count sharps / flats (-7..7) of the major key (the relative major for a minor key).
inline bool key_scale_has(int root, bool minor, int pc) {
    static const bool MAJ[12] = { 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1 };
    static const bool MIN[12] = { 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0 };
    if (root < 0) return false;
    const int k = ((pc - root) % 12 + 12) % 12;
    return minor ? MIN[k] : MAJ[k];
}
inline int key_to_sf(int root, bool minor) {                        // sharps (+) / flats (-) of the key signature
    const int major_pc = minor ? (root + 3) % 12 : root;
    int sf = (major_pc * 7) % 12;
    if (sf > 6) sf -= 12;
    return sf;
}
inline void key_from_sf(int sf, bool minor, int& root) {
    sf = sf < -7 ? -7 : sf > 7 ? 7 : sf;
    const int major_pc = ((sf * 7) % 12 + 12) % 12;
    root = minor ? (major_pc + 9) % 12 : major_pc;
}
inline const char* key_root_name(int pc) {
    static const char* N[12] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    return N[((pc % 12) + 12) % 12];
}
inline std::string clean_marker_name(const std::string& in) {
    std::string t;
    for (unsigned char ch : in) t += (ch < 32 || ch == 127) ? ' ' : (char)ch;
    const size_t a = t.find_first_not_of(' '), b = t.find_last_not_of(' ');
    t = a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
    if (t.size() > 32) { size_t n = 32; while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) --n; t.resize(n); }
    return t.empty() ? std::string("Marker") : t;
}

struct Sf2Preset { std::string name; int bank, prog; };
// The preset list of a SoundFont 2 file, read from its header chunk without loading the samples. False when the file is not a readable .sf2.
bool sf2_preset_table(const fs::path& file, std::vector<Sf2Preset>& out);


// A channel name as the program keeps it: no control characters, no spaces at the ends, at most 32 bytes (never cut inside a UTF-8 character).
// Names that are only the default label ("Channel 3") count as no name.
inline std::string clean_channel_name(const std::string& in) {
    std::string t;
    for (unsigned char ch : in) t += (ch < 32 || ch == 127) ? ' ' : (char)ch;
    size_t a = t.find_first_not_of(' '), b = t.find_last_not_of(' ');
    t = a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
    if (t.size() > 32) { size_t n = 32; while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) --n; t.resize(n);  while (!t.empty() && t.back() == ' ') t.pop_back(); }
    if (t.rfind("Channel ", 0) == 0 && t.size() > 8 && t.find_first_not_of("0123456789", 8) == std::string::npos) t.clear();
    return t;
}

struct Synth {
    std::vector<fs::path> fonts;
    int font_index = -1;
    int preset_count = 0;
    int octave_shift = 0;                      // in octaves
    bool sostenuto_down = false;               // MIDI CC 66: the keys that were down when it went down keep sounding until it goes up (live only, not recorded)
    bool soft_down = false;                    // MIDI CC 67: new notes are softer (velocity x 0.75; the recorded velocity is the softer one)
    std::vector<std::pair<int, int>> sost_keys;   // (channel, sound key) held by the sostenuto pedal
    bool pedal_down = false;                   // the Space key (sustain pedal) is held ...
    int  pedal_ch   = 0;                       // ... for the channel that was selected when it went down
    PadSet pads;                               // performance pads (Numpad); kept in the preferences
    bool   pad_down[PAD_COUNT] = {};           // pads being held (keyboard or mouse), for the Pads tab
    int    pad_sample_slot[PAD_COUNT] = { -1, -1, -1, -1, -1, -1, -1, -1, -1 };   // the sample slot a held pad started (-1: none), so its release finds it after a bank switch
    // The Pads channel: sample-pad hits played while recording. A hit is when a sample pad started (`on`) or stopped (a Hold pad let go, a Loop pad pressed again).
    // Their ticks are the song-clock ticks the sample really started at (a pad with sync was already moved to its beat / bar). Replay goes through the event list.
    struct PadHit { int64_t tick = 0; int slot = 0; bool on = true; int mode = 0; float gain = 1.0f; };
    std::vector<PadHit> pad_hits;              // sorted by tick; saved in the project (with the pad layout)
    std::vector<PadHit> pad_hits_before;       // when the recording began, for one undo step
    std::deque<std::vector<PadHit>> pad_undo_stack, pad_redo_stack;
    void record_pad_hit(int slot, bool on, int mode, float gain, int64_t frame);   // GUI thread: stores a hit while recording
    void pad_hits_recording_done(int64_t stop_tick);   // closes Hold pads still down, sorts, and stores the undo step
    void clear_pad_hits();                     // one undo step
    void undo_pad_hits();
    void redo_pad_hits();
    // Pad notes (a start with its stop) can be moved, resized and deleted (the transport stopped). A note is found by its pad and the ticks of its start and stop.
    int  pad_hit_index(int slot, bool on, int64_t tick) const;                  // -1 when there is none
    int64_t pad_note_end(int slot, int64_t on_tick) const;                      // the tick of the stop that belongs to a start (the next stop of that pad), -1 when it never stops
    void pad_note_set(int slot, int64_t on_tick, int64_t off_tick, int64_t new_on, int64_t new_off);   // off_tick / new_off -1 = none; a new stop is added when there was none
    void pad_hits_checkpoint();                                                 // one undo step of the hits as they are now (call before the first change of a drag)
    void delete_pad_note(int slot, int64_t on_tick);                            // the start and its stop; one undo step
    void refresh_pad_samples();                // loads the samples the hits use and sets their sends (before the events are built)
    bool keys_enabled = true;                  // computer-keyboard piano keys on/off (Tab toggles)
    bool muted = false;
    float master_db = -4.0f;                   // master volume in dB: MASTER_DB_MIN (= silence) .. MASTER_DB_MAX, whole steps
    static constexpr float MASTER_DB_MIN = -60.0f, MASTER_DB_MAX = 6.0f, MASTER_DB_DEFAULT = -4.0f;
    bool strike_velocity = true;               // mouse: click height on a key sets the velocity
    int  last_velocity   = 0;                  // velocity of the most recent note, shown in the footer for testing
    static constexpr int MOUSE_ID = 1000;
    int mouse_key = -1;
    int piano_recenter = 3;                    // frames left to scroll the piano to the current octave
    static constexpr int base_note = 60;       // C4

    static constexpr int NUM_CHANNELS = AUDIO_CHANNELS;
    int channel = 0;                           // selected channel 0-15 (shown as 1-16)

    bool show_piano = false;                   // hidden at startup: the Show button brings it back
    bool show_mix   = true;                    // Mixer tab: the selected channel's knob panel is open
    bool show_help  = false;                   // the keyboard help window (the "?" button or F1)
    bool show_about = false;                   // the About window (the About button in the keyboard help window)

    // A channel can play one recorded or imported sound on its keys instead of a soundfont instrument (see sampinst.h). Saved in projects.
    struct SampleZoneCfg {                   // one sound of the multisample
        std::string file;                    // a name in the samples folder (or a full path)
        int   root = 60;  float fine = 0.0f; // the key where it plays unchanged; cents
        float start = 0.0f, end = 0.0f;      // the part of the sound that plays, seconds; end <= start: to the end of the sound
        bool  loop = false;  float loop_start = 0.0f, loop_end = 0.0f;   // seconds; loop_end <= loop_start: to the end of the played part
        float gain = 1.0f;
        float scale = 100.0f;                // cents the pitch moves for each key away from the root (100: normal, 0: every key plays the same pitch, 50: half)
        int   lo = 0, hi = 127;              // the keys that play it
        int   vlo = 1, vhi = 127;            // the velocities that play it (velocity layers)
        bool operator==(const SampleZoneCfg& o) const { return file == o.file && root == o.root && fine == o.fine && start == o.start && end == o.end && loop == o.loop && loop_start == o.loop_start && loop_end == o.loop_end && gain == o.gain && scale == o.scale && lo == o.lo && hi == o.hi && vlo == o.vlo && vhi == o.vhi; }
    };
    static constexpr int MAX_ZONES = 128;
    struct SampleCfg {
        bool  on = false;                    // the channel plays its sounds
        bool  formant = false;               // Shift (smooth): the sound keeps its own colour (formants) when the pitch moves
        int   shift = 0;                     // 0 "Pitch": the sound is speeded up / slowed down (high keys are short). 1 "Shift (fast)" and 2 "Shift (smooth)": the pitch changes, the length stays
        float attack = 0.005f, decay = 0.3f, sustain = 1.0f, release = 0.25f;   // seconds, seconds, level, seconds (the same for every sound)
        float cutoff = 20000.0f, reso = 0.0f, fenv = 0.0f, fdec = 0.5f, penv = 0.0f, pdec = 0.1f;   // filter (Hz, 0..1, octaves, seconds) and pitch envelope (semitones, seconds)
        std::vector<SampleZoneCfg> zones;
        bool operator==(const SampleCfg& o) const { return cutoff == o.cutoff && reso == o.reso && fenv == o.fenv && fdec == o.fdec && penv == o.penv && pdec == o.pdec && on == o.on && shift == o.shift && formant == o.formant && attack == o.attack && decay == o.decay && sustain == o.sustain && release == o.release && zones == o.zones; }
    };
    struct ChannelCfg {
        SampleCfg smp;
        int   preset   = 0;        // instrument (preset index): the only copy, use cur().preset
        int   want_bank = -1, want_prog = -1;   // the instrument this channel is meant to have, as MIDI bank + program (-1: no wish).
                                                // It differs from `preset` when the soundfont lacks it (a default sounds instead); switching to
                                                // a soundfont that has it brings it back. Set when the instrument is chosen, imported or loaded.
        float volume   = 1.0f;     // 0..1
        float pan      = 0.0f;     // -1 = left, 0 = centre, +1 = right
        int   velocity = 102;      // MIDI 1-127 for this channel
        bool  sustain = false;     // sustain latched on with the button (saved in projects; the Space pedal is separate and never saved)
        bool  solo  = false;       // soloed: while any channel is, only the soloed ones are heard (not saved in projects)
        bool  muted = false;       // silent (live notes and playback still run; un-mute and it is back)
        float mod = 0.0f;          // modulation (vibrato depth) 0..1: stays where you leave it (saved in projects)
        float snd[4] = { 0, 0, 0, 0 };   // WASTE sound controllers brightness, resonance, release, attack: -1..+1, 0 = unchanged; stay where you leave them (saved in projects)
        float sfsend = 0.0f;       // trim of the soundfont's own reverb / chorus sends: -1..+1, 0 = as the soundfont says (x0 .. x2); saved in projects and presets
        float gain_db = 0.0f;      // -12..+24 dB trim of the whole channel, before its volume (the GAIN knob): for a soundfont that is recorded quiet; saved in projects
        float expression = 1.0f;   // 0..1: a second volume that multiplies the channel volume (MIDI CC 11); recorded while recording (the Expression lane), saved in projects
        bool  oneshot = false;        // one-shot keys: a key up does not end a sound that does not loop (soundboard / sound effects); saved in projects and channel presets
        float breath_bright = 0.0f;   // 0..1: how much a closed breath controller darkens the brightness (WASTE); 0 = not at all; saved in projects and channel presets
        float breath = 1.0f;       // 0..1: breath controller (MIDI CC 2), multiplies the volume; 1 = open (the default); recorded while recording (the Breath lane), saved in projects
        bool  porta = false;       // portamento (MIDI CC 65): a new note glides from the channel's last note (WASTE and the Sampler); recorded (the Portamento lane), saved in projects
        int   custom_cc[NUM_CUSTOM]     = { -1, -1, -1, -1, -1, -1, -1, -1 };   // the custom lanes (CTL_CUSTOM0 + i): the MIDI CC number of each (-1 = free) ...
        int   custom_target[NUM_CUSTOM] = { 0, 0, 0, 0, 0, 0, 0, 0 };
        bool  custom_wide[NUM_CUSTOM]   = { false, false, false, false, false, false, false, false };   // a 14 bit lane (CC 0..31 + the LSB on CC + 32): its values are 0..16383, not 0..127       // ... and what it moves (CustomTarget); saved in projects
        bool  portalegato = false; // portamento only between overlapping keys: the held note itself slides (no new attack); saved in projects and presets, no lane
        int   portatime = 64;      // the glide time as a MIDI value 0..127 (MIDI CC 5): 10 ms .. 3 s (porta_seconds); recorded (the Porta time lane), saved in projects
        int   bend_range = 2;      // pitch bend range in semitones, 1..12 (saved in projects)
        int   tune = 0;            // cents, -100..+100: fine tuning of the whole channel (also while a note rings)
        int   transpose = 0;       // semitones, -24..+24: shifts what you hear, the stored notes stay as played (ignored for drum kits)
        std::string name;          // the channel's own name (empty = "Channel N"); saved in projects, written to / read from MIDI track names
    };
    ChannelCfg ch[NUM_CHANNELS];
    ChannelCfg& cur() { return ch[channel]; }   // the selected channel's settings

    Track tracks[NUM_CHANNELS];                // recorded notes per channel (GUI thread only)
    bool recording = false;

    struct Held { int note; int channel; int rec_index = -1; int key = -1; };   // key: the pitch really sounding (note + transpose, -1 = none)
    std::unordered_map<int, Held> held;        // id (scancode / MOUSE_ID) -> note + channel

    // ---- editing: undo / redo, selection, clipboard, start position ----
    struct Snapshot { int channel; std::vector<NoteEvent> notes; };   // one channel's notes as they were before an edit
    std::deque<Snapshot> undo_stack, redo_stack;
    std::vector<NoteEvent> clipboard;          // copied notes; start times are relative to the earliest one
    int64_t clip_origin = 0, clip_span = 0;    // where the copied notes were (earliest start) and how long they stretch
    int     clip_lo = 0, clip_hi = 0;          // lowest and highest copied pitch
    // Loop region: the transport jumps from loop_end back to loop_start while loop_on (saved in the project). Ticks.
    bool    loop_on = false;
    int64_t loop_start = 0, loop_end = 0;      // loop_end <= loop_start: no region marked
    bool    has_loop() const { return loop_end > loop_start; }
    bool    loop_follow = false;               // the loop end follows the song end (set when the Loop button marks the region to the song end; any other marking clears it; saved)
    std::vector<SongMarker> markers;           // sorted by tick (saved in the project)
    int     key_root = -1;  bool key_minor = false;   // the song's key (-1 = none; saved in the project)
    void    set_marker(int64_t tick, const std::string& name);   // adds one (a marker already at that tick is renamed); keeps the list sorted
    void    set_loop(int64_t start, int64_t end, bool on);   // marks a region (at least one beat long), and turns the loop on or off
    void    set_play_speed(double s);          // practice speed 0.25..2.0 (not saved, not exported); keeps the song position while playing
    void    follow_loop_end();                 // while loop_follow: moves the loop end to the song end (notes, controller changes, audio takes); called twice a second
    void    set_loop_follow(bool on);          // the loop end follows the song end (on: the end moves there now; a region is marked first when there is none)
    void    set_loop_on(bool on);              // turning it on without a region marks the start position's bar to the song end (4 bars when that is shorter)
    int64_t song_end_tick() const;             // the end of the song: the last note, controller change or audio take (0 = empty)
    void    sync_loop();                       // ticks -> frames for the audio thread (tempo changes move them; Play / Rec call it)
    void    install_audio_hooks();             // once, before the audio starts: lets the audio thread ask for controller states after a loop jump
    uint32_t loop_wraps_seen = 0;
    void    refresh_playback_events();         // GUI thread, while recording in a loop: the takes so far become audible from the next pass
    void    handle_loop_wrap();                // GUI thread, while recording: notes still held are closed at the loop end and reopened at its start
    int64_t play_from = 0;                     // ticks: where Play / Rec start (set by clicking the piano roll ruler)
    std::vector<NoteEvent> rec_before[16];     // each channel's notes when recording began, for one undo step per channel
    int aud_note = -1, aud_ch = 0;             // the note being auditioned from the piano roll (-1 = none)
    int aud_key  = -1;                         // the pitch really sounding for it (note + transpose)

    // Controller data has its own undo (the Control tab), apart from the notes' undo (the piano roll).
    struct CtlSnapshot { int channel; std::vector<CtlEvent> lane[CTL_COUNT]; };    // one channel's lanes before an edit
    std::deque<CtlSnapshot> ctl_undo_stack, ctl_redo_stack;
    // The tempo map has its own undo (the Tempo lane of the Control tab, the Tempo points list and the BPM box): whole-map snapshots.
    std::deque<std::vector<TempoPoint>> tempo_undo_stack, tempo_redo_stack;
    void push_tempo_undo();                    // call BEFORE changing the tempo map
    void tempo_undo();
    void tempo_redo();
    void tempo_apply(const std::vector<TempoPoint>& pts);   // replace the map (stopped only)
    // The time-signature map has its own undo too (the time-signature menu): whole-map snapshots.
    std::deque<std::vector<tsig::Point>> sig_undo_stack, sig_redo_stack;
    void sig_edited(const std::vector<tsig::Point>& before);   // call AFTER an edit with the points from BEFORE it: stores an undo step when the map really changed
    void sig_undo();
    void sig_redo();
    CtlSnapshot rec_ctl_before[16];            // each channel's lanes when recording began (one undo step per channel that changes)
    std::vector<CtlEvent> rec_ctl[16][CTL_COUNT];   // what was played on the pad / pedal during this recording
    int  rec_ctl_last[16][CTL_COUNT];          // the last value recorded per lane (-1 = none yet), so repeats are not stored
    void record_ctl_locked(int c, int type, int value);   // caller holds g_mutex: store a change while recording
    bool rec_ctl_pushed[16] = {};              // this channel's controller undo step was already stored (a loop merges once per pass)
    void merge_ctl_recording(int64_t stop_tick, bool final = true);          // caller holds g_mutex: recording ended, fold the new data into the tracks
    void restore_controllers_locked();         // caller holds g_mutex: bend centred, modulation and sustain back to the channel's own
    void chase_locked(const std::vector<PlayEvent>& ev, size_t upto);   // caller holds g_mutex: states at a position in the song
    void push_ctl_undo(int c);                 // call BEFORE changing channel c's controller data
    void ctl_undo();
    void ctl_redo();

    void trim_history();
    void push_undo(int c);                     // call BEFORE changing channel c's notes
    void undo();
    void redo();
    void clear_history();
    void select_all();
    void select_none();
    void copy_selection(bool cut);
    void paste(int64_t at, int shift = 0);     // at = tick of the earliest pasted note, shift = semitones to move them
    void delete_selected();
    // Copies the selected notes `times` more times, one after the other. unit: 0 = spacing in whole bars (the selection's length
    // rounded up), 1 = in beats, 2 = exactly the selection's length. The copies are real notes, selected (green), one undo step.
    void repeat_selection(int times, int unit);
    void seek(int64_t tick);                   // move the start position (and the playhead, if playing)
    void audition_on(int note, int vel);       // piano roll: hear a note while you add or move it
    void audition_off();

    // ---- project state: unsaved changes and autosave (see project.cpp) ----
    fs::path project_path;                     // the file "Save" writes to; empty = never saved or opened
    uint64_t saved_fp = 0;                     // fingerprint of the project as last saved / loaded / started
    bool     dirty = false;                    // the project differs from saved_fp (refreshed twice a second)
    bool     ask_quit = false;                 // the window was closed with unsaved changes: the UI asks what to do
    bool     quit_now = false;                 // the UI says the program may exit
    fs::path recover_file;                     // an autosave found at startup, waiting for Recover / Discard
    std::string missing_font;                  // load_project: the soundfont the project asked for is not installed (its name)
    std::string lost_font;                     // the open project's file still names a soundfont that is not installed (until saved)
    std::string status = "Ready";
    std::string preset_name;                   // name of the selected channel's instrument
    std::vector<std::string> preset_names;     // "000  Name" for every preset of the loaded font
    std::vector<int> preset_bank;              // the bank of every preset (128 = drum kit)
    std::vector<int> preset_prog;              // the program number of every preset (-1: not found in the bank/program table)
    int  resolve_instrument(int bank, int prog, bool* exact = nullptr) const;   // preset of the loaded soundfont for a wanted (bank, program), -1 = none
    void remember_instrument(int c);           // the channel's wanted instrument := what it plays now
    // Channels whose wanted instrument the loaded soundfont does not have exactly (a default or the nearest one sounds instead).
    struct InstrMiss {
        int  channel;  int bank, prog;         // the channel and the instrument it is meant to have
        bool substituted;                      // the nearest one sounds (other bank / other kit); otherwise the default piano
        int  to_bank = -1, to_prog = -1;       // ... which one, for a font checked before it is loaded
        std::string want_name{}, to_name{};    // names for the dialog (want_name from the loaded font when it has the instrument)
    };
    std::vector<InstrMiss> font_missing;
    // Before a soundfont is loaded: which wished instruments would it lack? Reads only the preset list of the file (fast, no samples).
    std::vector<InstrMiss> missing_in_font(const fs::path& file);
    int  font_ask = -1;                        // a soundfont change waits for the "Instruments missing" box (-1 = none)
    std::vector<InstrMiss> font_ask_list;
    // sample instruments (the GUI thread)
    struct SampleRt { std::shared_ptr<const smp::Data> data;  std::string loaded, err;  int rate = 0; };   // the decoded sound of a zone (at rate)
    std::vector<SampleRt> samp_rt[AUDIO_CHANNELS];
    const SampleRt* zone_rt(int c, int i) const { return i >= 0 && i < (int)samp_rt[c].size() ? &samp_rt[c][(size_t)i] : nullptr; }
    double zone_seconds(int c, int i) const { const SampleRt* r = zone_rt(c, i);  return r && r->data && r->rate > 0 ? (double)r->data->frames() / r->rate : 0.0; }
    std::shared_ptr<smp::Patch> build_sample_patch(int c);   // decodes the files that changed and makes the patch (also while the sampler is off)
    std::string import_sf2(int c, const std::string& path, int index, int* kept = nullptr, int* found = nullptr);   // preset `index` of a .sf2 file becomes the sampler of the channel (its samples are written as .wav files into the samples folder); empty: done, else the reason
    std::string export_sample_sf2(int c, const std::string& path);   // the sampler of the channel as a SoundFont file (empty: done, else the reason); streams the data, no big copy
    void apply_sample(int c);                  // decodes the files that changed, makes the patch and hands it to the audio (nothing plays it while on is off or no file can be read)
    void apply_samples();                      // all 16
    void reload_sample_data();                 // forget the decoded sounds and read them again (the storage setting changed)
    std::string add_sample_zone(int c, const std::string& file, int* index = nullptr, bool trim = false);   // trim: the silence at both ends of a recording is cut off (start / end points)   // adds the file as a new sound with fitting defaults (volume, pitch guess), spreads the key ranges, turns the sampler on; "" or why not
    void remove_sample_zone(int c, int i);
    void copy_sampler(int from, int to, bool move);   // the whole sampler of a channel (all sounds and settings) goes to another channel, replacing what that had; move: the first channel is left without one. The decoded sounds are shared, nothing is read again.
    void spread_sample_zones(int c);           // key ranges: each sound answers the keys nearest to its root key, the first down to the lowest key, the last up to the highest
    static std::string sample_path(const std::string& file);        // a name in the samples folder -> its full path
    std::string sample_label(int c) const;     // the first sound's name without extension, "+ n" for more
    void scan_missing_instruments();           // refills font_missing from the wishes of the 16 channels
    bool is_drum_preset(int p) const { return p >= 0 && p < (int)preset_bank.size() && preset_bank[p] == 128; }
    bool is_drum_channel(int c) const { return is_drum_preset(ch[c].preset); }

    // The keys an instrument provides, with a label for each: the soundfont's own sample name if it has one, else the
    // General MIDI drum name (keys 35..81), else "Note 1", "Note 2" ... in key order. Cached per preset.
    struct KeyInfo { bool any = false;  int lo = 127, hi = 0, count = 0;  bool avail[128] = {};  std::string label[128]; };
    const KeyInfo& key_info(int preset);
    std::map<int, KeyInfo> key_cache;          // key_info() results; cleared when a soundfont is loaded

    // ---- recording ----
    void close_note(const Held& h);            // caller must hold g_mutex: gives a recorded note its length
    void start_recording();
    void stop_transport();
    void start_playback();                     // from the start position, or from where Pause stopped it
    void pause_transport();                    // playing: stop sound and clock here; Play carries on from this point (the start position stays)
    bool paused() const { return paused_tick >= 0; }
    int64_t paused_tick = -1;                  // ticks: where Pause stopped the song (< 0: not paused)
    void toggle_play();                        // Play / Pause (the pad and the button)
    void stop_button();                        // Stop: from playing, paused or recording back to the start position
    void poll_transport();                     // call every frame: stops the transport when playback ends
    std::vector<PlayEvent> build_events();     // no lock needed: only reads the tracks and the tempo map

    // ---- channel settings ----
    void apply_pan_locked(int c);              // caller must hold g_mutex
    void apply_channels_locked();              // same: after a soundfont load or tsf_reset, all channel state is gone
    void set_channel_volume(float v);          // selected channel
    void set_channel_pan(float p);
    void set_volume(int c, float v);           // any channel (the Mixer): same as set_channel_volume, but for channel c
    void set_pan(int c, float p);
    void set_expression(int c, float e);       // any channel, 0..1
    void set_breath_bright(int c, float a);    // 0..1
    void set_oneshot(int c, bool on);          // one-shot keys
    void set_breath(int c, float b);           // any channel, 0..1 (CC 2)
    void set_porta(int c, bool on);            // any channel: portamento on / off (CC 65)
    void set_custom_assign(int c, int i, int cc, int target);   // custom lane i of a channel: its CC number (-1 = free) and target; a changed target puts the old one back to normal
    void restore_custom_target_locked(int c, int t);   // a custom lane's target is as the channel's own knob says again (g_mutex held)
    bool set_custom_wide(int c, int i, bool wide);   // a lane 14 bit or not: only while the lane has no data (its values would change meaning) and its CC is 0..31 (false = refused)
    void set_custom(int c, int i, int value);   // custom lane i: a value 0..127 now (a MIDI controller): applied, and recorded while recording
    int  custom_lane_of_cc(int c, int cc) const;   // the custom lane of the channel that has this CC number, -1 = none
    void set_portalegato(int c, bool on);      // any channel: legato portamento on / off
    void set_portatime(int c, int v);          // any channel: the glide time as a MIDI value 0..127 (CC 5)
    void set_gain_db(int c, float db);         // any channel, -12..+24 dB
    void set_bend(int c, float b);             // any channel (the Mixer): same as set_channel_bend ...
    void set_mod(int c, float m);
    void set_sfsend(int c, float x);              // -1..+1
    void set_snd(int c, int k, float x);       // a sound controller (SND_*, see audio.h) of any channel: live, and recorded while recording
    void set_sustain(int c, bool on);
    void set_bend_range(int c, int semitones);
    void set_tune(int c, int cents);
    void set_transpose(int c, int semitones);
    void set_mono(int c, bool m);
    void set_channel_muted(bool m);              // selected channel
    void set_sostenuto(bool down);               // MIDI CC 66, for the selected channel
    void set_soft(bool down)  { soft_down = down; }   // MIDI CC 67
    void pedal(bool down);                       // Space: sustain pedal for the selected channel (released with the key)
    void set_channel_sustain(bool on);           // selected channel: latch sustain on / off with the button
    bool sustain_active(int c) const { return ch[c].sustain || (pedal_down && pedal_ch == c); }
    void apply_sustain_locked(int c);            // caller holds g_mutex
    void set_muted(int c, bool m);               // any channel
    void clear_mutes();                          // every channel unmuted at once
    void clear_solos();                          // every channel's solo off at once
    void set_solo(int c, bool on);               // any channel
    void set_channel_bend(float b);              // selected channel, -1..+1 (live only; the pad springs it back to 0)
    void set_channel_mod(float m);               // selected channel, 0..1
    void set_channel_bend_range(int semitones);  // selected channel, 1..12
    void set_channel_tune(int cents);            // selected channel, -100..+100
    void set_channel_transpose(int semitones);   // selected channel, -24..+24
    void update_transpose(int c);                // copies the channel's transpose to the audio thread (0 for a drum kit)
    int  sound_key(int c, int note) const;       // the pitch that really sounds for a stored/played note (-1 = out of range)
    void set_mono(bool m);
    void select_channel(int c);

    // ---- instruments and soundfonts ----
    void on_font_loaded(bool presets_done = false);   // after switch_soundfont() succeeded: set the instruments, refresh names
    void font_swapped_locked();                // g_mutex held, new soundfont in place: every channel's instrument (switch_soundfont's under_lock)
    void rebuild_preset_names();
    void refresh_preset_name();
    void select_preset(int index);             // one entry point for the dropdown and the Left/Right keys
    void change_preset(int delta);
    void change_soundfont(int delta);
    void select_soundfont(int next);
    void request_soundfont(int next, bool confirmed = false);   // asks for a load (unless wished instruments would be lost: then the box asks first, `confirmed` skips that): the main loop shows "Loading ..." first, then calls select_soundfont
    fs::path pending_project;                  // set with pending_font: a project to open once its soundfont "Loading ..." box was drawn
    int  pending_font = -1;                    // soundfont waiting for the "Loading ..." box to be drawn (-1 = none)
    bool pending_font_shown = false;           // the UI drew that box at least once

    // ---- notes ----
    void start_note(int id, int note, int vel = -1, int ch = -1);   // ch: the channel to sound on (-1 = the selected one)
    void pad_press(int idx, bool down);        // a performance pad (0..8): a drum note while held, or an action on press
    void pad_next_bank();
    int  pad_channel_now() const;              // where pad notes sound now (see PadSet::channel)
    void run_action(int action);               // PadAction: Play / Record / Metronome / Mark loop / ...
    void mark_loop();                          // Mark loop button: start, then end (loop starts), then clear
    int  loop_mark_state() const { return has_loop() ? 2 : loop_mark_start >= 0 ? 1 : 0; }   // 0 = press marks the start, 1 = press marks the end, 2 = press clears
    int64_t loop_mark_start = -1;              // the first mark, waiting for the second
    void note_on(int scancode, int semitone, int vel = -1);
    void note_off(int scancode);
    void all_notes_off();
    void release_held_notes();                 // window lost focus: let go of what the player holds, leave playback alone
    void channel_notes_off(int c);
    void panic();
    void release_keyboard_notes();             // end every note held from the computer keyboard

    // ---- global ----
    void change_octave(int delta);
    void apply_volume();
    void change_master_db(int steps);          // - / = keys: 1 dB per step
    void toggle_mute();
    void set_bpm(double bpm);                  // starting tempo; only while the transport is stopped
    void set_tempo_live(double bpm);           // while the song plays (not recording): a tempo change from the next beat on; the playhead does not move
    void set_tempo_at(int64_t tick, double bpm);   // tempo change inside the song (tick 0 = the starting tempo)
    void remove_tempo_at(int64_t tick);
};
