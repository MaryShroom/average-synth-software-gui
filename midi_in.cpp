#include "midi_in.h"

#include "prefs.h"
#include "synth.h"

#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>

#ifdef ASS_HAVE_MIDI
#include "RtMidi.h"
#endif

namespace {

struct Msg { uint8_t b[32]; uint8_t n; };            // up to 32 bytes: a short SysEx (the master volume message) fits

std::mutex          g_q_mutex;
std::deque<Msg>     g_queue;                  // filled by RtMidi's thread, emptied by midi_pump
uint32_t            g_wake_event = 0;
std::string         g_device;                 // the open device
std::string         g_error;
std::string         g_last;                   // text of the last message
int                 g_on_count = 0, g_off_count = 0, g_dup_on = 0, g_stray_off = 0;
std::deque<std::string> g_log;            // the last messages, as text (message monitor in Settings)
uint32_t            g_last_try = 0;           // SDL ticks of the last reconnect attempt

#ifdef ASS_HAVE_MIDI
std::unique_ptr<RtMidiIn> g_in;

void on_message(double, std::vector<unsigned char>* msg, void*) {
    if (!msg || msg->empty() || msg->size() > sizeof(Msg::b)) return;       // a long SysEx (a dump) is ignored
    Msg m{};
    m.n = (uint8_t)msg->size();
    for (size_t i = 0; i < msg->size(); ++i) m.b[i] = (*msg)[i];
    {
        std::lock_guard<std::mutex> lock(g_q_mutex);
        if (g_queue.size() < 4096) g_queue.push_back(m);
    }
    if (g_wake_event) { SDL_Event e; SDL_zero(e); e.type = g_wake_event; SDL_PushEvent(&e); }   // wake the loop (SDL_PushEvent is thread safe)
}
#endif

// "WORLDE MIDI 1:WORLDE MIDI 1 MIDI 1 20:0" -> without the trailing " 20:0" (the ALSA client and port numbers change when the device is replugged)
std::string base_name(std::string n) {
    size_t i = n.size();
    while (i > 0 && (std::isdigit((unsigned char)n[i - 1]) || n[i - 1] == ':')) --i;
    if (i < n.size() && i > 0 && n[i - 1] == ' ' && n.find(':', i) != std::string::npos) n.erase(i - 1);
    return n;
}

std::string hex2(int v) { char b[4]; std::snprintf(b, sizeof b, "%02X", v & 0xFF); return b; }

const char* note_name(int n) {
    static const char* N[12] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" };
    return N[((n % 12) + 12) % 12];
}

}  // namespace

bool midi_compiled() {
#ifdef ASS_HAVE_MIDI
    return true;
#else
    return false;
#endif
}

uint32_t midi_sdl_event() { return g_wake_event; }

void midi_init() {
    if (!g_wake_event) g_wake_event = SDL_RegisterEvents(1);
#ifdef ASS_HAVE_MIDI
    try {
        g_in = std::make_unique<RtMidiIn>(RtMidi::UNSPECIFIED, "Average Synth Software");
        g_in->ignoreTypes(false, true, true);                                  // SysEx yes (the master volume), clock and active sensing no
    } catch (RtMidiError& e) { g_error = e.getMessage();  g_in.reset(); }
#endif
}

void midi_close() {
#ifdef ASS_HAVE_MIDI
    if (g_in && g_in->isPortOpen()) { g_in->cancelCallback();  g_in->closePort(); }
#endif
    g_device.clear();
    std::lock_guard<std::mutex> lock(g_q_mutex);
    g_queue.clear();
}

void midi_shutdown() {
    midi_close();
#ifdef ASS_HAVE_MIDI
    g_in.reset();
#endif
}

std::vector<std::string> midi_ports() {
    std::vector<std::string> out;
#ifdef ASS_HAVE_MIDI
    if (!g_in) return out;
    try {
        const unsigned n = g_in->getPortCount();
        for (unsigned i = 0; i < n; ++i) {
            std::string name = g_in->getPortName(i);
            if (name.find("Midi Through") != std::string::npos) continue;      // the kernel's loop-back port, never a keyboard
            if (name.find("Average Synth Software") != std::string::npos) continue;   // our own port
            out.push_back(name);
        }
    } catch (RtMidiError& e) { g_error = e.getMessage(); }
#endif
    return out;
}

bool midi_open(const std::string& name) {
    g_error.clear();
#ifdef ASS_HAVE_MIDI
    midi_close();
    if (name.empty() || !g_in) return false;
    try {
        const unsigned n = g_in->getPortCount();
        for (unsigned i = 0; i < n; ++i) {
            const std::string full = g_in->getPortName(i);
            if (full == name || base_name(full) == base_name(name)) {
                g_in->openPort(i, "Input");
                g_in->setCallback(&on_message);
                g_device = full;
                return true;
            }
        }
        g_error = "That device is not connected.";
    } catch (RtMidiError& e) { g_error = e.getMessage(); }
#else
    (void)name;
    g_error = "This build has no MIDI support (install the ALSA development files, then run cmake again).";
#endif
    return false;
}

bool midi_connected() { return !g_device.empty(); }
const std::string& midi_device_name() { return g_device; }
const std::string& midi_error() { return g_error; }
std::string midi_last_message() { return g_last; }
void midi_counts(int& notes_on, int& notes_off) { notes_on = g_on_count;  notes_off = g_off_count; }
void midi_counts_odd(int& pressed_twice, int& released_unpressed) { pressed_twice = g_dup_on;  released_unpressed = g_stray_off; }
std::vector<std::string> midi_log() { return std::vector<std::string>(g_log.begin(), g_log.end()); }
void midi_log_clear() { g_log.clear();  g_on_count = g_off_count = g_dup_on = g_stray_off = 0; }

// MIDI notes use ids of their own in the synth's held-notes table (the computer keyboard uses scancodes, below 512)
static constexpr int MIDI_NOTE_ID = 0x10000;

void midi_handle(Synth& s, const uint8_t* m, int n) {
    if (n < 1 || !(m[0] & 0x80)) return;
    const int cmd = m[0] & 0xF0;
    const int a = n > 1 ? m[1] & 0x7F : 0, b = n > 2 ? m[2] & 0x7F : 0;
    char t[96];
    if (m[0] == 0xF0) {
        // Universal real-time SysEx "master volume": F0 7F <device> 04 01 <lsb> <msb> F7 (14 bit). Some keyboards' volume slider sends this, not CC 7.
        if (n >= 8 && m[1] == 0x7F && m[3] == 0x04 && m[4] == 0x01) {
            const float pos = std::clamp(((m[5] & 0x7F) | ((m[6] & 0x7F) << 7)) / 16383.0f, 0.0f, 1.0f);
            s.master_db = pos < 0.004f ? Synth::MASTER_DB_MIN : std::round(Synth::MASTER_DB_MIN + pos * (Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN));   // the same scale as the master fader
            s.apply_volume();
            std::snprintf(t, sizeof t, "SysEx master volume %.0f%% (%.0f dB)", pos * 100.0f, s.master_db);
        } else {
            std::snprintf(t, sizeof t, "SysEx, %d bytes (not used)", n);
        }
    } else if (cmd == 0x90 && b > 0 && n >= 3) {
        if (s.held.count(MIDI_NOTE_ID + a)) ++g_dup_on;                        // pressed again without a release in between
        s.start_note(MIDI_NOTE_ID + a, a, b);                                   // a key pressed: recorded like a computer-keyboard note
        ++g_on_count;
        std::snprintf(t, sizeof t, "Note on %s%d, velocity %d", note_name(a), a / 12 - 1, b);
    } else if ((cmd == 0x80 && n >= 3) || (cmd == 0x90 && n >= 3)) {            // note off, or a note on with velocity 0
        if (!s.held.count(MIDI_NOTE_ID + a)) ++g_stray_off;                    // a release for a key that was not down
        s.note_off(MIDI_NOTE_ID + a);
        ++g_off_count;
        std::snprintf(t, sizeof t, "Note off %s%d", note_name(a), a / 12 - 1);
    } else if (cmd == 0xE0 && n >= 3) {                                         // pitch bend, 14 bit, 8192 = centre
        const int v = a | (b << 7);
        float bend = (v - 8192) / 8192.0f;
        if (std::fabs(bend) < 0.01f) bend = 0.0f;                               // a wheel that rests a little off centre
        s.set_channel_bend(std::clamp(bend, -1.0f, 1.0f));
        std::snprintf(t, sizeof t, "Pitch bend %+.2f", bend);
    } else if (cmd == 0xB0 && n >= 3) {
        const char* what = "ignored";
        if (a == 1)       { s.set_channel_mod(b / 127.0f);              what = "modulation"; }
        else if (a == 7)  { s.set_channel_volume(b / 127.0f);           what = "volume"; }
        else if (a == 64) { s.pedal(b >= 64);                           what = "sustain pedal"; }
        else if (a == 120 || a == 123) {                                         // all sound / all notes off: let go of every key held through MIDI
            std::vector<int> ids;
            for (const auto& kv : s.held) if (kv.first >= MIDI_NOTE_ID) ids.push_back(kv.first);
            for (int id : ids) s.note_off(id);
            what = "all notes off";
        }
        std::snprintf(t, sizeof t, "CC %d = %d (%s)", a, b, what);
    } else {
        std::snprintf(t, sizeof t, "Not used (status %02X)", m[0]);                // aftertouch, program change ...
    }
    g_last = t;
    char line[160];
    std::string hex;
    for (int i = 0; i < n && i < 12; ++i) hex += (i ? " " : "") + hex2(m[i]);
    if (n > 12) hex += " ...";
    std::snprintf(line, sizeof line, "%8.3f  %s  [%s]", SDL_GetTicks() / 1000.0, t, hex.c_str());
    g_log.push_back(line);
    while (g_log.size() > 80) g_log.pop_front();
}

void midi_pump(Synth& s) {
    std::deque<Msg> got;
    {
        std::lock_guard<std::mutex> lock(g_q_mutex);
        got.swap(g_queue);
    }
    for (const Msg& m : got) midi_handle(s, m.b, m.n);

#ifdef ASS_HAVE_MIDI
    // The saved device is not open (it was unplugged, or plugged in after the start): look again every 2 seconds.
    if (!g_device.empty() || g_prefs.midi_device.empty() || !g_in) return;
    const uint32_t now = SDL_GetTicks();
    if (now - g_last_try < 2000) return;
    g_last_try = now;
    for (const std::string& p : midi_ports())
        if (base_name(p) == base_name(g_prefs.midi_device)) { midi_open(p);  break; }
#endif
}
