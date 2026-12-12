// Plugin presets: your own named snapshots of a CLAP plugin's settings. Plain text files in
// <config dir>/plugin_presets/<plugin id>/<name>.plug (~/.config/average-synth-software/...), one folder per plugin, so a preset of the Limiter only shows up
// for the Limiter. A preset holds the plugin's own state (what the project saves too) and its parameter values; it works in any project and on any aux.
// Header-only, no ImGui, so it can be tested on its own.
//
//   # Average Synth Software plugin preset
//   plugpreset 1
//   plugin <plugin id>
//   state <hex of the plugin's state>          (absent when the plugin has none)
//   param <parameter id> <value>               (one per parameter)
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "clap_host.h"
#include "prefs.h"

namespace plp {

namespace fs = std::filesystem;
inline const char* EXT = ".plug";
constexpr size_t MAX_FILE = 32u * 1024u * 1024u;

// The folder of one plugin: its id with every character that is not a letter, digit, dot, dash or underscore turned into "_".
inline fs::path dir(const std::string& plugin_id) {
    std::string d;
    for (unsigned char c : plugin_id) d += (std::isalnum(c) || c == '.' || c == '-' || c == '_') ? (char)c : '_';
    if (d.empty() || d[0] == '.') d.insert(d.begin(), '_');
    if (d.size() > 120) d.resize(120);
    return prefs_config_dir() / "plugin_presets" / d;
}

// A preset name that is safe as a file name (same rules as the equalizer presets: no path characters, no leading dot or space, at most 48 bytes).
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
    if (t.size() > 5 && t.compare(t.size() - 5, 5, EXT) == 0) { t.resize(t.size() - 5);  trim(); }
    if (t.size() > 48) { size_t n = 48; while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) --n; t.resize(n);  trim(); }
    return t;
}

inline fs::path file_of(const std::string& plugin_id, const std::string& name) { return dir(plugin_id) / (name + EXT); }
inline bool exists(const std::string& plugin_id, const std::string& name) { std::error_code ec;  return fs::exists(file_of(plugin_id, name), ec); }

inline std::vector<std::string> list(const std::string& plugin_id) {
    std::vector<std::string> v;
    std::error_code ec;
    for (fs::directory_iterator it(dir(plugin_id), ec), end; !ec && it != end; it.increment(ec)) {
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

inline std::string to_text(const ClapSlotSave& s) {
    static const char* H = "0123456789abcdef";
    std::ostringstream o;
    o << "# Average Synth Software plugin preset\nplugpreset 1\nplugin " << s.id << "\n";
    if (!s.state.empty()) {
        std::string h;  h.reserve(s.state.size() * 2);
        for (uint8_t b : s.state) { h += H[b >> 4];  h += H[b & 15]; }
        o << "state " << h << "\n";
    }
    o.precision(17);
    for (const auto& p : s.params) o << "param " << p.first << " " << p.second << "\n";
    return o.str();
}

// Reads the text into `out` (its state and params; path / name are left alone). The file must be for this plugin.
inline bool from_text(const std::string& text, const std::string& plugin_id, ClapSlotSave& out, std::string& msg) {
    std::istringstream is(text);
    std::string line, id;
    bool header = false;
    std::vector<uint8_t> state;
    std::vector<std::pair<uint32_t, double>> params;
    while (std::getline(is, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ls(line);
        std::string key;  ls >> key;
        if (key == "plugpreset") { int v = 0;  ls >> v;  if (v != 1) { msg = "This preset is from a newer version";  return false; }  header = true; }
        else if (key == "plugin") { std::getline(ls >> std::ws, id); }
        else if (key == "state") {
            std::string h;  ls >> h;
            if (h.size() % 2 != 0) { msg = "The preset's state is damaged";  return false; }
            auto hv = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
            state.clear();  state.reserve(h.size() / 2);
            for (size_t i = 0; i < h.size(); i += 2) {
                const int a = hv(h[i]), b = hv(h[i + 1]);
                if (a < 0 || b < 0) { msg = "The preset's state is damaged";  return false; }
                state.push_back((uint8_t)(a * 16 + b));
            }
        }
        else if (key == "param") { unsigned long pid = 0;  double v = 0.0;  if (ls >> pid >> v && params.size() < 100000) params.push_back({ (uint32_t)pid, v }); }
    }
    if (!header) { msg = "This is not a plugin preset";  return false; }
    if (id != plugin_id) { msg = "This preset is for another plugin";  return false; }
    out.state = state;  out.params = params;
    return true;
}

inline bool save(const std::string& plugin_id, const std::string& name, const ClapSlotSave& s, std::string& msg) {
    if (name.empty()) { msg = "Type a name for the preset";  return false; }
    std::error_code ec;
    fs::create_directories(dir(plugin_id), ec);
    if (ec) { msg = "Could not make the folder " + dir(plugin_id).string();  return false; }
    const fs::path p = file_of(plugin_id, name), tmp = p.string() + ".tmp";
    { std::ofstream f(tmp, std::ios::binary);  if (!f) { msg = "Could not write " + p.string();  return false; }  f << to_text(s);  if (!f) { msg = "Could not write " + p.string();  return false; } }
    fs::rename(tmp, p, ec);
    if (ec) { msg = "Could not write " + p.string();  fs::remove(tmp, ec);  return false; }
    return true;
}

inline bool load(const std::string& plugin_id, const std::string& name, ClapSlotSave& out, std::string& msg) {
    std::error_code ec;
    const fs::path p = file_of(plugin_id, name);
    const auto sz = fs::file_size(p, ec);
    if (ec) { msg = "Could not read the preset";  return false; }
    if (sz > MAX_FILE) { msg = "The preset file is too big";  return false; }
    std::ifstream f(p, std::ios::binary);
    if (!f) { msg = "Could not read the preset";  return false; }
    std::stringstream ss;  ss << f.rdbuf();
    return from_text(ss.str(), plugin_id, out, msg);
}

inline bool remove(const std::string& plugin_id, const std::string& name) { std::error_code ec;  return fs::remove(file_of(plugin_id, name), ec); }

}  // namespace plp
