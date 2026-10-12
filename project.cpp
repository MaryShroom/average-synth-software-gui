#include "project.h"

#include "audio.h"
#include "tsf.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>

static const char* EXT = ".asproj";

fs::path project_dir() {
    const char* home = std::getenv("HOME");
    fs::path dir = fs::path(home ? home : ".") / "AverageSynthSoftware";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

// File name only: letters, digits, space, - _ . ; anything else (like / ) becomes _
static std::string clean_name(const std::string& raw) {
    std::string out;
    for (char ch : raw)
        out += (std::isalnum((unsigned char)ch) || ch == '-' || ch == '_' || ch == ' ' || ch == '.') ? ch : '_';
    const size_t b = out.find_first_not_of(" .");
    if (b == std::string::npos) return "";
    out = out.substr(b);
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    return out;
}

std::vector<std::string> list_projects() {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(project_dir(), ec))
        if (e.is_regular_file(ec) && e.path().extension() == EXT) names.push_back(e.path().stem().string());
        std::sort(names.begin(), names.end());
    return names;
}

// ---------------------------------------------------------------- project file

bool save_project(Synth& s, const std::string& raw, std::string& msg) {
    const std::string name = clean_name(raw);
    if (name.empty())                 { msg = "Type a project name first"; return false; }
    if (g_transport_running.load())   { msg = "Stop playing or recording first"; return false; }

    const fs::path path = project_dir() / (name + EXT);
    const fs::path tmp  = project_dir() / (name + EXT + ".tmp");     // write aside, then rename: no half-written files
    {
        std::ofstream f(tmp);
        if (!f) { msg = "Can't write to " + tmp.string(); return false; }
        f << std::setprecision(9);
        f << "ASSPROJ 1\n";
        f << "bpm " << g_bpm.load() << "\n";
        f << "font " << (s.font_index >= 0 ? s.fonts[s.font_index].filename().string() : std::string("-")) << "\n";
        for (int c = 0; c < Synth::NUM_CHANNELS; ++c)
            f << "ch " << c << ' ' << s.ch[c].preset << ' ' << s.ch[c].volume << ' ' << s.ch[c].pan << ' '
            << s.ch[c].velocity << ' ' << (g_ch_mono[c].load() ? 1 : 0) << "\n";
        size_t total = 0;
        for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
            size_t count = 0;
            for (const NoteEvent& n : s.tracks[c].notes) if (n.length > 0) ++count;
            f << "track " << c << ' ' << count << "\n";
            for (const NoteEvent& n : s.tracks[c].notes)
                if (n.length > 0) f << n.start << ' ' << n.length << ' ' << n.note << ' ' << n.velocity << "\n";
                total += count;
        }
        f << "end\n";
        f.flush();
        if (!f) { msg = "Write failed (disk full?)"; return false; }
        msg = "Saved " + name + EXT + " (" + std::to_string(total) + " notes)";
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) { msg = "Couldn't finish saving: " + ec.message(); return false; }
    return true;
}

bool load_project(Synth& s, const std::string& raw, std::string& msg) {
    const std::string name = clean_name(raw);
    if (name.empty())                 { msg = "Choose a project first"; return false; }
    if (g_transport_running.load())   { msg = "Stop playing or recording first"; return false; }

    std::ifstream f(project_dir() / (name + EXT));
    if (!f) { msg = "Can't open " + name + EXT; return false; }

    std::string line;
    if (!std::getline(f, line) || line != "ASSPROJ 1") { msg = "Not a project file (or made by a newer version)"; return false; }

    // Parse everything first, so a bad file never leaves the synth half-loaded.
    struct Cfg { int preset = 0; float volume = 1.0f, pan = 0.0f; int velocity = 102; bool mono = false; };
    double bpm = 120.0;
    std::string font;
    Cfg cfg[Synth::NUM_CHANNELS];
    std::vector<NoteEvent> notes[Synth::NUM_CHANNELS];
    bool complete = false;

    while (std::getline(f, line)) {
        std::istringstream in(line);
        std::string key;
        in >> key;
        if (key == "bpm") {
            in >> bpm;
        } else if (key == "font") {
            std::getline(in >> std::ws, font);
        } else if (key == "ch") {
            int c = -1, mono = 0;  Cfg v;
            if (in >> c >> v.preset >> v.volume >> v.pan >> v.velocity >> mono && c >= 0 && c < Synth::NUM_CHANNELS) {
                v.mono = mono != 0;
                cfg[c] = v;
            }
        } else if (key == "track") {
            int c = -1, n = 0;
            if (!(in >> c >> n) || c < 0 || c >= Synth::NUM_CHANNELS || n < 0) { msg = "Bad track line in the file"; return false; }
            for (int i = 0; i < n; ++i) {
                NoteEvent e{};
                std::string nl;
                if (!std::getline(f, nl)) { msg = "File ended early"; return false; }
                std::istringstream ni(nl);
                if (!(ni >> e.start >> e.length >> e.note >> e.velocity)) { msg = "Bad note line in the file"; return false; }
                if (e.start < 0 || e.length < 1 || e.note < 0 || e.note > 127) continue;      // skip nonsense, keep the rest
                e.velocity = std::clamp(e.velocity, 1, 127);
                notes[c].push_back(e);
            }
        } else if (key == "end") {
            complete = true;
            break;
        }
    }
    if (!complete) { msg = "File is incomplete"; return false; }

    // Apply
    s.all_notes_off();
    std::string extra;
    if (!font.empty() && font != "-") {
        bool found = false;
        for (size_t i = 0; i < s.fonts.size(); ++i)
            if (s.fonts[i].filename().string() == font) {
                if ((int)i != s.font_index) s.select_soundfont((int)i);        // resets every instrument; set below
                found = true;
                break;
            }
            if (!found) extra = " (soundfont " + font + " not found, kept the current one)";
    }
    g_bpm = std::clamp(bpm, 20.0, 300.0);
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        s.ch[c].preset   = std::clamp(cfg[c].preset, 0, std::max(0, s.preset_count - 1));
        s.ch[c].volume   = std::clamp(cfg[c].volume, 0.0f, 1.0f);
        s.ch[c].pan      = std::clamp(cfg[c].pan, -1.0f, 1.0f);
        s.ch[c].velocity = std::clamp(cfg[c].velocity, 1, 127);
        g_ch_mono[c]     = cfg[c].mono;
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        s.apply_channels_locked();
    }
    s.refresh_preset_name();

    size_t total = 0;
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        s.tracks[c].notes = std::move(notes[c]);
        std::stable_sort(s.tracks[c].notes.begin(), s.tracks[c].notes.end(),
                         [](const NoteEvent& a, const NoteEvent& b) { return a.start < b.start; });
        total += s.tracks[c].notes.size();
    }
    msg = "Loaded " + name + EXT + " (" + std::to_string(total) + " notes)" + extra;
    return true;
}

// ---------------------------------------------------------------- MIDI export

static void put16(std::vector<uint8_t>& b, unsigned v) { b.push_back((v >> 8) & 255); b.push_back(v & 255); }
static void put32(std::vector<uint8_t>& b, uint32_t v) { put16(b, v >> 16); put16(b, v & 0xFFFF); }
static void put_vlq(std::vector<uint8_t>& b, uint32_t v) {            // MIDI variable-length number
    uint8_t tmp[5];  int n = 0;
    tmp[n++] = v & 0x7F;
    while (v >>= 7) tmp[n++] = (v & 0x7F) | 0x80;
    while (n--) b.push_back(tmp[n]);
}
static void put_meta(std::vector<uint8_t>& b, uint8_t type, const std::vector<uint8_t>& data) {
    put_vlq(b, 0);  b.push_back(0xFF);  b.push_back(type);  put_vlq(b, (uint32_t)data.size());
    b.insert(b.end(), data.begin(), data.end());
}

bool export_midi(Synth& s, const std::string& raw, std::string& msg) {
    const std::string name = clean_name(raw);
    if (name.empty())                 { msg = "Type a name first"; return false; }
    if (g_transport_running.load())   { msg = "Stop playing or recording first"; return false; }

    // Instrument -> General MIDI program number (only if the preset sits in bank 0; otherwise no program change)
    int program[Synth::NUM_CHANNELS];
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
            program[c] = -1;
            for (int p = 0; p < 128; ++p)
                if (tsf_get_presetindex(g_sf[0], 0, p) == s.ch[c].preset) { program[c] = p; break; }
        }
    }

    std::vector<std::vector<uint8_t>> tracks;

    // Track 0: tempo and time signature
    {
        std::vector<uint8_t> t;
        const uint32_t us = (uint32_t)std::llround(60000000.0 / g_bpm.load());      // microseconds per quarter note
        put_meta(t, 0x51, { (uint8_t)(us >> 16), (uint8_t)(us >> 8), (uint8_t)us });
        put_meta(t, 0x58, { (uint8_t)BEATS_PER_BAR, 2, 24, 8 });
        put_meta(t, 0x2F, {});
        tracks.push_back(std::move(t));
    }

    size_t total = 0;
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        struct Ev { int64_t tick; bool on; int note, vel; };
        std::vector<Ev> evs;
        for (const NoteEvent& n : s.tracks[c].notes) {
            if (n.length < 1) continue;
            evs.push_back({ n.start, true, n.note, n.velocity });
            evs.push_back({ n.start + n.length, false, n.note, 0 });
        }
        if (evs.empty()) continue;
        total += evs.size() / 2;
        std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) {
            return a.tick != b.tick ? a.tick < b.tick : a.on < b.on;                // note-offs first at the same tick
        });

        std::vector<uint8_t> t;
        const std::string nm = "Channel " + std::to_string(c + 1);
        put_meta(t, 0x03, std::vector<uint8_t>(nm.begin(), nm.end()));
        if (program[c] >= 0) { put_vlq(t, 0); t.push_back(0xC0 | c); t.push_back((uint8_t)program[c]); }
        int64_t last = 0;
        for (const Ev& e : evs) {
            put_vlq(t, (uint32_t)(e.tick - last));
            last = e.tick;
            t.push_back((e.on ? 0x90 : 0x80) | c);
            t.push_back((uint8_t)e.note);
            t.push_back((uint8_t)e.vel);
        }
        put_meta(t, 0x2F, {});
        tracks.push_back(std::move(t));
    }
    if (total == 0) { msg = "Nothing recorded yet, nothing to export"; return false; }

    std::vector<uint8_t> out = { 'M', 'T', 'h', 'd' };
    put32(out, 6);
    put16(out, 1);                                   // format 1: several tracks played together
    put16(out, (unsigned)tracks.size());
    put16(out, PPQ);                                 // ticks per quarter note: same as our own
    for (const auto& t : tracks) {
        out.insert(out.end(), { 'M', 'T', 'r', 'k' });
        put32(out, (uint32_t)t.size());
        out.insert(out.end(), t.begin(), t.end());
    }

    const fs::path path = project_dir() / (name + ".mid");
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(out.data()), (std::streamsize)out.size());
    f.flush();
    if (!f) { msg = "Couldn't write " + path.string(); return false; }
    msg = "Exported " + name + ".mid (" + std::to_string(total) + " notes)";
    return true;
}
