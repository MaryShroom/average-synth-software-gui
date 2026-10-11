// Finding .sf2 files on disk and choosing the one to start with
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

// System folders first, then the local "sf2" folder(s); duplicates removed
std::vector<fs::path> find_soundfonts();

// Bundled fallback (TimGM6mb.sf2 next to the sources), used only when nothing else was found
fs::path find_default_soundfont();

// Startup soundfont: optional command-line argument (full path or name fragment), otherwise the first one found
std::string pick_startup_soundfont(int argc, char** argv, const std::vector<fs::path>& fonts);
