// Pad presets: the pad layout of the three banks (notes, actions and samples with their modes) saved as a file in
// ~/AverageSynthSoftware/pads/<name>.pads, to switch between layouts. Importing a package saves its pads here too.
// A sample inside the samples folder is written as "samples/<file>", so a preset works on any computer that has the file there.
// Header-only, no ImGui (tested on its own).
#pragma once

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "padsio.h"
#include "samplefolder.h"

namespace padpreset {

namespace fs = std::filesystem;

inline const char* EXT = ".pads";
inline const char* HEAD = "Average Synth Software pads 1";

inline fs::path dir() {
    const char* h = std::getenv("HOME");
    if (!h || !*h) return fs::path();
    return fs::path(h) / "AverageSynthSoftware" / "pads";
}

inline std::string clean_name(std::string n) {
    for (char& c : n) if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' || (unsigned char)c < 32) c = '_';
    while (!n.empty() && (n.front() == ' ' || n.front() == '.')) n.erase(n.begin());
    while (!n.empty() && (n.back() == ' ' || n.back() == '.')) n.pop_back();
    if (n.size() > 80) n.resize(80);
    return n;
}

inline std::string to_text(const PadSet& ps) {
    std::ostringstream os;
    os << HEAD << "\n";
    const fs::path sd = smpdir::dir();
    padsio::write(os, ps, [&](const std::string& path) {
        if (!path.empty() && !sd.empty() && smpdir::inside(path)) return "samples/" + fs::path(path).filename().string();
        return path;
    });
    return os.str();
}

// Names of the presets (without the extension), sorted.
inline std::vector<std::string> list() {
    std::vector<std::string> out;
    std::error_code ec;
    const fs::path d = dir();
    if (d.empty() || !fs::is_directory(d, ec)) return out;
    for (const auto& e : fs::directory_iterator(d, ec))
        if (e.is_regular_file(ec) && e.path().extension() == EXT) out.push_back(e.path().stem().string());
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return std::tolower((unsigned char)x) < std::tolower((unsigned char)y); }); });
    return out;
}

inline bool write_text(const std::string& name, const std::string& text, std::string& err) {
    const fs::path d = dir();
    if (d.empty()) { err = "No home folder for the pads folder";  return false; }
    std::error_code ec;
    fs::create_directories(d, ec);
    const fs::path f = d / (name + EXT);
    fs::path tmp = f;  tmp += ".part";
    { std::ofstream o(tmp, std::ios::binary | std::ios::trunc);  o << text;  o.flush();  if (!o) { fs::remove(tmp, ec);  err = "Can't write " + f.filename().string();  return false; } }
    fs::rename(tmp, f, ec);
    if (ec) { fs::remove(tmp, ec);  err = "Can't write " + f.filename().string();  return false; }
    return true;
}

// Saves under `name` (replaces a preset of that name).
inline bool save(const std::string& name_in, const PadSet& ps, std::string& err) {
    const std::string name = clean_name(name_in);
    if (name.empty()) { err = "Type a name for the preset";  return false; }
    return write_text(name, to_text(ps), err);
}

// For an imported package: saves under `base`, unless a preset of that name has exactly these pads (nothing to do), else under a free name.
// Returns the name it holds now (empty: could not save).
inline std::string save_unique(const std::string& base_in, const PadSet& ps) {
    std::string base = clean_name(base_in);
    if (base.empty()) base = "package";
    const std::string text = to_text(ps);
    std::string err;
    for (int n = 1; n < 1000; ++n) {
        const std::string name = n == 1 ? base : base + " (" + std::to_string(n) + ")";
        std::ifstream in(dir() / (name + EXT), std::ios::binary);
        if (!in) return write_text(name, text, err) ? name : std::string();
        const std::string have((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (have == text) return name;
    }
    return std::string();
}

// Reads preset text. `missing` counts sample files that are not there.
inline bool parse(std::istream& in, const std::string& label, PadSet& out, int& missing, std::string& err) {
    std::string line;
    if (!std::getline(in, line) || line.rfind("Average Synth Software pads", 0) != 0) { err = label + " is not a pads preset";  return false; }
    PadSet ps;
    const fs::path sd = smpdir::dir();
    while (std::getline(in, line)) { std::istringstream ls(line);  std::string key;  if (ls >> key) padsio::read_line(key, ls, ps); }
    missing = 0;
    for (int b = 0; b < PAD_BANKS; ++b)
        for (int i = 0; i < PAD_COUNT; ++i) {
            Pad& p = ps.pad[b][i];
            if (p.type != PAD_SAMPLE) continue;
            if (p.path.rfind("samples/", 0) == 0 && !sd.empty()) p.path = (sd / p.path.substr(8)).string();
            std::error_code ec;
            if (p.path.empty() || !fs::is_regular_file(p.path, ec)) ++missing;
        }
    out = ps;
    return true;
}

inline bool load(const std::string& name, PadSet& out, int& missing, std::string& err) {
    std::ifstream in(dir() / (name + EXT), std::ios::binary);
    if (!in) { err = "Can't read the preset " + name;  return false; }
    return parse(in, name, out, missing, err);
}

// A preset file from anywhere (a .pads someone sent): checked, then kept in the pads folder under its file name (or a free one).
// Returns the name it holds now (empty and err when it is not a pads file).
inline std::string import_file(const fs::path& file, PadSet& out, int& missing, std::string& err) {
    std::ifstream in(file, std::ios::binary);
    if (!in) { err = "Can't read " + file.filename().string();  return std::string(); }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::istringstream is(text);
    if (!parse(is, file.filename().string(), out, missing, err)) return std::string();
    std::string base = clean_name(file.stem().string());
    if (base.empty()) base = "preset";
    for (int n = 1; n < 1000; ++n) {
        const std::string name = n == 1 ? base : base + " (" + std::to_string(n) + ")";
        std::ifstream have(dir() / (name + EXT), std::ios::binary);
        if (!have) return write_text(name, text, err) ? name : std::string();
        const std::string old((std::istreambuf_iterator<char>(have)), std::istreambuf_iterator<char>());
        if (old == text) return name;                                                   // already have exactly this one
    }
    err = "Too many presets with that name";
    return std::string();
}

// Writes a preset (or `text`) to any file.
inline bool write_file(const fs::path& file, const std::string& text, std::string& err) {
    std::error_code ec;
    fs::path tmp = file;  tmp += ".part";
    { std::ofstream o(tmp, std::ios::binary | std::ios::trunc);  o << text;  o.flush();  if (!o) { fs::remove(tmp, ec);  err = "Can't write " + file.filename().string();  return false; } }
    fs::rename(tmp, file, ec);
    if (ec) { fs::remove(tmp, ec);  err = "Can't write " + file.filename().string();  return false; }
    return true;
}

// The text of a saved preset (for exporting it as a file).
inline bool read_text(const std::string& name, std::string& text) {
    std::ifstream in(dir() / (name + EXT), std::ios::binary);
    if (!in) return false;
    text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return true;
}

// Renames a preset (false and err when the new name is empty or taken).
inline bool rename(const std::string& from, const std::string& to_in, std::string& err) {
    const std::string to = clean_name(to_in);
    if (to.empty()) { err = "Type a name for the preset";  return false; }
    if (to == from) return true;
    std::error_code ec;
    if (fs::exists(dir() / (to + EXT), ec)) { err = "There already is a preset called " + to;  return false; }
    fs::rename(dir() / (from + EXT), dir() / (to + EXT), ec);
    if (ec) { err = "Can't rename " + from;  return false; }
    return true;
}

// What a preset holds, for its tooltip: sample pads, and how many of their files are missing.
inline bool summary(const std::string& name, int& sample_pads, int& missing) {
    PadSet ps;  std::string err;
    sample_pads = 0;
    if (!load(name, ps, missing, err)) return false;
    for (int b = 0; b < PAD_BANKS; ++b) for (int i = 0; i < PAD_COUNT; ++i) if (ps.pad[b][i].type == PAD_SAMPLE) ++sample_pads;
    return true;
}

inline bool remove(const std::string& name) {
    std::error_code ec;
    return fs::remove(dir() / (name + EXT), ec);
}

}  // namespace padpreset
