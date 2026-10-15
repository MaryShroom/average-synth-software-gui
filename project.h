// Saving and loading: .asproj project files (plain text) and .mid export. Files live in ~/AverageSynthSoftware/.
#pragma once

#include <string>
#include <vector>
#include "synth.h"

fs::path project_dir();                                    // default folder for the dialogs
bool save_project(Synth& s, const fs::path& path, std::string& msg);   // adds .asproj if missing
bool load_project(Synth& s, const fs::path& path, std::string& msg);
bool export_midi (Synth& s, const fs::path& path, std::string& msg, bool copy_font = false);   // adds .mid if missing;
                                                                                               // copy_font: put the soundfont file beside it
