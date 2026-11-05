// Saving and loading: .asproj project files (plain text) and .mid export. Files live in ~/AverageSynthSoftware/.
#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include "synth.h"

fs::path project_dir();                                    // default folder for the dialogs
bool save_project(Synth& s, const fs::path& path, std::string& msg);   // adds .asproj if missing
std::string project_to_text(const Synth& s);                 // what a .asproj of the project as it is now would hold (nothing is saved)
bool load_project(Synth& s, const fs::path& path, std::string& msg);
// ---- unsaved changes and autosave ----
uint64_t project_fingerprint(const Synth& s);              // a hash of everything a .asproj file would contain
void     project_mark_clean(Synth& s);                     // "what is in memory now is the saved state"
void     project_tick(Synth& s, bool force = false);       // every frame: refreshes s.dirty, writes the autosave; force = check now
fs::path project_find_autosave();                          // newest leftover autosave in the project folder (empty: none)
bool     project_recover(Synth& s, const fs::path& file, std::string& msg);
void     project_autosave_discard();                       // delete the autosave this session wrote
bool     new_project(Synth& s, std::string& msg);          // empty song, default instruments, no file
// "with soundfont" on Save: puts the soundfont file beside the .asproj, on a background thread (a soundfont can be hundreds of MB).
// Start: true when a copy was started (msg = "Copying ..."); false when there is nothing to do (the file is already there, msg empty)
// or it could not start (msg says why). Poll: GUI thread, once per frame; true exactly once when the copy has finished.
bool project_copy_font_start(const Synth& s, const fs::path& project_file, std::string& msg);
bool project_copy_font_running();
bool project_copy_font_poll(std::string& msg, bool& ok);
void project_copy_font_shutdown();            // waits for a running copy to finish (call before quitting)
bool export_midi (Synth& s, const fs::path& path, std::string& msg, bool copy_font = false, int format = 1);   // adds .mid if missing;
                                                                                               // copy_font: put the soundfont file beside it; format: 1 = a tempo track and one track per channel (editors),
                                                                                               // 0 = everything in one track (the most compatible)
struct MidiImportOpts {
    bool add = false;            // false: replace the song; true: add the file to the song (tempo, time signature and the settings of channels that already have notes stay)
    int  channel = -1;           // add: -1 = every file channel onto the same channel number; 0..15 = all its notes onto that channel
    bool at_play_from = false;   // add: start the file at the play position instead of the start of the song
};
bool import_midi(Synth& s, const fs::path& path, std::string& msg, const MidiImportOpts& opt = MidiImportOpts());   // replaces the song with a .mid file, or adds it to the song (midi_import.cpp)
void project_open(Synth& s, const fs::path& path);         // load_project + remember the path + status text (what the Open button does)
int  project_font_index(const Synth& s, const fs::path& path);   // index in s.fonts of the soundfont the file needs, if it is installed
                                                                  // and not the one in use (loading it takes a moment); else -1
