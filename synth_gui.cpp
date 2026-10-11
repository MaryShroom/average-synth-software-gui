// ASS - Average Synth Software (GUI)
// SDL2 (window + input) + Dear ImGui (UI) + TinySoundFont (SoundFonts) + miniaudio (audio output)
//
// Build:  mkdir -p build && cd build && cmake .. && make      (see CMakeLists.txt)
// Needs:  libsdl2-dev  (miniaudio, TinySoundFont and ImGui are fetched by CMake)
// Run:    ./build/ASSGUI [soundfont path or name fragment]
//
// SoundFonts
//   Searched in the system folders first, then in an "sf2" folder next to this file; all are listed in the dropdown.
//   With no argument the first one found is loaded. If none is found, the bundled TimGM6mb.sf2 is used.
//
// Keyboard (the window must be focused)
//   A W S E D F T G Y H U J K O L P ;   piano keys (C4 upward at octave 0)
//   Z / X          octave down / up (-5 .. +5)
//   Left / Right   previous / next instrument (on the selected channel)
//   Up / Down      previous / next soundfont
//   - / =          volume down / up
//   M              mute          Space   panic (stop all sound)          Esc   quit
//
// Mouse
//   Click or drag on the piano to play; the wheel scrolls it. With "By height" on, lower on a key = harder.
//   Channel dropdown: 16 channels, each with its own instrument, volume, pan and velocity.
//   Mono tick-box: both speakers play the same signal.
//   Hide/Show button: the piano.
//   Double-click a channel slider to reset it.
//
// Note: SDL only receives keys while the window is focused (unlike evdev), so no "input" group is needed.

#include <iostream>
#include <string>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <iterator>

#include <atomic>
#include <chrono>
#include <ctime>
#include <fstream>
#include <unistd.h>
#include <cstdio>

#include <SDL.h>

#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"

#define TSF_IMPLEMENTATION
#include "tsf.h"

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

namespace fs = std::filesystem;

constexpr int SAMPLE_RATE = 44100;

// Shared with the audio thread: g_sf must only be touched while holding g_mutex
static tsf* g_sf = nullptr;
static std::mutex g_mutex;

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

// SoundFont finder: system folders first, then the local "sf2" folder(s) where users can drop their own
static std::vector<fs::path> find_soundfonts() {
    std::vector<fs::path> dirs = {
        "/usr/share/sounds/sf2", "/usr/share/soundfonts", "/usr/local/share/soundfonts"
    };
    if (const char* home = std::getenv("HOME")) {
        dirs.push_back(fs::path(home) / ".local/share/soundfonts");
        dirs.push_back(fs::path(home) / ".soundfonts");
    }
    for (const auto& b : local_bases()) dirs.push_back(b / "sf2");

    std::vector<fs::path> found;
    std::error_code ec;
    for (const auto& d : dirs) {
        if (!fs::is_directory(d, ec)) continue;
        std::vector<fs::path> here;
        for (const auto& e : fs::directory_iterator(d, ec)) {
            if (e.is_regular_file(ec) && lower(e.path().extension().string()) == ".sf2")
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
static fs::path find_default_soundfont() {
    std::error_code ec;
    for (const auto& b : local_bases()) {
        fs::path p = b / "TimGM6mb.sf2";
        if (fs::is_regular_file(p, ec)) return p;
    }
    return {};
}

// Startup soundfont: optional argument (full path or name fragment), otherwise the first one found.
// No terminal prompt, the GUI dropdown is used to switch afterwards.
static std::string pick_startup_soundfont(int argc, char** argv, const std::vector<fs::path>& fonts) {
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

// Swap soundfont at runtime
static bool switch_soundfont(const std::string& path) {
    tsf* fresh = tsf_load_filename(path.c_str());
    if (!fresh) return false;
    if (tsf_get_presetcount(fresh) == 0) {
        tsf_close(fresh);
        return false;
    }
    tsf_set_output(fresh, TSF_STEREO_INTERLEAVED, SAMPLE_RATE, 0.0f);

    tsf* old;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        old = g_sf;
        g_sf = fresh;
    }
    tsf_close(old);
    return true;
}

// Keyboard mapping: SDL scancode (physical key, layout independent) -> semitone offset from C
static const std::unordered_map<int, int> key_to_semitone = {
    {SDL_SCANCODE_A, 0},  {SDL_SCANCODE_W, 1},  {SDL_SCANCODE_S, 2},  {SDL_SCANCODE_E, 3},
    {SDL_SCANCODE_D, 4},  {SDL_SCANCODE_F, 5},  {SDL_SCANCODE_T, 6},  {SDL_SCANCODE_G, 7},
    {SDL_SCANCODE_Y, 8},  {SDL_SCANCODE_H, 9},  {SDL_SCANCODE_U, 10}, {SDL_SCANCODE_J, 11},
    {SDL_SCANCODE_K, 12}, {SDL_SCANCODE_O, 13}, {SDL_SCANCODE_L, 14}, {SDL_SCANCODE_P, 15},
    {SDL_SCANCODE_SEMICOLON, 16},
};

// Audio processing
static std::atomic<float> g_dsp_load{0.0f};   // 0..1, fraction of the buffer time spent rendering
static std::atomic<bool> g_mono{false};       // true: both speakers get the same signal

static void data_callback(ma_device*, void* pOutput, const void*, ma_uint32 frameCount) {
    auto t0 = std::chrono::steady_clock::now();
    float* out = static_cast<float*>(pOutput);          // stereo interleaved: L R L R ...
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        tsf_render_float(g_sf, out, (int)frameCount, 0);
    }
    if (g_mono.load()) {                                // downmix; 0.5 keeps the loudness equal to stereo centre
        for (ma_uint32 i = 0; i < frameCount; ++i) {
            const float m = (out[2 * i] + out[2 * i + 1]) * 0.5f;
            out[2 * i] = out[2 * i + 1] = m;
        }
    }
    double used   = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double budget = frameCount / (double)SAMPLE_RATE;
    g_dsp_load = 0.9f * g_dsp_load.load() + 0.1f * (float)(used / budget);   // smoothed
}

// Everything the GUI thread owns and the UI will later display
struct Synth {
    std::vector<fs::path> fonts;
    int font_index = -1;
    int preset = 0;
    int preset_count = 0;
    int octave_shift = 0;                      // in octaves
    bool muted = false;
    float volume = 0.8f;                       // 0.0 - 1.0
    bool strike_velocity = true;               // mouse: click height on a key sets the velocity
    int  last_velocity   = 0;                  // velocity of the most recent note, shown in the footer for testing
    static constexpr int MOUSE_ID = 1000;
    int mouse_key = -1;
    int piano_recenter = 3;                  // frames left to scroll the piano to the current octave
    static constexpr int base_note = 60;       // C4

    static constexpr int NUM_CHANNELS = 16;
    int channel = 0;                           // selected channel 0-15 (shown as 1-16)

    bool show_piano = true;

    struct ChannelCfg {
        int   preset   = 0;        // instrument (preset index)
        float volume   = 1.0f;     // 0..1
        float pan      = 0.0f;     // -1 = left, 0 = centre, +1 = right
        int   velocity = 102;      // MIDI 1-127 for this channel
    };
    ChannelCfg ch[NUM_CHANNELS];
    ChannelCfg& cur() { return ch[channel]; }   // the selected channel's settings

    struct Held { int note; int channel; };    // what a held key actually started
    std::unordered_map<int, Held> held;        // id (scancode / MOUSE_ID) -> note + channel

    ma_device* device = nullptr;
    std::string status = "Ready";
    std::string preset_name;
    std::vector<std::string> preset_names;

    // Caller must hold g_mutex.
    void apply_pan_locked(int c) {
        const float pan01 = g_mono.load() ? 0.5f : 0.5f + 0.5f * ch[c].pan;   // TSF pan: 0 = left .. 1 = right
        tsf_channel_set_pan(g_sf, c, pan01);
    }
    void apply_channels_locked() {              // after a soundfont load or tsf_reset, all channel state is gone
        for (int c = 0; c < NUM_CHANNELS; ++c) {
            tsf_channel_set_presetindex(g_sf, c, ch[c].preset);
            tsf_channel_set_volume(g_sf, c, ch[c].volume * ch[c].volume);
            apply_pan_locked(c);
        }
    }

    void set_channel_volume(float v) {
        cur().volume = std::clamp(v, 0.0f, 1.0f);
        std::lock_guard<std::mutex> lock(g_mutex);
        tsf_channel_set_volume(g_sf, channel, cur().volume * cur().volume);
    }
    void set_channel_pan(float p) {
        cur().pan = std::clamp(p, -1.0f, 1.0f);
        std::lock_guard<std::mutex> lock(g_mutex);
        apply_pan_locked(channel);
    }
    void set_mono(bool m) {
        g_mono = m;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            for (int c = 0; c < NUM_CHANNELS; ++c) apply_pan_locked(c);   // mono forces the centre
        }
        status = m ? "Mono" : "Stereo";
    }

    void select_channel(int c) {
        if (c < 0 || c >= NUM_CHANNELS || c == channel) return;
        channel = c;                           // no all_notes_off(): held notes keep their own channel
        preset = ch[c].preset;
        refresh_preset_name();
        status = "Channel " + std::to_string(c + 1) + ": " + preset_name;
    }

    // Rebuild after the soundfont changes. Cached so the UI never calls into TSF every frame.
    void rebuild_preset_names() {
        std::lock_guard<std::mutex> lock(g_mutex);
        preset_names.clear();
        for (int i = 0; i < preset_count; ++i) {
            const char* n = tsf_get_presetname(g_sf, i);
            char buf[160];
            std::snprintf(buf, sizeof(buf), "%03d  %s", i, n ? n : "?");
            preset_names.push_back(buf);
        }
    }

    // One entry point for the dropdown and the Left/Right keys
    void select_preset(int index) {
        if (index < 0 || index >= preset_count || index == preset) return;
        channel_notes_off(channel);
        preset = index;
        ch[channel].preset = index;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            tsf_channel_set_presetindex(g_sf, channel, index);
        }
        refresh_preset_name();
        status = "Instrument " + std::to_string(preset) + ": " + preset_name;
    }

    void refresh_preset_name() {
        std::lock_guard<std::mutex> lock(g_mutex);
        const char* n = tsf_get_presetname(g_sf, preset);
        preset_name = n ? n : "?";
    }

    void apply_volume() { ma_device_set_master_volume(device, muted ? 0.0f : volume * volume); }

    // Start MIDI note `note` (0-127), remembered under `id` so the matching release stops the same note
    void start_note(int id, int note, int vel = -1) {
        if (note < 0 || note > 127) return;
        const int v = std::clamp(vel > 0 ? vel : cur().velocity, 1, 127);   // -1 means "use the slider"
        std::lock_guard<std::mutex> lock(g_mutex);

        auto old = held.find(id);                                     // same id still holding a note? release it first
        if (old != held.end())
            tsf_channel_note_off(g_sf, old->second.channel, old->second.note);

        held[id] = Held{note, channel};
        last_velocity = v;
        tsf_channel_note_on(g_sf, channel, note, v / 127.0f);
    }

    // Computer keyboard: semitone 0-16 above the current octave's C
    void note_on(int scancode, int semitone, int vel = -1) {
        start_note(scancode, base_note + octave_shift * 12 + semitone, vel);
    }

    void note_off(int scancode) {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto h = held.find(scancode);
        if (h == held.end()) return;           // release the same note we started
        tsf_channel_note_off(g_sf, h->second.channel, h->second.note);
        held.erase(h);
    }

    void all_notes_off() {
        std::lock_guard<std::mutex> lock(g_mutex);
        tsf_note_off_all(g_sf);
        held.clear();
    }

    void channel_notes_off(int c) {
        std::lock_guard<std::mutex> lock(g_mutex);
        tsf_channel_note_off_all(g_sf, c);
        for (auto it = held.begin(); it != held.end(); )
            it = (it->second.channel == c) ? held.erase(it) : std::next(it);
    }

    void change_octave(int delta) {
        int next = std::clamp(octave_shift + delta, -5, 5);
        if (next == octave_shift) return;
        octave_shift = next;
        piano_recenter = 3;
        status = "Octave " + std::to_string(octave_shift);
    }

    void change_preset(int delta) {
        select_preset((preset + delta + preset_count) % preset_count);
    }

    void change_soundfont(int delta) {
        int n = (int)fonts.size();
        if (font_index < 0 ? n < 1 : n < 2) return;

        int next = (font_index < 0) ? (delta > 0 ? 0 : n - 1)
                                    : (font_index + delta + n) % n;
        select_soundfont(next);
    }

    // Load fonts[next] (used by Up/Down and the GUI dropdown)
    void select_soundfont(int next) {
        if (next < 0 || next >= (int)fonts.size() || next == font_index) return;

        all_notes_off();
        if (switch_soundfont(fonts[next].string())) {
            font_index = next;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                preset = tsf_get_presetindex(g_sf, 0, 0);   // back to GM piano
                if (preset < 0) preset = 0;
                preset_count = tsf_get_presetcount(g_sf);   // differs per font
                for (auto& c : ch) c.preset = preset;       // every channel back to the new font's default instrument
                apply_channels_locked();
            }
            refresh_preset_name();
            rebuild_preset_names();
            status = "Loaded " + fonts[next].filename().string();
        } else {
            status = "Failed to load " + fonts[next].filename().string() + ", keeping current soundfont";
        }
    }

    void change_volume(float delta) {
        volume = std::clamp(volume + delta, 0.0f, 1.0f);
        apply_volume();
        status = "Volume " + std::to_string((int)(volume * 100.0f + 0.5f)) + "%";
    }

    void toggle_mute() {
        muted = !muted;
        apply_volume();
        status = muted ? "Muted" : "Unmuted";
    }

    // Hard stop: unlike all_notes_off(), long release tails don't keep ringing
    void panic() {
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            tsf_reset(g_sf);                   // as far as I know, ends every voice almost immediately
            apply_channels_locked();                   // tsf_reset drops the channels, so recreate them
            held.clear();
        }
        status = "Panic: all sound stopped";
    }
};

// Input handling: returns false when the app should quit
static bool handle_key(Synth& s, const SDL_KeyboardEvent& k) {
    const int sc = k.keysym.scancode;
    const bool down = (k.type == SDL_KEYDOWN);

    if (down && sc == SDL_SCANCODE_ESCAPE) return false;

    // Piano keys: releases must always go through, even if ImGui grabbed the keyboard meanwhile
    auto it = key_to_semitone.find(sc);
    if (it != key_to_semitone.end()) {
        if (down) { if (!k.repeat) s.note_on(sc, it->second); }
        else s.note_off(sc);
        return true;
    }

    if (!down || k.repeat) return true;

    switch (sc) {
        case SDL_SCANCODE_Z:     s.change_octave(-1);     break;
        case SDL_SCANCODE_X:     s.change_octave(+1);     break;
        case SDL_SCANCODE_LEFT:  s.change_preset(-1);     break;
        case SDL_SCANCODE_RIGHT: s.change_preset(+1);     break;
        case SDL_SCANCODE_UP:    s.change_soundfont(+1);  break;
        case SDL_SCANCODE_DOWN:  s.change_soundfont(-1);  break;
        case SDL_SCANCODE_MINUS: s.change_volume(-0.05f); break;
        case SDL_SCANCODE_EQUALS:s.change_volume(+0.05f); break;
        case SDL_SCANCODE_M:     s.toggle_mute();         break;
        case SDL_SCANCODE_SPACE: s.panic();               break;
        default: break;
    }
    return true;
}

// Process CPU and memory, refreshed twice a second
struct Stats {
    double cpu_percent = 0.0;            // % of ONE core, all threads of this process combined
    double rss_mb = 0.0;                 // resident memory
    double last_wall = 0.0, last_cpu = 0.0;

    static double now(clockid_t id) {
        timespec ts; clock_gettime(id, &ts);
        return ts.tv_sec + ts.tv_nsec * 1e-9;
    }

    void update() {
        double wall = now(CLOCK_MONOTONIC);
        if (last_wall == 0.0) { last_wall = wall; last_cpu = now(CLOCK_PROCESS_CPUTIME_ID); return; }
        if (wall - last_wall < 0.5) return;

        double cpu = now(CLOCK_PROCESS_CPUTIME_ID);
        cpu_percent = (cpu - last_cpu) / (wall - last_wall) * 100.0;
        last_wall = wall; last_cpu = cpu;

        std::ifstream f("/proc/self/statm");   // fields are in pages: size, resident, ...
        long size = 0, resident = 0;
        if (f >> size >> resident)
            rss_mb = resident * (double)sysconf(_SC_PAGESIZE) / (1024.0 * 1024.0);
    }
};

// Clickable piano covering every note TinySoundFont can play: MIDI 0..127 (C-1 .. G9), in a scrollable strip.
// The 17 notes the computer keyboard plays right now are tinted and carry their key letter.
static void draw_piano(Synth& s, float keys_h) {
    static const char* note_name[12] = {"C","Db","D","Eb","E","F","Gb","G","Ab","A","Bb","B"};
    static const char* comp_key[17]  = {"A","W","S","E","D","F","T","G","Y","H","U","J","K","O","L","P",";"};
                                       // ^ same order as key_to_semitone
    auto is_black = [](int n) { const int pc = n % 12; return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10; };

    int white_idx[128], whites = 0;                         // black keys are never adjacent, so note n-1 is
    for (int n = 0; n < 128; ++n)                           // always white when n is black
        white_idx[n] = is_black(n) ? -1 : whites++;         // 75 white keys in total

    const float ww   = std::round(ImGui::GetFontSize() * 2.8f);     // white key width (36 px at the default font)
    const float bw   = std::round(ww * 0.66f), bh = keys_h * 0.6f;  // black key size
    const int   low  = Synth::base_note + s.octave_shift * 12;      // note played by computer key "A"
    const int   high = std::min(low + 16, 127);                     // note played by ";" (clamped at the top)

    if (ImGui::BeginChild("piano", ImVec2(0, keys_h + ImGui::GetStyle().ScrollbarSize), ImGuiChildFlags_None,
                          ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {

        // Wider window than the keyboard: push it right by half the spare space so it sits centred.
        // When the keyboard is wider, the offset is 0 and the scrollbar takes over as before.
        const float spare = ImGui::GetContentRegionAvail().x - whites * ww;
        if (spare > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::floor(spare * 0.5f));

        const ImVec2 p0   = ImGui::GetCursorScreenPos();    // top-left of the whole keyboard (moves as it scrolls)
        const ImVec2 wmin = ImGui::GetWindowPos();
        const ImVec2 wsz  = ImGui::GetWindowSize();
        const ImVec2 wmax(wmin.x + wsz.x, wmin.y + wsz.y);  // visible part of the piano

        ImGui::InvisibleButton("##keys", ImVec2(whites * ww, keys_h));   // owns the mouse for the whole keyboard
        const bool active  = ImGui::IsItemActive();         // pressed on the piano and still held
        const bool hovered = ImGui::IsItemHovered();

        // ---- Scrolling: mouse wheel pans sideways; octave changes recentre on the computer-keyboard keys ----
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsWindowHovered() && io.MouseWheel != 0.0f)
            ImGui::SetScrollX(ImGui::GetScrollX() - io.MouseWheel * ww * 3.0f);
        if (s.piano_recenter > 0) {
            const float x0 = white_idx[low] * ww, x1 = (white_idx[high] + 1) * ww;   // low and high are always white
            ImGui::SetScrollX((x0 + x1) * 0.5f - ImGui::GetWindowWidth() * 0.5f);
            --s.piano_recenter;
        }

        // ---- Key geometry and hit testing ----
        auto rect = [&](int n, ImVec2& a, ImVec2& b) {
            if (!is_black(n)) {
                a = ImVec2(p0.x + white_idx[n] * ww, p0.y);
                b = ImVec2(a.x + ww, p0.y + keys_h);
            } else {                                        // centred on the seam after white key n-1
                const float cx = p0.x + (white_idx[n - 1] + 1) * ww;
                a = ImVec2(cx - bw * 0.5f, p0.y);
                b = ImVec2(cx + bw * 0.5f, p0.y + bh);
            }
        };
        auto key_at = [&](ImVec2 m) -> int {
            if (m.x < wmin.x || m.x >= wmax.x) return -1;   // outside the visible piano, don't hit unseen keys
            for (int pass = 1; pass >= 0; --pass)           // black keys first, they sit on top
                for (int n = 0; n < 128; ++n) {
                    if (is_black(n) != (pass == 1)) continue;
                    ImVec2 a, b; rect(n, a, b);
                    if (m.x >= a.x && m.x < b.x && m.y >= a.y && m.y < b.y) return n;
                }
            return -1;
        };

        // ---- Mouse -> notes (also handles dragging from key to key) ----
        const ImVec2 mouse  = ImGui::GetMousePos();
        const int    target = active ? key_at(mouse) : -1;
        if (target != s.mouse_key) {                        // only act when the key under the mouse changes
            if (s.mouse_key >= 0) s.note_off(Synth::MOUSE_ID);
            if (target >= 0) {
                int vel = -1;                               // -1 = use the Velocity slider as is
                if (s.strike_velocity) {                    // lower on the key = harder
                    ImVec2 a, b; rect(target, a, b);
                    const float t = std::clamp((mouse.y - a.y) / (b.y - a.y), 0.0f, 1.0f);
                    vel = std::max(1, (int)(s.cur().velocity * (0.25f + 0.75f * t)));
                }
                s.start_note(Synth::MOUSE_ID, target, vel);
            }
            s.mouse_key = target;
        }

        // ---- Which keys are sounding (mouse or computer keyboard) ----
        bool pressed[128] = {};
        for (const auto& kv : s.held)
            if (kv.second.note >= 0 && kv.second.note < 128) pressed[kv.second.note] = true;
        const int hover = (hovered && !active) ? key_at(mouse) : -1;

        // ---- Draw: white keys first, black keys on top ----
        ImDrawList*  dl    = ImGui::GetWindowDrawList();
        const ImVec2 cmin  = dl->GetClipRectMin(), cmax = dl->GetClipRectMax();
        const float  fs    = ImGui::GetFontSize();
        const float  small = fs * 0.75f;                    // note names are drawn smaller so "Gb-1" fits a black key
        ImFont*      font  = ImGui::GetFont();

        for (int pass = 0; pass < 2; ++pass)
            for (int n = 0; n < 128; ++n) {
                const bool black = is_black(n);
                if (black != (pass == 1)) continue;
                ImVec2 a, b; rect(n, a, b);
                if (b.x < cmin.x || a.x > cmax.x) continue; // off screen
                a.x += 1; b.x -= 1;                         // 1px gap between keys

                const int  sem      = n - low;
                const bool in_range = sem >= 0 && sem <= 16;    // played by the computer keyboard right now

                ImU32 fill = black ? (in_range ? IM_COL32(48, 56, 84, 255)    : IM_COL32(30, 30, 34, 255))
                                   : (in_range ? IM_COL32(214, 228, 250, 255) : IM_COL32(240, 240, 235, 255));
                if (n == hover)  fill = black ? IM_COL32(70, 70, 84, 255)  : IM_COL32(200, 215, 240, 255);
                if (pressed[n])  fill = IM_COL32(90, 150, 230, 255);

                dl->AddRectFilled(a, b, fill, 3.0f, ImDrawFlags_RoundCornersBottom);
                dl->AddRect(a, b, IM_COL32(15, 15, 18, 255), 3.0f, ImDrawFlags_RoundCornersBottom);

                // Note name at the bottom of every key: Db5, D5, ...
                char name[8];
                std::snprintf(name, sizeof(name), "%s%d", note_name[n % 12], n / 12 - 1);
                const ImVec2 ns = font->CalcTextSizeA(small, FLT_MAX, 0.0f, name);
                const float  ny = b.y - ns.y - 3.0f;
                dl->AddText(font, small, ImVec2((a.x + b.x - ns.x) * 0.5f, ny),
                            black ? IM_COL32(190, 190, 196, 255) : IM_COL32(90, 90, 95, 255), name);

                // Computer key letter, just above the note name, only on the keys it plays
                if (in_range) {
                    const ImVec2 ls = ImGui::CalcTextSize(comp_key[sem]);
                    dl->AddText(ImVec2((a.x + b.x - ls.x) * 0.5f, ny - fs - 1.0f),
                                black ? IM_COL32(140, 190, 255, 255) : IM_COL32(30, 80, 170, 255), comp_key[sem]);
                }
            }
    }
    ImGui::EndChild();
}

// Double-click on the slider just drawn = reset it (re-applied every frame while the button is held).
static bool double_click_reset(bool& pending) {
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) pending = true;
    if (!pending) return false;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) pending = false;
    return true;
}

static void draw_ui(Synth& s, const Stats& st) {
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("ASS", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);

    // Space to keep free at the bottom
    const ImGuiStyle& gs = ImGui::GetStyle();
    const float S = gs.ItemSpacing.y;
    const float T = ImGui::GetTextLineHeight();
    const float F = ImGui::GetFrameHeight();
    const float label_w = ImGui::CalcTextSize("12345678901234567").x + gs.ItemSpacing.x;   // widest label
    const float pad = gs.FramePadding.x * 2;

    // Same order as the footer below. Every item adds its height plus one S after it,
    // except the last one, which needs no trailing gap.
    const float footer_h = S        // gap after the child
                        + S         // separator
                        + (F + S)   // octave / toggle button
                        + (F + S)   // status line / panic button
                        + S         // separator
                        + (F + S)   // DSP progress bar
                        + T;  // held notes line / CPU / memory line
    const float keys_h  = ImGui::GetFontSize() * 7.0f;     // key height (91 px at the default font)
    const float piano_h = keys_h + gs.ScrollbarSize;

    // ---- Main area ----
    const bool show_piano = s.show_piano;
    const float piano_total = show_piano ? piano_h + S : 0.0f;
    if (ImGui::BeginChild("main", ImVec2(0, -(footer_h + piano_total)), ImGuiChildFlags_None)) {
        // ---- Header/Title ----
        ImGui::Text("Average Synth Software");

        char fps[16];
        std::snprintf(fps, sizeof(fps), "%.0f FPS", io.Framerate);
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                            std::max(0.0f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(fps).x));
        ImGui::TextDisabled("%s", fps);

        ImGui::Separator();

        // SoundFont dropdown
        const std::string current = s.font_index >= 0 ? s.fonts[s.font_index].filename().string() : "(custom)";

        // ---- SoundFonts ----
        ImGui::AlignTextToFramePadding();
        ImGui::Text("SoundFont:");
        ImGui::SameLine(label_w);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##soundfont", current.c_str())) {
            for (int i = 0; i < (int)s.fonts.size(); ++i) {
                const bool selected = (i == s.font_index);
                if (ImGui::Selectable(s.fonts[i].filename().string().c_str(), selected))
                    s.select_soundfont(i);
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        // ---- Master Volume ----
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Master Volume:");
        ImGui::SameLine(label_w);

        // Fixed button widths so the row never jumps ("Unmute" is the widest label)
        const float mute_w = ImGui::CalcTextSize("Unmute").x + pad;
        const float gap = gs.ItemSpacing.x;
        float vol_pct = s.volume * 100.0f;

        if (s.muted) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.5f);
        ImGui::SetNextItemWidth(-(mute_w + gap));

        if (ImGui::SliderFloat("##volume", &vol_pct, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) {
            s.volume = vol_pct / 100.0f;
            s.apply_volume();
        }

        if (s.muted) ImGui::PopStyleVar();

        // ---- Mute ----
        ImGui::SameLine();
        const bool was_muted = s.muted;                           // capture BEFORE the click can change it
        if (was_muted) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.70f, 0.20f, 0.20f, 1.0f));
        if (ImGui::Button(was_muted ? "Unmute###mute" : "Mute###mute", ImVec2(mute_w, 0)))
            s.toggle_mute();
        if (was_muted) ImGui::PopStyleColor();

        ImGui::Separator();

        // ---- Channel ----
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Channel:");
        ImGui::SameLine(label_w);
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("00").x + gs.FramePadding.x * 2 + F);   // number + arrow only

        char ch_label[16];
        std::snprintf(ch_label, sizeof(ch_label), "%d", s.channel + 1);
        if (ImGui::BeginCombo("##channel", ch_label)) {
            for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
                const int p = s.ch[c].preset;
                char item[200];                                   // "3  041  Violin": the popup shows every channel's instrument
                std::snprintf(item, sizeof(item), "%2d  %s", c + 1,
                            p < (int)s.preset_names.size() ? s.preset_names[p].c_str() : "?");
                if (ImGui::Selectable(item, c == s.channel)) s.select_channel(c);
                if (c == s.channel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("(each channel keeps its own settings)");

        // ---- Channel Instrument ----
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Ch %d instrument:", s.channel + 1);
        ImGui::SameLine(label_w);
        ImGui::SetNextItemWidth(-FLT_MIN);
        const char* preview = (s.preset >= 0 && s.preset < (int)s.preset_names.size())
                            ? s.preset_names[s.preset].c_str() : "?";

        static ImGuiTextFilter inst_filter;                       // static: keeps its text between frames
        if (ImGui::BeginCombo("##instrument", preview, ImGuiComboFlags_HeightLarge)) {
            if (ImGui::IsWindowAppearing()) {                     // first frame the popup is open
                inst_filter.Clear();
                ImGui::SetKeyboardFocusHere();                    // focus the search box
            }
            inst_filter.Draw("##filter", -FLT_MIN);
            for (int i = 0; i < (int)s.preset_names.size(); ++i) {
                if (!inst_filter.PassFilter(s.preset_names[i].c_str())) continue;
                const bool selected = (i == s.preset);
                if (ImGui::Selectable(s.preset_names[i].c_str(), selected))
                    s.select_preset(i);
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        // ---- Channel volume ----
        static bool rst_vol = false;
        const Synth::ChannelCfg def{};
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Ch %d volume:", s.channel + 1);
        ImGui::SameLine(label_w);
        ImGui::SetNextItemWidth(-FLT_MIN);
        float cvol = s.cur().volume * 100.0f;
        if (ImGui::SliderFloat("##chvol", &cvol, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
            s.set_channel_volume(cvol / 100.0f);
        if (double_click_reset(rst_vol)) s.set_channel_volume(def.volume);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Double-click to reset to 100%%.");

        // ---- Channel pan + Mono ----
        static bool rst_pan = false;
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Ch %d pan:", s.channel + 1);
        ImGui::SameLine(label_w);

        bool mono = g_mono.load();
        const float mono_w = ImGui::GetFrameHeight() + gs.ItemInnerSpacing.x + ImGui::CalcTextSize("Mono").x;

        ImGui::BeginDisabled(mono);                                   // pan has no effect in mono
        ImGui::SetNextItemWidth(-(mono_w + gap));
        float pan = s.cur().pan * 100.0f;
        if (ImGui::SliderFloat("##pan", &pan, -100.0f, 100.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp))
            s.set_channel_pan(pan / 100.0f);
        if (double_click_reset(rst_pan)) s.set_channel_pan(def.pan);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Negative = left, positive = right.\nDouble-click to centre.");
        ImGui::EndDisabled();

        ImGui::SameLine();
        if (ImGui::Checkbox("Mono", &mono)) s.set_mono(mono);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Mono: both speakers get the same signal (pan is ignored).\nStereo: pan places each channel between left and right.");

        // ---- Velocity ----
        static bool rst_vel = false;
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Ch %d velocity:", s.channel + 1);
        ImGui::SameLine(label_w);

        const float chk_w = ImGui::GetFrameHeight() + gs.ItemInnerSpacing.x + ImGui::CalcTextSize("By height").x;
        ImGui::SetNextItemWidth(-(chk_w + gap));                  // leave room for the checkbox
        ImGui::SliderInt("##velocity", &s.cur().velocity, 1, 127, "%d", ImGuiSliderFlags_AlwaysClamp);
        if (double_click_reset(rst_vel)) s.cur().velocity = def.velocity;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Double-click to reset to %d.", def.velocity);

        ImGui::SameLine();
        ImGui::Checkbox("By height", &s.strike_velocity);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Mouse only: click lower on a piano key to play harder.\nThe slider sets the maximum.");

    }
    ImGui::EndChild();

    ImGui::Separator();
    // ---- Octave ----
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Keyboard Octave:");
    ImGui::SameLine(label_w);

    const float bw = ImGui::GetFrameHeight() * 1.5f;           // fixed width, so the row doesn't jump around
    ImGui::BeginDisabled(s.octave_shift <= -5);                // grey out at the limit
    if (ImGui::Button("-", ImVec2(bw, 0))) s.change_octave(-1);
    ImGui::EndDisabled();

    ImGui::SameLine();
    ImGui::Text("%+d", s.octave_shift);                        // +0, +1, -2 ...
    ImGui::SameLine();

    ImGui::BeginDisabled(s.octave_shift >= 5);
    if (ImGui::Button("+", ImVec2(bw, 0))) s.change_octave(+1);
    ImGui::EndDisabled();

    ImGui::SameLine();
    ImGui::TextDisabled("(lowest key: C%d)", 4 + s.octave_shift);   // base_note 60 is C4

    // ---- Hide Piano ----
    const float tog_w = std::max(ImGui::CalcTextSize("Hide").x, ImGui::CalcTextSize("Show").x) + pad;
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - tog_w));
    if (ImGui::Button(s.show_piano ? "Hide###pianotoggle" : "Show###pianotoggle", ImVec2(tog_w, 0))) {
        s.show_piano = !s.show_piano;
        if (s.show_piano) s.piano_recenter = 3;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show or hide the piano.");

    // ---- Piano ----
    if (show_piano) draw_piano(s, keys_h);

    // ---- Footer ----
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s", s.status.c_str());

    // ---- Panic (right side) ----
    const float panic_w = ImGui::CalcTextSize("Panic").x + pad;

    ImGui::SameLine(0.0f, 0.0f);
    float availWidth = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + availWidth - panic_w);

    if (ImGui::Button("Panic", ImVec2(panic_w, 0)))
        s.panic();

    ImGui::Separator();
    char dsp[32];
    std::snprintf(dsp, sizeof(dsp), "DSP %.0f%%", g_dsp_load.load() * 100.0f);
    ImGui::ProgressBar(g_dsp_load, ImVec2(-FLT_MIN, 0), dsp);
    ImGui::TextDisabled("Held notes: %d |", (int)s.held.size());
    ImGui::SameLine();
    ImGui::TextDisabled("Velocity: %d |", s.last_velocity);
    ImGui::SameLine();
    ImGui::TextDisabled("CPU: %.1f%% |", st.cpu_percent);
    ImGui::SameLine();
    ImGui::TextDisabled("Memory: %.1f MB", st.rss_mb);

    ImGui::End();
}

int main(int argc, char* argv[]) {
    std::cout << "Initializing Average Synth Software (ASS)...\n";

    // SoundFont: everything found on the system is listed in the GUI dropdown
    Synth synth;
    synth.fonts = find_soundfonts();          // system folders, then the local sf2 folder
    if (synth.fonts.empty()) {
        fs::path fallback = find_default_soundfont();
        if (!fallback.empty()) {
            std::cout << "No soundfonts found, using bundled " << fallback.string() << "\n";
            synth.fonts.push_back(fallback);
        }
    }
    std::string sf_path = pick_startup_soundfont(argc, argv, synth.fonts);
    if (sf_path.empty()) {
        std::cerr << "No .sf2 files found in the usual soundfont folders "
                     "(/usr/share/sounds/sf2, /usr/share/soundfonts, ~/.local/share/soundfonts, ~/.soundfonts)\n"
                     "or in an sf2 folder next to synth_gui.cpp, and the bundled TimGM6mb.sf2 "
                     "(also next to synth_gui.cpp) is missing.\n"
                     "You can also pass a path: ./ASSGUI /path/to/font.sf2\n";
        return 1;
    }
    g_sf = tsf_load_filename(sf_path.c_str());
    if (!g_sf || tsf_get_presetcount(g_sf) == 0) {
        std::cerr << "Could not load SoundFont (or it has no presets): " << sf_path << "\n";
        if (g_sf) tsf_close(g_sf);
        return 1;
    }
    tsf_set_output(g_sf, TSF_STEREO_INTERLEAVED, SAMPLE_RATE, 0.0f);

    for (size_t i = 0; i < synth.fonts.size(); ++i) {
        std::error_code ec;
        if (fs::equivalent(synth.fonts[i], sf_path, ec)) { synth.font_index = (int)i; break; }
    }
    synth.preset = tsf_get_presetindex(g_sf, 0, 0);
    if (synth.preset < 0) synth.preset = 0;
    synth.preset_count = tsf_get_presetcount(g_sf);
    synth.refresh_preset_name();
    synth.rebuild_preset_names();

    for (auto& c : synth.ch) c.preset = synth.preset;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        synth.apply_channels_locked();
    }

    // SDL + window
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << "\n";
        tsf_close(g_sf);
        return 1;
    }
    SDL_Window* window = SDL_CreateWindow("ASS - Average Synth Software",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 640, 420,
        SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, -1,
        SDL_RENDERER_PRESENTVSYNC | SDL_RENDERER_ACCELERATED) : nullptr;
    if (!window || !renderer) {
        std::cerr << "SDL window/renderer failed: " << SDL_GetError() << "\n";
        if (renderer) SDL_DestroyRenderer(renderer);
        if (window) SDL_DestroyWindow(window);
        SDL_Quit();
        tsf_close(g_sf);
        return 1;
    }
    SDL_SetWindowMinimumSize(window, 600, 410);

    // Dear ImGui
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;                 // don't write imgui.ini next to the binary
    ImGui::StyleColorsDark();
    ImGui_ImplSDL2_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer2_Init(renderer);

    // miniaudio playback
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format    = ma_format_f32;
    config.playback.channels  = 2;
    config.sampleRate         = SAMPLE_RATE;
    config.dataCallback       = data_callback;
    config.periodSizeInFrames = 256;          // lower latency

    ma_device device;
    if (ma_device_init(nullptr, &config, &device) != MA_SUCCESS) {
        std::cerr << "Failed to initialize audio output device.\n";
        ImGui_ImplSDLRenderer2_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        tsf_close(g_sf);
        return 1;
    }
    synth.device = &device;
    synth.apply_volume();
    ma_device_start(&device);

    std::cout << "Average Synth System Activated.\n";

    Stats stats;

    // Main loop
    bool running = true;
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ImGui_ImplSDL2_ProcessEvent(&e);

            switch (e.type) {
                case SDL_QUIT:
                    running = false;
                    break;
                case SDL_KEYDOWN:
                case SDL_KEYUP:
                    // Let ImGui keep keystrokes when a text field is active (key-ups still pass, see handle_key)
                    if (e.type == SDL_KEYDOWN && io.WantTextInput) break;
                    if (!handle_key(synth, e.key)) running = false;
                    break;
                case SDL_WINDOWEVENT:
                    // Key-up events never arrive after focus is lost, so cut the notes to avoid stuck sound
                    if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) synth.all_notes_off();
                    break;
                default:
                    break;
            }
        }
        stats.update();
        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        draw_ui(synth, stats);
        ImGui::Render();

        SDL_SetRenderDrawColor(renderer, 20, 20, 24, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), renderer);
        SDL_RenderPresent(renderer);              // vsync paces the loop
    }

    // Cleanup
    std::cout << "\nClosing...\n";
    ma_device_uninit(&device);                    // stop audio before freeing g_sf
    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    tsf_close(g_sf);

    std::cout << "Closed.\n";
    return 0;
}
