// Saving and loading: .asproj project files (plain text) and .mid export. Files live in ~/AverageSynthSoftware/.
#pragma once

#include <string>
#include <vector>
#include "synth.h"

fs::path project_dir();                                    // created on first use
std::vector<std::string> list_projects();                  // names without the extension, sorted
bool save_project(Synth& s, const std::string& name, std::string& msg);
bool load_project(Synth& s, const std::string& name, std::string& msg);
bool export_midi (Synth& s, const std::string& name, std::string& msg);
