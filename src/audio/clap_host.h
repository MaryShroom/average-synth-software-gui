// Hosting of CLAP audio effects (https://cleveraudio.org, MIT headers) as the "Plugin" aux effect type.
//
// A plugin is a shared library (.clap) found in ~/.clap, /usr/lib/clap, /usr/local/lib/clap or the folders in CLAP_PATH. One plugin instance
// lives in each aux slot (0..NUM_AUX-1). The GUI thread loads, unloads and edits; the audio thread only calls clap_slot_process(), which never
// waits (it gives up when the GUI thread is just swapping the instance). Parameter edits go through lock-free atomics.
//
// A plugin runs inside the program's own process: one that crashes takes the program with it, so plugins are only loaded when you ask
// (Scan, or a project that uses one).
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

constexpr int CLAP_MAX_SLOTS = 4;                  // = NUM_AUX (audio.h)

struct ClapPluginInfo { std::string path, id, name, vendor, description; };
struct ClapParamInfo {
    uint32_t id = 0;
    std::string name, module;
    double min = 0.0, max = 1.0, def = 0.0;
    bool stepped = false, hidden = false, readonly = false, enumerated = false;
};

class ClapFx;                                      // one plugin instance (clap_host.cpp)
struct ClapFxDeleter { void operator()(ClapFx* f) const; };
using ClapFxPtr = std::unique_ptr<ClapFx, ClapFxDeleter>;

// ---- scanning (GUI thread; it loads every .clap file briefly) ----
std::vector<ClapPluginInfo> clap_scan(std::string& note);     // the audio effects found; note = what to tell the user ("3 plugins in 2 files", errors)
// The scan the program uses runs in the background: each file is read by a helper process (so a plugin that crashes loading costs only its own file).
void clap_scan_start();                                       // begins (ignored while one runs); the list is made fresh
bool clap_scan_snapshot(std::vector<ClapPluginInfo>& out, std::string& note, int& done, int& total);   // true while running; the list so far (sorted by name), the note when done
int  clap_scan_file_main(const char* path);                   // the helper: main() calls it for --clap-scan-file <file> (prints the effects of one file, returns the exit code)
std::vector<std::string>    clap_search_paths();

// ---- the slots ----
// What a slot remembers: the plugin (path + id) and its saved state, kept even when the plugin cannot be loaded now (missing file), so saving the project
// does not lose it.
struct ClapSlotSave {
    std::string path, id, name;
    std::vector<uint8_t> state;                    // the plugin's own state (clap.state), empty = none
    std::vector<std::pair<uint32_t, double>> params;   // the parameter values (used when the plugin has no state)
    bool empty() const { return path.empty() && id.empty(); }
};
bool clap_slot_load(int k, const std::string& path, const std::string& id, double rate, std::string& err);   // GUI thread: replaces what is in the slot
void clap_slot_load_saved(int k, const ClapSlotSave& s, double rate, std::string& err);                      // project open: the plugin and its state (keeps the record when it cannot load)
void clap_slot_unload(int k);                      // GUI thread: the slot is empty again
ClapSlotSave clap_slot_save(int k);                // GUI thread: the slot as it is now (the state is asked from the plugin)
bool clap_slot_loaded(int k);
std::string clap_slot_name(int k);                 // "Vendor Name", or the saved name while the plugin is missing
std::string clap_slot_error(int k);                // why the saved plugin is not loaded ("" = fine or empty)
double clap_slot_latency_ms(int k);
bool clap_slot_has_sidechain(int k);               // GUI thread: the plugin has a second audio input (a side-chain)
std::string clap_slot_plugin_id(int k);          // the id of the plugin the slot holds (also when it cannot be loaded now), "" = none
int clap_slot_param_index(int k, uint32_t param_id);   // the place of a parameter (by its id) in clap_slot_params, -1 = none
const std::vector<ClapParamInfo>* clap_slot_params(int k);     // GUI thread (valid until the slot changes)
double clap_slot_param_get(int k, size_t index);   // the value the GUI last set / the plugin reported at load
void   clap_slot_param_set(int k, size_t index, double value); // any thread
std::string clap_slot_param_text(int k, size_t index);
std::string clap_slot_param_default_text(int k, size_t index);  // the plugin's own text for the default value         // "-6.0 dB" through the plugin's own formatting
// The plugin's own window (a floating X11 window; with SDL on Wayland the program runs on XWayland, which has X11). GUI thread.
bool clap_slot_gui_possible(int k);                // the plugin has a window of its own that can float on X11
bool clap_slot_gui_open(int k, std::string& err);
void clap_slot_gui_close(int k);
bool clap_slot_gui_is_open(int k);
bool clap_wants_fast_poll();                       // a plugin window is open: its timers / sockets want a look every ~15 ms
void clap_set_transient_x11(unsigned long window); // the program's own X11 window id (0 = none): plugin windows stay above it
void clap_poll(double rate);                       // GUI thread, every frame: plugins' callbacks, re-activation when the sample rate changed

// Audio thread. `in` and `out` are interleaved stereo; returns false (and leaves `out` alone) when the slot is empty, busy or not ready.
// bpm <= 0: no tempo known. beats: song position in quarter notes.
bool clap_slot_process(int k, const float* in, float* out, int frames, double bpm, bool playing, double beats, const float* sidechain = nullptr);   // sidechain: interleaved stereo for the plugin's second input, nullptr = silence
void clap_slot_flush(int k, int frames, double bpm);                       // audio thread: send changed parameters to a plugin that is not being fed this block
void clap_slot_reset(int k);                       // the aux went quiet: the plugin clears its tail at the next block (any thread)
int  clap_slot_tail_frames(int k);                 // how long the plugin keeps sounding after its input stops (frames at the slot's rate), capped

// ---- an own instance for the offline export (another sample rate, no GUI interplay) ----
ClapFxPtr clap_make(const ClapSlotSave& s, double rate, std::string& err);   // nullptr + err on failure
bool clap_run(ClapFx& fx, const float* in, float* out, int frames, double bpm, bool playing, double beats, const float* sidechain = nullptr);
bool clap_has_sidechain(const ClapFx& fx);
int  clap_tail_frames(ClapFx& fx);
