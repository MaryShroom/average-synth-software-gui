// Equalizer presets: plain text files in <config dir>/eq/ (~/.config/average-synth-software/eq/), one file per preset, named <name>.eq.
// The same text is what Export writes and Import reads, so presets can be shared by hand. Header-only; no ImGui, so it can be tested on its own.
//
//   # Average Synth Software equalizer preset
//   eqpreset 1
//   band 1 type=lowshelf freq=100 gain=3 q=0.71
//   band 2 type=peak freq=250 gain=0 q=1
//   ...                                       (3 to 8 bands; types: peak lowshelf highshelf lowcut highcut)
//
// The preset holds the bands only: whether the equalizer is on is not part of it.
// Types: peak lowshelf highshelf lowcut highcut (12 dB) notch bandpass allpass lowcut24 highcut24 (24 dB). A type this version does not know
// leaves that band a peak. The built-in presets (builtins()) live here too.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "fx.h"
#include "prefs.h"

namespace eqp {

namespace fs = std::filesystem;
inline const char* EXT = ".eq";

inline fs::path dir() { return prefs_config_dir() / "eq"; }

inline const char* type_key(int t) {
    static const char* k[fx::EQ_TYPE_COUNT] = { "peak", "lowshelf", "highshelf", "lowcut", "highcut", "notch", "bandpass", "allpass", "lowcut24", "highcut24" };
    return k[std::clamp(t, 0, (int)fx::EQ_TYPE_COUNT - 1)];
}

// A preset name that is safe as a file name: no slashes or other path characters, no control characters, no leading dot or space,
// at most 48 bytes (never cut inside a UTF-8 character), and without a trailing ".eq". Empty = not usable.
inline std::string clean_name(const std::string& in) {
    std::string t;
    for (unsigned char c : in) {
        if (c < 32 || c == 127 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') t += ' ';
        else t += (char)c;
    }
    auto trim = [&]() {
        size_t a = t.find_first_not_of(" .");
        size_t b = t.find_last_not_of(' ');
        t = a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
    };
    trim();
    if (t.size() > 3 && t.compare(t.size() - 3, 3, EXT) == 0) { t.resize(t.size() - 3);  trim(); }
    if (t.size() > 48) { size_t n = 48; while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) --n; t.resize(n);  trim(); }
    return t;
}

inline std::string to_text(const fx::EqParams& p) {
    std::string s = "# Average Synth Software equalizer preset\neqpreset 1\n";
    char line[128];
    for (int i = 0; i < p.bands; ++i) {
        const fx::EqBand& b = p.b[i];
        std::snprintf(line, sizeof line, "band %d type=%s freq=%.2f gain=%.2f q=%.3f\n", i + 1, type_key(b.type), b.freq, fx::eq_type_has_gain(b.type) ? b.gain : 0.0f, b.q);
        s += line;
    }
    return s;
}

// Reads a preset. false (and msg) when the text is not one. Values are clamped to what the equalizer allows; `on` is left alone.
inline bool parse(const std::string& text, fx::EqParams& out, std::string& msg) {
    std::istringstream in(text);
    std::string line;
    bool header = false;
    fx::EqParams p;  p.on = out.on;
    int highest = 0;
    bool seen[fx::EQ_MAX_BANDS] = {};
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ls(line);
        std::string key;
        if (!(ls >> key) || key[0] == '#') continue;
        if (key == "eqpreset") {
            int v = 0;
            if (!(ls >> v) || v < 1) { msg = "Not an equalizer preset";  return false; }
            if (v > 1) { msg = "This preset was made by a newer version of the program";  return false; }
            header = true;
        } else if (key == "band" && header) {
            int idx = 0;
            if (!(ls >> idx) || idx < 1 || idx > fx::EQ_MAX_BANDS) continue;
            fx::EqBand b = fx::EqParams::default_band(idx - 1);
            std::string kv;
            while (ls >> kv) {
                const size_t eq = kv.find('=');
                if (eq == std::string::npos) continue;
                const std::string k = kv.substr(0, eq), v = kv.substr(eq + 1);
                if (k == "type") { for (int t = 0; t < fx::EQ_TYPE_COUNT; ++t) if (v == type_key(t)) b.type = t; }
                else {
                    char* endp = nullptr;
                    const double d = std::strtod(v.c_str(), &endp);
                    if (endp == v.c_str() || !(d == d)) continue;              // not a number
                    if (k == "freq") b.freq = (float)d;  else if (k == "gain") b.gain = (float)d;  else if (k == "q") b.q = (float)d;
                }
            }
            if (!fx::eq_type_has_gain(b.type)) b.gain = 0.0f;
            p.b[idx - 1] = b;  seen[idx - 1] = true;  highest = std::max(highest, idx);
        }
    }
    if (!header) { msg = "Not an equalizer preset";  return false; }
    if (highest == 0) { msg = "The preset has no bands";  return false; }
    p.bands = std::max(highest, (int)fx::EQ_MIN_BANDS);
    for (int i = 0; i < p.bands; ++i) if (!seen[i]) p.b[i] = fx::EqParams::default_band(i);   // a gap stays flat
    p.clamp();
    out = p;
    return true;
}

inline bool write_file(const fs::path& path, const fx::EqParams& p, std::string& msg) {
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    fs::path tmp = path;  tmp += ".part";                                        // write aside, then rename: no half-written files
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) { msg = "Can't write " + path.filename().string();  return false; }
        f << to_text(p);
        f.flush();
        if (!f) { msg = "Can't write " + path.filename().string();  fs::remove(tmp, ec);  return false; }
    }
    fs::rename(tmp, path, ec);
    if (ec) { fs::remove(tmp, ec);  msg = "Can't write " + path.filename().string();  return false; }
    return true;
}

inline bool read_file(const fs::path& path, fx::EqParams& out, std::string& msg) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) { msg = "Can't open " + path.filename().string();  return false; }
    if (size > 65536) { msg = path.filename().string() + " is not an equalizer preset (too big)";  return false; }
    std::ifstream f(path, std::ios::binary);
    if (!f) { msg = "Can't open " + path.filename().string();  return false; }
    std::stringstream ss;  ss << f.rdbuf();
    return parse(ss.str(), out, msg);
}

// ---- built-in presets: always there, not files; loading one copies its bands (Save keeps a changed copy as a saved preset) ----
struct Builtin { const char* name;  fx::EqParams p; };

inline const std::vector<Builtin>& builtins() {
    static const std::vector<Builtin> v = []() {
        using fx::EqBand;
        std::vector<Builtin> r;
        auto add = [&](const char* name, std::initializer_list<EqBand> bands) {
            Builtin b{ name, fx::EqParams() };
            int i = 0;
            for (const EqBand& k : bands) if (i < fx::EQ_MAX_BANDS) b.p.b[i++] = k;
            b.p.bands = std::max(i, (int)fx::EQ_MIN_BANDS);
            b.p.on = false;  b.p.clamp();
            r.push_back(b);
        };
        const EqBand F0 = fx::EqParams::default_band(0), F1 = fx::EqParams::default_band(1), F2 = fx::EqParams::default_band(2),
                     F3 = fx::EqParams::default_band(3), F4 = fx::EqParams::default_band(4);
        add("Flat",              { F0, F1, F2, F3, F4 });
        add("Bass boost",        { { fx::EQ_LOW_SHELF, 90.0f, 6.0f, 0.71f }, { fx::EQ_PEAK, 200.0f, 2.0f, 1.0f }, F2, F3, F4 });
        add("Treble boost",      { F0, F1, F2, { fx::EQ_PEAK, 4500.0f, 2.0f, 1.0f }, { fx::EQ_HIGH_SHELF, 8000.0f, 5.0f, 0.71f } });
        add("Warm",              { { fx::EQ_LOW_SHELF, 120.0f, 3.0f, 0.71f }, F1, F2, { fx::EQ_PEAK, 3500.0f, -2.0f, 0.8f }, { fx::EQ_HIGH_SHELF, 9000.0f, -3.0f, 0.71f } });
        add("Bright and clear",  { { fx::EQ_LOW_CUT, 60.0f, 0.0f, 0.71f }, { fx::EQ_PEAK, 300.0f, -2.0f, 1.0f }, F2, { fx::EQ_PEAK, 5000.0f, 2.5f, 0.9f }, { fx::EQ_HIGH_SHELF, 10000.0f, 3.0f, 0.71f } });
        add("Less mud",          { { fx::EQ_LOW_CUT, 40.0f, 0.0f, 0.71f }, { fx::EQ_PEAK, 250.0f, -3.5f, 1.2f }, F2, F3, F4 });
        add("Vocal presence",    { { fx::EQ_LOW_CUT_24, 100.0f, 0.0f, 0.71f }, { fx::EQ_PEAK, 250.0f, -2.0f, 1.0f }, { fx::EQ_PEAK, 3000.0f, 3.0f, 1.0f }, F3, { fx::EQ_HIGH_SHELF, 10000.0f, 2.0f, 0.71f } });
        add("Loudness (smile)",  { { fx::EQ_LOW_SHELF, 80.0f, 5.0f, 0.71f }, { fx::EQ_PEAK, 500.0f, -2.0f, 0.8f }, F2, { fx::EQ_PEAK, 3500.0f, 1.0f, 1.0f }, { fx::EQ_HIGH_SHELF, 10000.0f, 4.0f, 0.71f } });
        add("Small speakers",    { { fx::EQ_LOW_CUT_24, 150.0f, 0.0f, 0.71f }, F1, { fx::EQ_PEAK, 2500.0f, 3.0f, 1.0f }, F3, F4 });
        add("Telephone",         { { fx::EQ_LOW_CUT_24, 400.0f, 0.0f, 0.71f }, { fx::EQ_HIGH_CUT_24, 3400.0f, 0.0f, 0.71f }, { fx::EQ_PEAK, 1500.0f, 4.0f, 1.5f } });
        add("Muffled (behind a wall)", { { fx::EQ_HIGH_CUT_24, 2500.0f, 0.0f, 0.71f }, { fx::EQ_LOW_SHELF, 150.0f, 2.0f, 0.71f }, F2 });
        add("Hum remover 50 Hz", { { fx::EQ_NOTCH, 50.0f, 0.0f, 10.0f }, { fx::EQ_NOTCH, 100.0f, 0.0f, 10.0f }, { fx::EQ_NOTCH, 150.0f, 0.0f, 10.0f } });
        add("Hum remover 60 Hz", { { fx::EQ_NOTCH, 60.0f, 0.0f, 10.0f }, { fx::EQ_NOTCH, 120.0f, 0.0f, 10.0f }, { fx::EQ_NOTCH, 180.0f, 0.0f, 10.0f } });
        return r;
    }();
    return v;
}

inline fs::path file_of(const std::string& name) { return dir() / (name + EXT); }
inline bool exists(const std::string& name) { std::error_code ec;  return fs::exists(file_of(name), ec); }

// Names of the saved presets, sorted without regard to case.
inline std::vector<std::string> list() {
    std::vector<std::string> v;
    std::error_code ec;
    for (fs::directory_iterator it(dir(), ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || it->path().extension() != EXT) continue;
        v.push_back(it->path().stem().string());
    }
    std::sort(v.begin(), v.end(), [](const std::string& a, const std::string& b) {
        std::string x = a, y = b;
        for (char& c : x) c = (char)std::tolower((unsigned char)c);
        for (char& c : y) c = (char)std::tolower((unsigned char)c);
        return x != y ? x < y : a < b;
    });
    return v;
}

inline bool save(const std::string& name, const fx::EqParams& p, std::string& msg) {
    if (name.empty()) { msg = "Type a name for the preset";  return false; }
    return write_file(file_of(name), p, msg);
}
inline bool load(const std::string& name, fx::EqParams& out, std::string& msg) { return read_file(file_of(name), out, msg); }
inline bool remove(const std::string& name) { std::error_code ec;  return fs::remove(file_of(name), ec); }

// A name that is not taken yet: "x", then "x (2)", "x (3)" ...
inline std::string free_name(const std::string& base) {
    if (!exists(base)) return base;
    for (int i = 2; i < 1000; ++i) { const std::string n = base + " (" + std::to_string(i) + ")";  if (!exists(n)) return n; }
    return base;
}

}  // namespace eqp
