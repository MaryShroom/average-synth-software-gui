#include "soundfonts.h"
#include "prefs.h"

#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iostream>
#include <set>

static std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c){ return std::tolower(c); });
    return s;
}

// Places next to the program that can hold extra files: the source directory (via __FILE__),
// the executable's directory, then the working directory.
static std::vector<fs::path> local_bases() {
    std::vector<fs::path> bases = { fs::path(__FILE__).parent_path() };
    if (char* exe = SDL_GetBasePath()) { bases.push_back(exe); SDL_free(exe); }
    std::error_code ec;
    bases.push_back(fs::current_path(ec));
    return bases;
}

std::vector<std::string> default_soundfont_dirs() {
    std::vector<std::string> dirs = { "/usr/share/sounds/sf2", "/usr/share/soundfonts", "/usr/local/share/soundfonts" };
    if (const char* home = std::getenv("HOME")) {
        dirs.push_back((fs::path(home) / ".local/share/soundfonts").string());
        dirs.push_back((fs::path(home) / ".soundfonts").string());
    }
    for (const auto& b : local_bases()) {
        std::error_code ec;
        for (const char* name : { "soundfonts", "sf2" }) {                                  // "sf2" is the old name of the folder: still searched when it exists
            const fs::path p = b / name;
            if (std::string(name) == "sf2" && !fs::is_directory(p, ec)) continue;
            const std::string d = p.lexically_normal().string();
            if (std::find(dirs.begin(), dirs.end(), d) == dirs.end()) dirs.push_back(d);   // the working directory is often the executable's
        }
    }
    return dirs;
}

std::vector<std::string> soundfont_dirs() { return g_prefs.sf_custom ? g_prefs.sf_dirs : default_soundfont_dirs(); }

// SoundFont finder: the folders in order (system folders first, then the local "soundfonts" folder(s) where users can drop their own)
std::vector<fs::path> find_soundfonts(const std::vector<std::string>& dirs) {
    std::vector<fs::path> found;
    std::error_code ec;
    for (const auto& d : dirs) {
        if (d.empty() || !fs::is_directory(d, ec)) continue;
        std::vector<fs::path> here;
        for (const auto& e : fs::directory_iterator(d, ec)) {
            if (e.is_regular_file(ec) && (lower(e.path().extension().string()) == ".sf2" || lower(e.path().extension().string()) == ".sf3"))
                here.push_back(e.path());
        }
        std::sort(here.begin(), here.end());               // sorted per folder, so system fonts stay first
        found.insert(found.end(), here.begin(), here.end());
    }

    std::vector<fs::path> unique;
    std::set<fs::path> seen;
    std::set<std::string> seen_copies;
    for (const auto& p : found) {
        std::error_code ec2;
        fs::path real = fs::canonical(p, ec2);
        if (!ec2 && !seen.insert(real).second) continue;   // same file reached twice (symlink, two bases)

        // a copy of an already listed font (same name and size), e.g. TimGM6mb.sf2 in both places
        auto size = fs::file_size(p, ec2);
        if (!ec2 && !seen_copies.insert(lower(p.filename().string()) + ":" + std::to_string(size)).second) continue;
        unique.push_back(p);
    }
    return unique;
}

// Bundled fallback, used only when no soundfont was found anywhere: TimGM6mb.sf2 next to synth_gui.cpp
fs::path find_default_soundfont() {
    std::error_code ec;
    for (const auto& b : local_bases()) {
        fs::path p = b / "TimGM6mb.sf2";
        if (fs::is_regular_file(p, ec)) return p;
    }
    return {};
}

// Startup soundfont: optional argument (full path or name fragment), otherwise the first one found.
// No terminal prompt, the GUI dropdown is used to switch afterwards.
std::string pick_startup_soundfont(int argc, char** argv, const std::vector<fs::path>& fonts) {
    if (argc > 1) {
        std::error_code ec;
        if (fs::is_regular_file(argv[1], ec)) return argv[1];
        for (const auto& f : fonts)
            if (lower(f.filename().string()).find(lower(argv[1])) != std::string::npos)
                return f.string();
        std::cerr << "No soundfont matching '" << argv[1] << "', using the first one found.\n";
    }
    return fonts.empty() ? "" : fonts.front().string();
}
