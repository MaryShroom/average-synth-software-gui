// Finding .sf2 / .sf3 files on disk and choosing the one to start with
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

// The folders searched by default: system folders first, then the local "soundfonts" folder(s) (and the old "sf2" folder if it exists)
std::vector<std::string> default_soundfont_dirs();
// The folders searched now: the default ones, or the user's own list (Settings > SoundFonts)
std::vector<std::string> soundfont_dirs();

// The .sf2 / .sf3 files in these folders, in that order (sorted within a folder); duplicates removed
std::vector<fs::path> find_soundfonts(const std::vector<std::string>& dirs);
inline std::vector<fs::path> find_soundfonts() { return find_soundfonts(soundfont_dirs()); }

// Bundled fallback (TimGM6mb.sf2 next to the sources), used only when nothing else was found
fs::path find_default_soundfont();

// Startup soundfont: optional command-line argument (full path or name fragment), otherwise the first one found
std::string pick_startup_soundfont(int argc, char** argv, const std::vector<fs::path>& fonts);
