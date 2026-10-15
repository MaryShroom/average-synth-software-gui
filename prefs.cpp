#include "prefs.h"

#include "audio.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>

Prefs g_prefs;
static int g_latency_auto = 20;       // what audio_open() measured, to tell "left alone" from "set by the user"

static fs::path prefs_path() {
    fs::path base;
    if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x) base = x;
    else if (const char* h = std::getenv("HOME"); h && *h)       base = fs::path(h) / ".config";
    else                                                         base = ".";
    return base / "average-synth-software" / "settings.conf";
}

void prefs_load() {
    std::ifstream f(prefs_path());
    if (!f) return;                                                  // first run: defaults
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        std::string key;
        if (!(in >> key) || key[0] == '#') continue;
        double v = 0;
        if (!(in >> v)) continue;                                    // no number: ignore the line
        if      (key == "snap")       g_prefs.snap_idx   = std::clamp((int)v, 0, 4);    // 5 entries in the Snap list
        else if (key == "zoom")       g_prefs.zoom       = std::clamp((float)v, 20.0f, 300.0f);
        else if (key == "ghost")      g_prefs.ghost      = v != 0;
        else if (key == "pencil")     g_prefs.pencil     = v != 0;
        else if (key == "volume")     g_prefs.volume     = std::clamp((float)v, 0.0f, 1.0f);
        else if (key == "metro_vol")  g_prefs.metro_vol  = std::clamp((float)v, 0.0f, 1.0f);
        else if (key == "metronome")  g_prefs.metronome  = v != 0;
        else if (key == "latency_ms") g_prefs.latency_ms = std::clamp((int)v, -1, 250);
        else if (key == "keys")       g_prefs.keys       = v != 0;
        else if (key == "mid_font")   g_prefs.copy_font  = v != 0;
        // unknown keys are skipped, so a newer file still loads in an older build
    }
}

void prefs_apply(Synth& s) {
    g_latency_auto = g_latency_ms.load();                            // measured by audio_open()
    if (g_prefs.latency_ms >= 0) g_latency_ms = g_prefs.latency_ms;
    s.volume        = g_prefs.volume;
    g_metro_vol     = g_prefs.metro_vol;
    g_metronome     = g_prefs.metronome;
    s.keys_enabled  = g_prefs.keys;
}

void prefs_save(const Synth& s) {
    const fs::path path = prefs_path();
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    fs::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        if (!f) return;                                              // best effort: a lost preference is no reason to complain
        const int lat = g_latency_ms.load();
        f << std::setprecision(6);
        f << "# Average Synth Software preferences (one 'name value' per line; 1 = on, 0 = off)\n";
        f << "volume "     << s.volume << "\n";
        f << "metro_vol "  << g_metro_vol.load() << "\n";
        f << "metronome "  << (g_metronome.load() ? 1 : 0) << "\n";
        f << "latency_ms " << (lat == g_latency_auto ? -1 : lat) << "\n";   // -1: not changed, keep measuring
        f << "keys "       << (s.keys_enabled ? 1 : 0) << "\n";
        f << "snap "       << g_prefs.snap_idx << "\n";
        f << "zoom "       << g_prefs.zoom << "\n";
        f << "ghost "      << (g_prefs.ghost ? 1 : 0) << "\n";
        f << "pencil "     << (g_prefs.pencil ? 1 : 0) << "\n";
        f << "mid_font "   << (g_prefs.copy_font ? 1 : 0) << "\n";
        if (!f) return;
    }
    fs::rename(tmp, path, ec);
}
