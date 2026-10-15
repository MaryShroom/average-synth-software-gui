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
#include <chrono>
#include <functional>

fs::path project_dir() {
    const char* home = std::getenv("HOME");
    fs::path dir = fs::path(home ? home : ".") / "AverageSynthSoftware";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

// ---------------------------------------------------------------- project file
// The text of a project file. Used for saving, for the autosave, and (hashed) to tell whether anything changed.
static void write_project(const Synth& s, std::ostream& f, size_t& total) {
    f << std::setprecision(9);
    f << "ASSPROJ 1\n";
    f << "bpm " << g_tempo[0].bpm << "\n";
    for (size_t i = 1; i < g_tempo.size(); ++i)
        f << "tempo " << g_tempo[i].tick << ' ' << g_tempo[i].bpm << "\n";
    f << "font " << (s.font_index >= 0 ? s.fonts[s.font_index].filename().string() : std::string("-")) << "\n";
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c)
        f << "ch " << c << ' ' << s.ch[c].preset << ' ' << s.ch[c].volume << ' ' << s.ch[c].pan << ' '
        << s.ch[c].velocity << ' ' << (g_ch_mono[c].load() ? 1 : 0) << "\n";
    total = 0;
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        size_t count = 0;
        for (const NoteEvent& n : s.tracks[c].notes) if (n.length > 0) ++count;
        f << "track " << c << ' ' << count << "\n";
        for (const NoteEvent& n : s.tracks[c].notes)
            if (n.length > 0) f << n.start << ' ' << n.length << ' ' << n.note << ' ' << n.velocity << "\n";
        total += count;
    }
    f << "end\n";
}

uint64_t project_fingerprint(const Synth& s) {
    std::ostringstream o;
    size_t total = 0;
    write_project(s, o, total);
    return std::hash<std::string>{}(o.str());
}

void project_mark_clean(Synth& s) { s.saved_fp = project_fingerprint(s);  s.dirty = false; }

bool save_project(Synth& s, const fs::path& path_in, std::string& msg) {
    if (g_transport_running.load()) { msg = "Stop playing or recording first"; return false; }

    fs::path path = path_in;
    if (path.extension() != ".asproj") path += ".asproj";
    fs::path tmp = path;                                             // write aside, then rename: no half-written files
    tmp += ".tmp";
    {
        std::ofstream f(tmp);
        if (!f) { msg = "Can't write to " + tmp.string(); return false; }
        size_t total = 0;
        write_project(s, f, total);
        f.flush();
        if (!f) { msg = "Write failed (disk full?)"; return false; }
        msg = "Saved " + path.filename().string() + " (" + std::to_string(total) + " notes)";
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) { msg = "Couldn't finish saving: " + ec.message(); return false; }
    project_mark_clean(s);                                           // saved: nothing unsaved any more
    project_autosave_discard();                                      // ... so the autosave is not needed
    return true;
}

bool load_project(Synth& s, const fs::path& path, std::string& msg) {
    if (g_transport_running.load()) { msg = "Stop playing or recording first"; return false; }

    std::ifstream f(path);
    if (!f) { msg = "Can't open " + path.filename().string(); return false; }

    std::string line;
    if (!std::getline(f, line) || line != "ASSPROJ 1") { msg = "Not a project file (or made by a newer version)"; return false; }

    // Parse everything first, so a bad file never leaves the synth half-loaded.
    struct Cfg { int preset = 0; float volume = 1.0f, pan = 0.0f; int velocity = 102; bool mono = false; };
    double bpm = 120.0;
    std::vector<TempoPoint> changes;                                 // "tempo <tick> <bpm>" lines (older files have none)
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
        } else if (key == "tempo") {
            TempoPoint tp{};
            if (in >> tp.tick >> tp.bpm && tp.tick > 0) changes.push_back(tp);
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
    {
        std::lock_guard<std::mutex> lock(g_mutex);                   // the audio thread reads the tempo map
        tempo_reset(bpm);
        for (const TempoPoint& tp : changes) tempo_set(tp.tick, tp.bpm);
    }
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
    s.clear_history();                                              // a new project starts with a clean undo history
    s.play_from = 0;
    project_mark_clean(s);                                          // what was just loaded is the saved state
    project_autosave_discard();
    msg = "Loaded " + path.filename().string() + " (" + std::to_string(total) + " notes)" + extra;
    return true;
}

// ---------------------------------------------------------------- unsaved changes and autosave
static constexpr int AUTOSAVE_SECS = 30;
static fs::path g_autosave_file;         // the autosave this session wrote (empty: none yet)
static uint64_t g_autosave_fp = 0;       // the project state that file holds

static fs::path autosave_target(const Synth& s) {
    const fs::path dir = s.project_path.empty() ? project_dir() : s.project_path.parent_path();
    const std::string stem = s.project_path.empty() ? "untitled" : s.project_path.stem().string();
    return dir / ("." + stem + ".asproj.autosave");
}

void project_autosave_discard() {
    if (!g_autosave_file.empty()) { std::error_code ec; fs::remove(g_autosave_file, ec); }
    g_autosave_file.clear();
    g_autosave_fp = 0;
}

void project_tick(Synth& s, bool force) {
    using clk = std::chrono::steady_clock;
    static clk::time_point last_check{}, last_write = clk::now();
    const clk::time_point now = clk::now();
    if (!force && now - last_check < std::chrono::milliseconds(500)) return;
    last_check = now;

    const uint64_t fp = project_fingerprint(s);
    s.dirty = fp != s.saved_fp;
    if (!s.dirty) { project_autosave_discard();  return; }           // saved, or undone back to the saved state
    if (force || g_transport_running.load()) return;
    if (fp == g_autosave_fp) return;                                 // the autosave is already up to date
    if (now - last_write < std::chrono::seconds(AUTOSAVE_SECS)) return;
    last_write = now;

    const fs::path target = autosave_target(s);
    fs::path tmp = target;  tmp += ".part";                          // write aside, then rename, like Save
    {
        std::ofstream f(tmp);
        if (!f) return;
        size_t total = 0;
        write_project(s, f, total);
        f.flush();
        if (!f) { std::error_code ec; fs::remove(tmp, ec);  return; }
    }
    std::error_code ec;
    fs::rename(tmp, target, ec);
    if (ec) { fs::remove(tmp, ec);  return; }
    if (!g_autosave_file.empty() && g_autosave_file != target) fs::remove(g_autosave_file, ec);   // the project moved
    g_autosave_file = target;
    g_autosave_fp = fp;
}

fs::path project_find_autosave() {
    fs::path best;
    fs::file_time_type best_time{};
    std::error_code ec;
    for (const fs::directory_entry& e : fs::directory_iterator(project_dir(), ec)) {
        const std::string name = e.path().filename().string();
        static const std::string suffix = ".asproj.autosave";
        if (name.size() <= suffix.size() + 1 || name[0] != '.' || name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
        const fs::file_time_type t = e.last_write_time(ec);
        if (best.empty() || t > best_time) { best = e.path();  best_time = t; }
    }
    return best;
}

bool project_recover(Synth& s, const fs::path& file, std::string& msg) {
    if (!load_project(s, file, msg)) return false;
    // ".many.asproj.autosave" belongs to "many.asproj"; the recovered work counts as unsaved changes to it
    std::string name = file.filename().string();                     // strip the leading dot and the ".autosave"
    name = name.substr(1, name.size() - 1 - 9);
    const fs::path original = file.parent_path() / name;
    s.project_path = name == "untitled.asproj" && !fs::exists(original) ? fs::path() : original;
    s.saved_fp = 0;  s.dirty = true;
    g_autosave_file = file;                                          // removed once the project is saved or clean again
    g_autosave_fp = project_fingerprint(s);
    msg = "Recovered unsaved work" + (s.project_path.empty() ? std::string() : " of " + name) + " - save it to keep it";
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

bool export_midi(Synth& s, const fs::path& path_in, std::string& msg, bool copy_font) {
    if (g_transport_running.load()) { msg = "Stop playing or recording first"; return false; }
    fs::path path = path_in;
    if (path.extension() != ".mid") path += ".mid";

    // Instrument -> (bank, program) in the loaded soundfont. One scan of the bank/program table finds all 16.
    // Reading the preset table needs no lock: it only changes when a soundfont is loaded, and that happens on this thread.
    int bank[Synth::NUM_CHANNELS], program[Synth::NUM_CHANNELS];
    std::string inst_name[Synth::NUM_CHANNELS];
    {
        int left = Synth::NUM_CHANNELS;
        for (int c = 0; c < Synth::NUM_CHANNELS; ++c) { bank[c] = program[c] = -1; }
        for (int b = 0; b <= 128 && left > 0; ++b)
            for (int p = 0; p < 128 && left > 0; ++p) {
                const int idx = tsf_get_presetindex(g_sf[0], b, p);
                if (idx < 0) continue;
                for (int c = 0; c < Synth::NUM_CHANNELS; ++c)
                    if (program[c] < 0 && s.ch[c].preset == idx) { bank[c] = b; program[c] = p; --left; }
            }
        const int count = tsf_get_presetcount(g_sf[0]);
        for (int c = 0; c < Synth::NUM_CHANNELS; ++c)
            if (s.ch[c].preset >= 0 && s.ch[c].preset < count) {
                const char* nm = tsf_get_presetname(g_sf[0], s.ch[c].preset);
                if (nm) inst_name[c] = nm;
            }
    }
    const std::string font_name = s.font_index >= 0 && s.font_index < (int)s.fonts.size()
                                ? s.fonts[s.font_index].filename().string() : std::string();

    std::vector<std::vector<uint8_t>> tracks;

    // Track 0: tempo and time signature
    {
        std::vector<uint8_t> t;
        auto put_tempo = [&](int64_t delta, double bpm) {
            const uint32_t us = (uint32_t)std::llround(60000000.0 / bpm);      // microseconds per quarter note
            put_vlq(t, (uint32_t)delta);  t.push_back(0xFF);  t.push_back(0x51);  t.push_back(3);
            t.push_back((uint8_t)(us >> 16));  t.push_back((uint8_t)(us >> 8));  t.push_back((uint8_t)us);
        };
        put_tempo(0, g_tempo[0].bpm);
        put_meta(t, 0x58, { (uint8_t)BEATS_PER_BAR, 2, 24, 8 });
        if (!font_name.empty()) {                                              // which soundfont the song was made with
            const std::string txt = "SoundFont: " + font_name;
            put_meta(t, 0x01, std::vector<uint8_t>(txt.begin(), txt.end()));
        }
        for (size_t i = 1; i < g_tempo.size(); ++i)                            // tempo changes, delta-timed
            put_tempo(g_tempo[i].tick - g_tempo[i - 1].tick, g_tempo[i].bpm);
        put_meta(t, 0x2F, {});
        tracks.push_back(std::move(t));
    }

    // Which MIDI channel each of our channels is written to. In General MIDI (and so in nearly every other player),
    // MIDI channel 10 (our channel 10, index 9) is ALWAYS the drums: its notes pick drum-kit pieces, not pitches.
    // So drum kits (soundfont bank 128) are written there, and any other instrument that sits on channel 10 here
    // is moved to a spare MIDI channel instead.
    bool has[Synth::NUM_CHANNELS], drum[Synth::NUM_CHANNELS], taken[16] = {};
    int  midi_ch[Synth::NUM_CHANNELS];
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        has[c] = std::any_of(s.tracks[c].notes.begin(), s.tracks[c].notes.end(), [](const NoteEvent& n) { return n.length > 0; });
        drum[c] = has[c] && bank[c] == 128;
        midi_ch[c] = c;
        if (has[c] && !drum[c] && c != 9) taken[c] = true;
    }
    taken[9] = true;                                                          // reserved for the drums
    std::string notes_msg;
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        if (drum[c]) { midi_ch[c] = 9; continue; }
        if (!has[c] || c != 9) continue;
        int m = 0;
        while (m < 16 && taken[m]) ++m;
        if (m < 16) { midi_ch[c] = m;  taken[m] = true;  notes_msg += ", channel 10 moved to MIDI channel " + std::to_string(m + 1); }
        else notes_msg += ", WARNING: all 16 MIDI channels are in use, so channel 10 will play as drums elsewhere";
    }

    size_t total = 0;
    for (int m = 0; m < 16; ++m) {
        std::vector<int> group;                                               // our channels written to MIDI channel m
        for (int c = 0; c < Synth::NUM_CHANNELS; ++c) if (has[c] && midi_ch[c] == m) group.push_back(c);
        if (group.empty()) continue;

        struct Ev { int64_t tick; bool on; int note, vel; };
        std::vector<Ev> evs;
        for (int c : group)
            for (const NoteEvent& n : s.tracks[c].notes) {
                if (n.length < 1) continue;
                evs.push_back({ n.start, true, n.note, n.velocity });
                evs.push_back({ n.start + n.length, false, n.note, 0 });
            }
        total += evs.size() / 2;
        std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) {
            return a.tick != b.tick ? a.tick < b.tick : a.on < b.on;                // note-offs first at the same tick
        });

        const int c0 = group[0];                                              // the first one decides the instrument
        if (group.size() > 1)                                                 // several drum channels share the one kit channel
            for (int c : group)
                if (program[c] != program[c0] && notes_msg.find("drum kits differ") == std::string::npos)
                    notes_msg += ", drum kits differ (used the kit of channel " + std::to_string(c0 + 1) + ")";

        std::vector<uint8_t> t;
        std::string nm = (m == 9 && drum[c0]) ? "Drums" : "Channel " + std::to_string(c0 + 1);
        if (m == 9 && drum[c0] && group.size() > 1) nm += " (channels merged)";
        put_meta(t, 0x03, std::vector<uint8_t>(nm.begin(), nm.end()));
        if (!inst_name[c0].empty())                                            // instrument name, for editors and humans
            put_meta(t, 0x04, std::vector<uint8_t>(inst_name[c0].begin(), inst_name[c0].end()));
        if (program[c0] >= 0) {
            if (bank[c0] > 0 && bank[c0] < 128) {                              // bank select first: bank 0 is plain General MIDI
                put_vlq(t, 0); t.push_back(0xB0 | m); t.push_back(0);  t.push_back((uint8_t)bank[c0]);   // CC 0   bank MSB
                put_vlq(t, 0); t.push_back(0xB0 | m); t.push_back(32); t.push_back(0);                   // CC 32  bank LSB
            }                                                                  // drum kits: just the program number, on channel 10
            put_vlq(t, 0); t.push_back(0xC0 | m); t.push_back((uint8_t)program[c0]);
        }
        int64_t last = 0;
        for (const Ev& e : evs) {
            put_vlq(t, (uint32_t)(e.tick - last));
            last = e.tick;
            t.push_back((e.on ? 0x90 : 0x80) | m);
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

    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(out.data()), (std::streamsize)out.size());
    f.flush();
    if (!f) { msg = "Couldn't write " + path.string(); return false; }
    msg = "Exported " + path.filename().string() + " (" + std::to_string(total) + " notes)" + notes_msg;

    if (copy_font && s.font_index >= 0 && s.font_index < (int)s.fonts.size()) {   // the soundfont, next to the .mid
        const fs::path src = s.fonts[s.font_index];
        const fs::path dst = path.parent_path() / src.filename();
        std::error_code ec;
        const bool same = fs::equivalent(src, dst, ec);                       // the .mid is saved beside the original
        ec.clear();
        const bool there = !same && fs::exists(dst, ec) && fs::file_size(dst, ec) == fs::file_size(src, ec);
        ec.clear();
        if (same || there)
            msg += ", " + src.filename().string() + " already there";
        else {
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
            msg += ec ? ", but couldn't copy the soundfont" : ", copied " + src.filename().string();
        }
    }
    return true;
}
