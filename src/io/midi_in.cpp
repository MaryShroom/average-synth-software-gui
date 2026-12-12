#include "midi_in.h"

#include "prefs.h"
#include "synth.h"
#include "notenames.h"
#include "clap_host.h"

#include <SDL.h>

#include <atomic>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <map>
#include <mutex>

#ifdef ASS_HAVE_MIDI
#include "RtMidi.h"
#endif

namespace {

struct Msg { uint8_t b[32]; uint8_t n; uint8_t port; };   // port: 0 = the keyboard, 1 = the second (control) port, which is only shown in the message log            // up to 32 bytes: a short SysEx (the master volume message) fits

std::mutex          g_q_mutex;
std::atomic<int>    g_dropped{0};             // messages thrown away because the queue was full (the GUI thread did not empty it)
std::deque<Msg>     g_queue;                  // filled by RtMidi's thread, emptied by midi_pump
uint32_t            g_wake_event = 0;
std::string         g_device;                 // the open device
std::string         g_device2;                // the open second port
std::string         g_notice;  bool g_notice_err = false;     // what the user should be told (taken by midi_take_notice)
uint32_t            g_last_try2 = 0;
std::string         g_error;
std::string         g_last;                   // text of the last message
// 14-bit controllers: CC 0..31 are the coarse (MSB) halves, CC 32..63 the fine (LSB) halves of the same controllers. The last coarse value of each is kept so a fine one can refine it.
uint8_t             g_msb[32] = {};
bool                g_msb_seen[32] = {};
std::map<int, uint32_t> g_down_at;         // MIDI note id -> SDL ticks when the key went down (for the stuck-note timeout)
int                 g_timed_out = 0;
int                 g_on_count = 0, g_off_count = 0, g_dup_on = 0, g_stray_off = 0;
std::deque<std::string> g_log;            // the last messages, as text (message monitor in Settings)
uint32_t            g_last_try = 0;           // SDL ticks of the last reconnect attempt

#ifdef ASS_HAVE_MIDI
std::unique_ptr<RtMidiIn> g_in, g_in2;           // the keyboard, and the second port (a control surface's own port: Mackie Control transport and faders)

// A full queue (the window did not run for a while) throws away only the continuous moves (wheels, bend, pressure): a lost note-off would leave a note stuck,
// so notes, program changes, the pedal and the "all notes off" family may fill the queue up to 65536 messages (about 2 MB).
bool queue_takes(const uint8_t* b, size_t queued) {
    if (queued < 4096) return true;
    const int st = b[0] & 0xF0;
    const bool keep = st == 0x80 || st == 0x90 || st == 0xC0 || (st == 0xB0 && (b[1] == 64 || b[1] >= 120));
    return keep && queued < 65536;
}

void on_message(double, std::vector<unsigned char>* msg, void* user) {
    if (!msg || msg->empty() || msg->size() > sizeof(Msg::b)) return;       // a long SysEx (a dump) is ignored
    Msg m{};
    m.n = (uint8_t)msg->size();
    m.port = user ? 1 : 0;
    for (size_t i = 0; i < msg->size(); ++i) m.b[i] = (*msg)[i];
    {
        std::lock_guard<std::mutex> lock(g_q_mutex);
        if (queue_takes(m.b, g_queue.size())) g_queue.push_back(m);  else ++g_dropped;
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


}  // namespace

bool midi_compiled() {
#ifdef ASS_HAVE_MIDI
    return true;
#else
    return false;
#endif
}

uint32_t midi_sdl_event() { return g_wake_event; }

namespace { void load_bindings(); }

void midi_init() {
    if (!g_wake_event) g_wake_event = SDL_RegisterEvents(1);
    load_bindings();
#ifdef ASS_HAVE_MIDI
    try {
        g_in = std::make_unique<RtMidiIn>(RtMidi::UNSPECIFIED, "Average Synth Software");
        g_in->ignoreTypes(false, true, true);                                  // SysEx yes (the master volume), clock and active sensing no
        g_in2 = std::make_unique<RtMidiIn>(RtMidi::UNSPECIFIED, "Average Synth Software 2");
        g_in2->ignoreTypes(false, true, true);
    } catch (RtMidiError& e) { g_error = e.getMessage();  g_in.reset();  g_in2.reset(); }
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

void midi_close2() {
#ifdef ASS_HAVE_MIDI
    if (g_in2 && g_in2->isPortOpen()) { g_in2->cancelCallback();  g_in2->closePort(); }
#endif
    g_device2.clear();
}

void midi_shutdown() {
    midi_close();  midi_close2();
#ifdef ASS_HAVE_MIDI
    g_in.reset();  g_in2.reset();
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

bool midi_open2(const std::string& name) {
    g_error.clear();
#ifdef ASS_HAVE_MIDI
    midi_close2();
    if (name.empty() || !g_in2) return false;
    if (g_in && g_in->isPortOpen() && (name == g_device || base_name(name) == base_name(g_device))) { g_error = "That is the keyboard's own port.";  return false; }
    try {
        const unsigned n = g_in2->getPortCount();
        for (unsigned i = 0; i < n; ++i) {
            const std::string full = g_in2->getPortName(i);
            if (full == name || base_name(full) == base_name(name)) {
                g_in2->openPort(i, "Input");
                g_in2->setCallback(&on_message, (void*)1);
                g_device2 = full;
                return true;
            }
        }
        g_error = "That port is not connected.";
    } catch (RtMidiError& e) { g_error = e.getMessage(); }
#else
    (void)name;
#endif
    return false;
}

bool midi_connected2() { return !g_device2.empty(); }
const std::string& midi_device2_name() { return g_device2; }
bool midi_connected() { return !g_device.empty(); }
const std::string& midi_device_name() { return g_device; }
const std::string& midi_error() { return g_error; }
std::string midi_last_message() { return g_last; }
void midi_counts(int& notes_on, int& notes_off) { notes_on = g_on_count;  notes_off = g_off_count; }
int  midi_dropped() { return g_dropped.load(); }
void midi_counts_odd(int& pressed_twice, int& released_unpressed) { pressed_twice = g_dup_on;  released_unpressed = g_stray_off; }
std::vector<std::string> midi_log() { return std::vector<std::string>(g_log.begin(), g_log.end()); }
int midi_timed_out() { return g_timed_out; }
void midi_log_clear() { g_timed_out = 0;  g_log.clear();  g_on_count = g_off_count = g_dup_on = g_stray_off = 0;  g_dropped = 0; }

// ---- tap tempo requests (the F8 key and MIDI) ----
namespace { std::vector<double> g_taps; }
double tap_clock() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void tap_request() { g_taps.push_back(tap_clock());  if (g_taps.size() > 16) g_taps.erase(g_taps.begin()); }
std::vector<double> tap_take() { std::vector<double> v;  v.swap(g_taps);  return v; }

// ---- controls: which message moves which function (MIDI learn) ----
// A "source" is a number: 0..127 = control change (CC) n, SRC_PITCHBEND, SRC_SYSEX_MASTER. g_bind[target] = the source bound to that target (-1 = none).
// A source moves at most one target. The bindings are kept in g_prefs.midi_bind (index = target, value = source, -2 = the default) and saved with the prefs.
static const char* mackie_note(int n);
namespace {
constexpr int SRC_PITCHBEND = 200, SRC_SYSEX_MASTER = 201;
constexpr int SRC_P2_BEND = 202;                          // the second port's pitch bends: a Mackie Control's faders / knobs, MIDI channel n = channel n of the synth
constexpr int SRC_P2_NOTE = 1000, SRC_P2_CC = 1200;       // + the note / controller number, on the second port
int g_bind[MT_COUNT];
void plug_unbind_source_fwd(int src);
int g_learn = -1;                                         // the target waiting for the next control message (-1 = not learning)

int default_source(int t) {
    switch (t) {
        case MT_MASTER_VOLUME:  return SRC_SYSEX_MASTER;
        case MT_CHANNEL_VOLUME: return 7;
        case MT_CHANNEL_PAN:    return 10;
        case MT_MODULATION:     return 1;
        case MT_PITCH_BEND:     return SRC_PITCHBEND;
        case MT_SUSTAIN:        return 64;
        case MT_TAP_TEMPO:      return -1;                       // none until learned
        case MT_PLAY:           return SRC_P2_NOTE + 94;         // the Mackie Control transport (SMK-25: the Play / Stop / Rec buttons)
        case MT_STOP:           return SRC_P2_NOTE + 93;
        case MT_RECORD:         return SRC_P2_NOTE + 95;
        case MT_FADERS:         return SRC_P2_BEND;
    }
    return -1;
}

void store_bindings() {
    g_prefs.midi_bind.assign(MT_COUNT, -2);
    for (int t = 0; t < MT_COUNT; ++t) if (g_bind[t] != default_source(t)) g_prefs.midi_bind[t] = g_bind[t];   // only the changes are saved
}

bool compatible(int t, int src) {                        // the faders take the second port's pitch bends and nothing else takes them
    return t == MT_FADERS ? src == SRC_P2_BEND : src != SRC_P2_BEND;
}

void bind(int t, int src) {                              // a source moves one target only
    if (src >= 0) for (int u = 0; u < MT_COUNT; ++u) if (g_bind[u] == src) g_bind[u] = -1;
    if (src >= 0) plug_unbind_source_fwd(src);
    g_bind[t] = src;
    store_bindings();
}

void load_bindings() {
    for (int t = 0; t < MT_COUNT; ++t) {
        const int v = t < (int)g_prefs.midi_bind.size() ? g_prefs.midi_bind[t] : -2;
        g_bind[t] = v == -2 ? default_source(t) : v;
    }
}

// ---- plugin parameters ----
struct PlugLearn { bool on = false;  std::string plugin, label;  uint32_t param = 0; } g_plug_learn;
bool plug_bound_to(int src) { for (const Prefs::PlugBind& b : g_prefs.plug_bind) if (b.source == src) return true;  return false; }
void plug_unbind_source(int src) {
    auto& v = g_prefs.plug_bind;
    v.erase(std::remove_if(v.begin(), v.end(), [&](const Prefs::PlugBind& b) { return b.source == src; }), v.end());
}
void plug_unbind_source_fwd(int src) { plug_unbind_source(src); }
bool plug_source_ok(int src) { return (src >= 0 && src < 128) || src == 200 || (src >= 1200 && src < 1328); }      // a CC, the pitch bend, or a CC of the second port
void plug_bind_set(const std::string& plugin, uint32_t param, const std::string& label, int src) {
    for (int u = 0; u < MT_COUNT; ++u) if (g_bind[u] == src) g_bind[u] = -1;           // a control moves one thing
    store_bindings();
    plug_unbind_source(src);
    auto& v = g_prefs.plug_bind;
    v.erase(std::remove_if(v.begin(), v.end(), [&](const Prefs::PlugBind& b) { return b.plugin == plugin && b.param == param; }), v.end());
    Prefs::PlugBind b;  b.plugin = plugin;  b.param = param;  b.label = label;  b.source = src;
    v.push_back(b);
}
// ---- soft takeover: a knob only takes over a value when it reaches it, so the value does not jump ----
// Per control and function: engaged = the knob moves the value. Not engaged until the knob is at the value (within 2 %) or has passed it
// since the last message. It lets go again when the value is changed some other way (the screen, another controller, a channel change).
struct Take { bool engaged = false, has_prev = false, has_applied = false;  float prev = 0.0f, applied = 0.0f; };
std::map<std::string, Take> g_take;
int g_take_src = 0;                                                      // the control of the message being handled (part of the key)
bool take_ok(const std::string& key, float knob, float cur) {
    if (!g_prefs.midi_takeover) return true;
    Take& t = g_take[key];
    if (t.engaged && t.has_applied && std::fabs(cur - t.applied) > 0.02f) t.engaged = false;                 // changed elsewhere
    if (!t.engaged && (std::fabs(knob - cur) <= 0.02f || (t.has_prev && (t.prev - cur) * (knob - cur) <= 0.0f))) t.engaged = true;
    t.prev = knob;  t.has_prev = true;
    return t.engaged;
}
void take_done(const std::string& key, float cur_after) { Take& t = g_take[key];  t.applied = cur_after;  t.has_applied = true; }
void take_forget() { g_take.clear(); }

// The value of a function as 0..1 (what a knob would have to be at), -1 = no soft takeover for it (springs, buttons).
float target_value(Synth& s, int t, int ch) {
    switch (t) {
        case MT_MASTER_VOLUME:  return std::clamp((s.master_db - Synth::MASTER_DB_MIN) / (Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN), 0.0f, 1.0f);
        case MT_CHANNEL_VOLUME: return s.cur().volume;
        case MT_CHANNEL_PAN:    return (s.cur().pan + 1.0f) * 0.5f;
        case MT_MODULATION:     return s.cur().mod;
        case MT_FADERS:         return ch >= 0 && ch < Synth::NUM_CHANNELS ? s.ch[ch].volume : -1.0f;
    }
    return -1.0f;
}

void plug_apply(int src, float v, std::string& what) {                   // v is 0..1: the parameter takes the same part of its range
    for (const Prefs::PlugBind& b : g_prefs.plug_bind) {
        if (b.source != src) continue;
        bool gate = true, seen = false;
        const std::string key = "p|" + std::to_string(src) + "|" + b.plugin + "|" + std::to_string(b.param);
        float cur_after = -1.0f;
        for (int k = 0; k < NUM_AUX; ++k) {
            if (clap_slot_plugin_id(k) != b.plugin) continue;
            const int i = clap_slot_param_index(k, b.param);
            const std::vector<ClapParamInfo>* ps = clap_slot_params(k);
            if (i < 0 || !ps || (size_t)i >= ps->size() || (*ps)[(size_t)i].readonly) continue;
            const ClapParamInfo& p = (*ps)[(size_t)i];
            const double span = p.max - p.min;
            if (span <= 0.0) continue;
            if (!seen) {                                                 // the first aux with the plugin tells where the value is
                seen = true;
                gate = take_ok(key, v, (float)((clap_slot_param_get(k, (size_t)i) - p.min) / span));
            }
            if (!gate) continue;
            double x = p.min + (double)std::clamp(v, 0.0f, 1.0f) * span;
            if (p.stepped) x = std::round(x);
            clap_slot_param_set(k, (size_t)i, x);
            if (cur_after < 0.0f) cur_after = (float)((clap_slot_param_get(k, (size_t)i) - p.min) / span);
        }
        if (seen && gate && cur_after >= 0.0f) take_done(key, cur_after);
        what += (what.empty() ? "  -> " : ", ") + b.label + (seen && !gate ? " (waiting for the knob to reach the value)" : "");
    }
}

void apply_target(Synth& s, int t, float v, int ch = 0) {            // v is 0..1; ch = the MIDI channel of the message (the faders)
    switch (t) {
        case MT_MASTER_VOLUME:
            s.master_db = v < 0.004f ? Synth::MASTER_DB_MIN : std::round(Synth::MASTER_DB_MIN + v * (Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN));   // the master fader's scale
            s.apply_volume();
            break;
        case MT_CHANNEL_VOLUME: s.set_channel_volume(v); break;
        case MT_CHANNEL_PAN:    s.set_channel_pan(std::fabs(v - 0.5f) < 0.01f ? 0.0f : v * 2.0f - 1.0f); break;      // the middle of the slider is the centre
        case MT_MODULATION:     s.set_channel_mod(v); break;
        case MT_PITCH_BEND: {
            float b = v * 2.0f - 1.0f;
            if (std::fabs(b) < 0.01f) b = 0.0f;                                    // a wheel that rests a little off centre
            s.set_channel_bend(std::clamp(b, -1.0f, 1.0f));
            break;
        }
        case MT_SUSTAIN:        s.pedal(v >= 0.5f); break;
        case MT_PLAY: case MT_STOP: case MT_RECORD: {                              // a press does it once; the release (and a held button's repeats) do not
            static bool down[3] = { false, false, false };
            bool& d = down[t - MT_PLAY];
            const bool now = v >= 0.5f;
            if (now && !d) {
                if (t == MT_PLAY) { if (!s.recording) s.run_action(PA_PLAY); }
                else s.run_action(t == MT_STOP ? PA_STOP : PA_RECORD);
            }
            d = now;
            break;
        }
        case MT_FADERS:         if (ch >= 0 && ch < Synth::NUM_CHANNELS) s.set_volume(ch, v);  break;
        case MT_TAP_TEMPO: {                                                       // a press taps once; the release, and a held button's repeats, do not
            static bool down = false;
            const bool now = v >= 0.5f;
            if (now && !down) tap_request();
            down = now;
            break;
        }
    }
}

void apply_bound(Synth& s, int tg, float val, int ch, std::string& what) {   // apply_target behind the soft takeover
    const float cur = target_value(s, tg, ch);
    std::string key = "t|" + std::to_string(tg) + "|" + std::to_string(g_take_src) + "|" + (tg == MT_FADERS ? std::to_string(ch) : std::string());
    bool ok = true;
    if (cur >= 0.0f) ok = take_ok(key, val, cur);
    if (ok) {
        apply_target(s, tg, val, ch);
        if (cur >= 0.0f) take_done(key, target_value(s, tg, ch));
    }
    what += (what.empty() ? "  -> " : ", ") + std::string(midi_target_name(tg)) + (ok ? "" : " (waiting for the knob to reach the value)");
}
}  // namespace

const char* midi_target_name(int t) {
    static const char* N[MT_COUNT] = { "Master volume", "Channel volume", "Channel pan", "Modulation", "Pitch bend", "Sustain pedal", "Tap tempo", "Play", "Stop", "Record", "Faders 1-8 (volumes)" };
    return t >= 0 && t < MT_COUNT ? N[t] : "?";
}
int midi_target_source(int t) { return t >= 0 && t < MT_COUNT ? g_bind[t] : -1; }
std::string midi_source_name(int src) {
    char b[64];
    if (src < 0) return "(none)";
    if (src == SRC_PITCHBEND) return "Pitch bend";
    if (src == SRC_SYSEX_MASTER) return "SysEx master volume";
    if (src == SRC_P2_BEND) return "Port 2 knobs 1-8";
    if (src >= SRC_P2_NOTE && src < SRC_P2_NOTE + 128) {
        const char* mk = mackie_note(src - SRC_P2_NOTE);
        std::snprintf(b, sizeof b, "Port 2 note %d%s%s%s", src - SRC_P2_NOTE, mk ? " (" : "", mk ? mk : "", mk ? ")" : "");
        return b;
    }
    if (src >= SRC_P2_CC && src < SRC_P2_CC + 128) { std::snprintf(b, sizeof b, "Port 2 CC %d", src - SRC_P2_CC);  return b; }
    std::snprintf(b, sizeof b, "CC %d", src);
    return b;
}
void midi_learn_start(int t) { g_learn = t;  g_plug_learn.on = false; }
void midi_learn_cancel() { g_learn = -1;  g_plug_learn.on = false; }
int  midi_learning() { return g_learn; }
void midi_bind_default(int t) { if (t >= 0 && t < MT_COUNT) bind(t, default_source(t)); }
void midi_bind_clear(int t)   { if (t >= 0 && t < MT_COUNT) bind(t, -1); }

void midi_plug_learn_start(const std::string& plugin, uint32_t param, const std::string& label) { g_learn = -1;  g_plug_learn.on = true;  g_plug_learn.plugin = plugin;  g_plug_learn.param = param;  g_plug_learn.label = label; }
bool midi_plug_learning() { return g_plug_learn.on; }
bool midi_plug_learning_for(const std::string& plugin, uint32_t param) { return g_plug_learn.on && g_plug_learn.plugin == plugin && g_plug_learn.param == param; }
int  midi_plug_source(const std::string& plugin, uint32_t param) { for (const Prefs::PlugBind& b : g_prefs.plug_bind) if (b.plugin == plugin && b.param == param) return b.source;  return -1; }
void midi_plug_clear(const std::string& plugin, uint32_t param) {
    auto& v = g_prefs.plug_bind;
    v.erase(std::remove_if(v.begin(), v.end(), [&](const Prefs::PlugBind& b) { return b.plugin == plugin && b.param == param; }), v.end());
}
std::vector<PlugMidiBind> midi_plug_list() {
    std::vector<PlugMidiBind> r;
    for (const Prefs::PlugBind& b : g_prefs.plug_bind) r.push_back({ b.plugin, b.label, b.param, b.source });
    return r;
}

// MIDI notes use ids of their own in the synth's held-notes table (the computer keyboard uses scancodes, below 512)
static constexpr int MIDI_NOTE_ID = 0x10000;

static bool bound_to(int src) { for (int tg = 0; tg < MT_COUNT; ++tg) if (g_bind[tg] == src) return true; return plug_bound_to(src); }

// 14 bit custom lanes: the last MSB (CC n) and LSB (CC n + 32) a controller sent for each lane of each channel (-1 = none yet)
static struct WideState { int msb[AUDIO_CHANNELS * NUM_CUSTOM], lsb[AUDIO_CHANNELS * NUM_CUSTOM]; WideState() { for (int& v : msb) v = -1;  for (int& v : lsb) v = -1; } } g_wide;
#define wide_msb g_wide.msb
#define wide_lsb g_wide.lsb
// The "system on" messages: GM (F0 7E <dev> 09 01|03 F7, 03 = GM level 2), Roland GS reset (F0 41 <dev> 42 12 40 00 7F 00 41 F7), Yamaha XG (F0 43 1n 4C 00 00 7E 00 F7). nullptr = not one of them.
static const char* sysex_reset_name(const uint8_t* m, int n) {
    if (n >= 6 && m[0] == 0xF0 && m[1] == 0x7E && m[3] == 0x09 && (m[4] == 0x01 || m[4] == 0x03) && m[5] == 0xF7) return m[4] == 0x01 ? "GM System On" : "GM2 System On";
    static const uint8_t GS[] = { 0xF0, 0x41, 0x00, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7 };
    if (n >= 11 && m[0] == 0xF0 && m[1] == 0x41 && std::memcmp(m + 3, GS + 3, 8) == 0) return "GS Reset";
    static const uint8_t XG[] = { 0xF0, 0x43, 0x10, 0x4C, 0x00, 0x00, 0x7E, 0x00, 0xF7 };
    if (n >= 9 && m[0] == 0xF0 && m[1] == 0x43 && (m[2] & 0xF0) == 0x10 && std::memcmp(m + 3, XG + 3, 6) == 0) return "XG System On";
    return nullptr;
}

void midi_handle(Synth& s, const uint8_t* m, int n) {
    if (n < 1 || !(m[0] & 0x80)) return;
    const int cmd = m[0] & 0xF0;
    const int a = n > 1 ? m[1] & 0x7F : 0, b = n > 2 ? m[2] & 0x7F : 0;
    char t[112];
    int src = -1;  float val = 0.0f;                       // a control message: which source, value 0..1
    const int mch = m[0] & 0x0F;                                                      // the MIDI channel of the message
    const int target = (g_prefs.midi_follow_ch && mch < Synth::NUM_CHANNELS) ? mch : -1;   // Settings > MIDI "follow the MIDI channel": the same channel number of the synth (-1 = the selected one)
    const int nid = MIDI_NOTE_ID + (target >= 0 ? target * 128 : 0) + a;                // each channel keeps its own held keys
    if (m[0] == 0xF0) {
        // Universal real-time SysEx "master volume": F0 7F <device> 04 01 <lsb> <msb> F7 (14 bit). Some keyboards' volume slider sends this, not CC 7.
        if (n >= 8 && m[1] == 0x7F && m[3] == 0x04 && m[4] == 0x01) {
            val = std::clamp(((m[5] & 0x7F) | ((m[6] & 0x7F) << 7)) / 16383.0f, 0.0f, 1.0f);
            src = SRC_SYSEX_MASTER;
            std::snprintf(t, sizeof t, "SysEx master volume %.0f%%", val * 100.0f);
        } else if (const char* sys = sysex_reset_name(m, n)) {
            // GM / GS / XG "system on": what the keyboard's GM ON, GS ON and XG ON keys send. Every key held through MIDI is let go and the controllers of every channel go back to rest
            // (bend centre, modulation 0, expression full, pedal up, pressure 0). Programs, volumes and effects stay as they are, so a project is not lost.
            std::vector<int> ids;
            for (const auto& kv : s.held) if (kv.first >= MIDI_NOTE_ID) ids.push_back(kv.first);
            s.set_sostenuto(false);  for (int id : ids) { s.note_off(id);  g_down_at.erase(id); }
            for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
                s.set_bend(c, 0.0f);  s.set_mod(c, 0.0f);  s.set_expression(c, 1.0f);  s.set_sustain(c, false);  s.set_snd(c, SND_PRESSURE, 0.0f);
            }
            std::snprintf(t, sizeof t, "SysEx %s (all keys let go, controllers reset on all channels)", sys);
        } else {
            std::snprintf(t, sizeof t, "SysEx, %d bytes (not used)", n);
        }
    } else if (cmd == 0x90 && b > 0 && n >= 3) {
        if (s.held.count(nid)) ++g_dup_on;                        // pressed again without a release in between
        s.start_note(nid, a, b, target);                                   // a key pressed: recorded like a computer-keyboard note
        g_down_at[nid] = SDL_GetTicks();
        ++g_on_count;
        std::snprintf(t, sizeof t, "Note on %s, velocity %d", notenames::name(a), b);
    } else if ((cmd == 0x80 && n >= 3) || (cmd == 0x90 && n >= 3)) {            // note off, or a note on with velocity 0
        if (!s.held.count(nid)) ++g_stray_off;                    // a release for a key that was not down
        s.note_off(nid);
        g_down_at.erase(nid);
        ++g_off_count;
        std::snprintf(t, sizeof t, "Note off %s", notenames::name(a));
    } else if (cmd == 0xE0 && n >= 3) {                                         // pitch bend, 14 bit, 8192 = centre
        val = (a | (b << 7)) / 16383.0f;
        src = SRC_PITCHBEND;
        std::snprintf(t, sizeof t, "Pitch bend %+.2f", (val - 0.5f) * 2.0f);
    } else if (cmd == 0xB0 && n >= 3) {
        if (a < 32) { g_msb[a] = (uint8_t)b;  g_msb_seen[a] = true; }
        const int wl = (a >= 33 && a < 64 && g_learn < 0) ? s.custom_lane_of_cc(s.channel, a - 32) : -1;          // the LSB of a 14 bit custom lane is not a fine half for the bindings: the lane takes it
        const bool is_wlsb = wl >= 0 && s.ch[s.channel].custom_wide[wl] && !bound_to(a);
        const bool fine = a >= 33 && a < 64 && a != 38 && g_msb_seen[a - 32] && !bound_to(a) && g_learn < 0 && !is_wlsb;      // (CC 32 is the bank LSB, CC 38 the RPN data LSB: not fine halves)
        if (fine) {                                                              // the fine half of a 14-bit controller: the same control as its coarse half, with the finer value
            const int cc = a - 32, v14 = (g_msb[cc] << 7) | b;
            if (cc == 5) g_ch_portafine[s.channel] = b;                          // glide time: the fine part (1/128 of a step)
            else if (cc == 2) s.set_breath(s.channel, v14 / 16383.0f);                // breath is hard-wired; the others go to what CC cc is bound to
            else { src = cc;  val = v14 / 16383.0f; }
            std::snprintf(t, sizeof t, "CC %d = %d (fine half of CC %d: 14 bit value %d of 16383)", a, b, cc, v14);
        } else if (a == 120 || a == 123) {                                             // all sound / all notes off: let go of every key held through MIDI
            std::vector<int> ids;
            for (const auto& kv : s.held) if (kv.first >= MIDI_NOTE_ID) ids.push_back(kv.first);
            s.set_sostenuto(false);  for (int id : ids) { s.note_off(id);  g_down_at.erase(id); }
            std::snprintf(t, sizeof t, "CC %d = %d (all notes off)", a, b);
        } else if (a == 121) {                                                  // reset all controllers (the selected channel): bend centre, mod 0, expression full, pedal up, pressure 0
            s.set_bend(s.channel, 0.0f);  s.set_mod(s.channel, 0.0f);  s.set_expression(s.channel, 1.0f);  s.set_sustain(s.channel, false);  s.set_snd(s.channel, SND_PRESSURE, 0.0f);
            std::snprintf(t, sizeof t, "CC 121 = %d (reset all controllers of channel %d)", b, s.channel + 1);
        } else if (a == 84 && g_learn < 0 && !bound_to(a)) {                    // portamento control: the next note glides from this key (once)
            audio_set_porta_from(s.channel, b);
            std::snprintf(t, sizeof t, "CC 84 = %d (the next note on channel %d glides from %s)", b, s.channel + 1, notenames::name(b));
        } else if ((a == 2 || a == 65 || a == 5 || a == 68) && g_learn < 0 && !bound_to(a)) {          // breath, portamento on / off, glide time and the legato footswitch (of the selected channel)
            if (a == 2) { s.set_breath(s.channel, b / 127.0f);  std::snprintf(t, sizeof t, "CC 2 = %d (breath of channel %d)", b, s.channel + 1); }
            else if (a == 68) { s.set_portalegato(s.channel, b >= 64);  std::snprintf(t, sizeof t, "CC 68 = %d (legato portamento %s on channel %d)", b, b >= 64 ? "on" : "off", s.channel + 1); }
            else if (a == 65) { s.set_porta(s.channel, b >= 64);  std::snprintf(t, sizeof t, "CC 65 = %d (portamento %s on channel %d)", b, b >= 64 ? "on" : "off", s.channel + 1); }
            else { s.set_portatime(s.channel, b);  std::snprintf(t, sizeof t, "CC 5 = %d (glide time %.0f ms on channel %d)", b, porta_seconds(b) * 1000.0f, s.channel + 1); }
        } else if ((a == 8 || a == 66 || a == 67) && g_learn < 0 && !bound_to(a)) {                 // balance (= the pan of the selected channel), sostenuto and soft pedal
            if (a == 8) { const float x = (b - 64) / 63.0f;  s.set_channel_pan(std::fabs(x) < 0.02f ? 0.0f : std::clamp(x, -1.0f, 1.0f));  std::snprintf(t, sizeof t, "CC 8 = %d (balance / pan of channel %d)", b, s.channel + 1); }
            else if (a == 66) { s.set_sostenuto(b >= 64);  std::snprintf(t, sizeof t, "CC 66 = %d (sostenuto %s on channel %d)", b, b >= 64 ? "down" : "up", s.channel + 1); }
            else { s.set_soft(b >= 64);  std::snprintf(t, sizeof t, "CC 67 = %d (soft pedal %s: new notes softer)", b, b >= 64 ? "down" : "up"); }
        } else if ((a == 91 || (a >= 92 && a <= 95)) && g_learn < 0 && !bound_to(a)) {              // effect depths as the channel's send to the aux bus of that kind
            const int want = a == 91 ? AUXT_REVERB : a == 93 ? AUXT_CHORUS : a == 92 ? AUXT_GEN0 + fx::GEN_TREMOLO : a == 94 ? AUXT_GEN0 + fx::GEN_FLANGER : AUXT_GEN0 + fx::GEN_PHASER;
            static const char* KIND[5] = { "Reverb", "Tremolo", "Chorus", "Celeste (Flanger)", "Phaser" };
            FxSettings fxs;  fx_get(fxs);
            int k = -1;  for (int j = 0; j < NUM_AUX && k < 0; ++j) if (fxs.aux[j].active() && fxs.aux[j].type == want) k = j;
            if (k >= 0) { g_ch_send[s.channel][k] = b / 127.0f;  std::snprintf(t, sizeof t, "CC %d = %d (%s send of channel %d: aux %d)", a, b, KIND[a - 91], s.channel + 1, k + 1); }
            else std::snprintf(t, sizeof t, "CC %d = %d (no %s aux bus on: not used)", a, b, KIND[a - 91]);
        } else if (a >= 71 && a <= 74 && g_learn < 0 && !bound_to(a)) {                    // sound controllers (WASTE): resonance, release, attack, brightness
            static const int KIND[4] = { SND_RES, SND_RELEASE, SND_ATTACK, SND_BRIGHT };
            static const char* NAME[4] = { "resonance", "release time", "attack time", "brightness" };
            const float x = std::clamp((b - 64) / 63.0f, -1.0f, 1.0f);
            s.set_snd(s.channel, KIND[a - 71], std::fabs(x) < 0.02f ? 0.0f : x);
            std::snprintf(t, sizeof t, "CC %d = %d (%s of channel %d, WASTE)", a, b, NAME[a - 71], s.channel + 1);
        } else if (g_learn < 0 && a >= 32 && a < 64 && !bound_to(a) && s.custom_lane_of_cc(s.channel, a - 32) >= 0 && s.ch[s.channel].custom_wide[s.custom_lane_of_cc(s.channel, a - 32)]) {   // the LSB of a 14 bit custom lane
            const int li = s.custom_lane_of_cc(s.channel, a - 32);
            const int ci = s.channel * NUM_CUSTOM + li;
            wide_lsb[ci] = b;
            if (wide_msb[ci] >= 0) s.set_custom(s.channel, li, (wide_msb[ci] << 7) | b);                  // (the MSB comes first: until it has, the LSB has nothing to refine)
            std::snprintf(t, sizeof t, "CC %d = %d (LSB of 14 bit lane %d of channel %d)", a, b, li + 1, s.channel + 1);
        } else if (g_learn < 0 && !bound_to(a) && s.custom_lane_of_cc(s.channel, a) >= 0) {       // a custom lane of the selected channel has this number
            const int li = s.custom_lane_of_cc(s.channel, a);
            if (s.ch[s.channel].custom_wide[li]) {                                                    // 14 bit: this is the MSB, with the last LSB the controller sent
                const int ci = s.channel * NUM_CUSTOM + li;
                wide_msb[ci] = b;
                s.set_custom(s.channel, li, (b << 7) | std::max(wide_lsb[ci], 0));
            } else s.set_custom(s.channel, li, b);
            std::snprintf(t, sizeof t, "CC %d = %d (custom lane %d of channel %d: %s)", a, b, li + 1, s.channel + 1, custom_target_name(s.ch[s.channel].custom_target[li]));
        } else {
            src = a;  val = b / 127.0f;
            std::snprintf(t, sizeof t, "CC %d = %d", a, b);
        }
    } else if ((cmd == 0xD0 && n >= 2) || (cmd == 0xA0 && n >= 3)) {                      // channel pressure, or key pressure (the last one wins)
        const int pv = cmd == 0xD0 ? a : b;
        s.set_snd(s.channel, SND_PRESSURE, pv / 127.0f);
        std::snprintf(t, sizeof t, "Pressure %d (vibrato of channel %d, WASTE)", pv, s.channel + 1);
    } else {
        std::snprintf(t, sizeof t, "Not used (status %02X)", m[0]);             // aftertouch, program change ...
    }

    if (src >= 0) {
        std::string what;
        if (g_plug_learn.on) {                                                         // MIDI learn of a plugin parameter
            if (plug_source_ok(src)) {
                plug_bind_set(g_plug_learn.plugin, g_plug_learn.param, g_plug_learn.label, src);
                what = "  learned: " + g_plug_learn.label + " = " + midi_source_name(src);
                g_plug_learn.on = false;
            } else what = "  (not for a plugin parameter)";
        } else if (g_learn >= 0 && !compatible(g_learn, src)) {
            what = "  (not for " + std::string(midi_target_name(g_learn)) + ")";
        } else if (g_learn >= 0) {                                                     // MIDI learn: this message becomes the control of the waiting function
            bind(g_learn, src);
            what = std::string("  learned: ") + midi_target_name(g_learn) + " = " + midi_source_name(src);
            g_learn = -1;
        } else {
            g_take_src = src;
            for (int tg = 0; tg < MT_COUNT; ++tg)
                if (g_bind[tg] == src) apply_bound(s, tg, val, 0, what);
            if (plug_bound_to(src)) plug_apply(src, val, what);
            if (what.empty()) what = "  (not assigned)";
        }
        size_t k = std::strlen(t);
        std::snprintf(t + k, sizeof t - k, "%s", what.c_str());
    }
    g_last = t;
    char line[200];
    std::string hex;
    for (int i = 0; i < n && i < 12; ++i) hex += (i ? " " : "") + hex2(m[i]);
    if (n > 12) hex += " ...";
    std::snprintf(line, sizeof line, "%8.3f  %s  [%s]", SDL_GetTicks() / 1000.0, t, hex.c_str());
    g_log.push_back(line);
    while (g_log.size() > 80) g_log.pop_front();
}

// What the second port sends, as text in the message log (nothing else happens with it yet). The notes and pitch bends of a Mackie Control surface get their names.
static const char* mackie_note(int n) {
    static char b[32];
    if (n >= 0 && n < 8)    { std::snprintf(b, sizeof b, "Rec / Rdy track %d", n + 1);  return b; }
    if (n >= 104 && n < 112) { std::snprintf(b, sizeof b, "fader %d touch", n - 103);  return b; }
    switch (n) {
        case 91: return "Rewind";   case 92: return "Fast forward";  case 93: return "Stop";  case 94: return "Play";  case 95: return "Record";
        case 96: return "Cursor up";  case 97: return "Cursor down";  case 98: return "Cursor left";  case 99: return "Cursor right";
    }
    return nullptr;
}

void midi_handle_second(Synth& s, const uint8_t* m, int n) {
    if (n < 1 || !(m[0] & 0x80)) return;
    const int cmd = m[0] & 0xF0, ch = m[0] & 0x0F, a = n > 1 ? m[1] & 0x7F : 0, b = n > 2 ? m[2] & 0x7F : 0;
    char t[160];
    int src = -1;  float val = 0.0f;                       // a control message: which source, value 0..1
    if (cmd == 0x80 || cmd == 0x90) {
        const bool on = cmd == 0x90 && b > 0;
        src = SRC_P2_NOTE + a;  val = on ? 1.0f : 0.0f;
        const char* mk = mackie_note(a);
        std::snprintf(t, sizeof t, "Port 2: note %s %d%s%s%s", on ? "on" : "off", a, mk ? " (Mackie Control: " : "", mk ? mk : "", mk ? ")" : "");
    } else if (cmd == 0xE0) {
        const int v = (a | (b << 7)) - 8192;
        src = SRC_P2_BEND;  val = (a | (b << 7)) / 16383.0f;
        std::snprintf(t, sizeof t, "Port 2: pitch bend channel %d = %d (Mackie Control: fader %d)", ch + 1, v, ch + 1);
    } else if (cmd == 0xB0) { src = SRC_P2_CC + a;  val = b / 127.0f;  std::snprintf(t, sizeof t, "Port 2: CC %d = %d (channel %d)", a, b, ch + 1); }
    else if (cmd == 0xD0) std::snprintf(t, sizeof t, "Port 2: pressure %d (channel %d)", a, ch + 1);
    else if (cmd == 0xC0) std::snprintf(t, sizeof t, "Port 2: program %d (channel %d)", a, ch + 1);
    else std::snprintf(t, sizeof t, "Port 2: status %02X", m[0]);
    if (src >= 0) {
        std::string what;
        if (g_plug_learn.on) {                                                       // MIDI learn of a plugin parameter: a knob (CC) of the second port
            if (plug_source_ok(src) && src >= SRC_P2_CC) {
                plug_bind_set(g_plug_learn.plugin, g_plug_learn.param, g_plug_learn.label, src);
                what = "  learned: " + g_plug_learn.label + " = " + midi_source_name(src);
                g_plug_learn.on = false;
            } else if (cmd != 0x80 && cmd != 0x90) what = "  (not for a plugin parameter)";
        } else if (g_learn >= 0 && !compatible(g_learn, src)) {
            what = "  (not for " + std::string(midi_target_name(g_learn)) + ")";
        } else if (g_learn >= 0) {                                                   // MIDI learn: a button or knob of the second port
            if (!(cmd == 0x90 || cmd == 0x80) || val > 0.0f) {                       // (a button's release does not count)
                bind(g_learn, src);
                what = std::string("  learned: ") + midi_target_name(g_learn) + " = " + midi_source_name(src);
                g_learn = -1;
            }
        } else {
            g_take_src = src;
            for (int tg = 0; tg < MT_COUNT; ++tg)
                if (g_bind[tg] == src) apply_bound(s, tg, val, ch, what);
            if (plug_bound_to(src)) plug_apply(src, val, what);
        }
        size_t k = std::strlen(t);
        std::snprintf(t + k, sizeof t - k, "%s", what.c_str());
    }
    char line[220];
    std::string hex;
    for (int i = 0; i < n && i < 12; ++i) hex += (i ? " " : "") + hex2(m[i]);
    std::snprintf(line, sizeof line, "%8.3f  %s  [%s]", SDL_GetTicks() / 1000.0, t, hex.c_str());
    g_log.push_back(line);
    while (g_log.size() > 80) g_log.pop_front();
}

std::string midi_take_notice(bool& error) {
    std::string n;  n.swap(g_notice);
    error = g_notice_err;  g_notice_err = false;
    return n;
}

void midi_pump(Synth& s) {
    std::deque<Msg> got;
    {
        std::lock_guard<std::mutex> lock(g_q_mutex);
        got.swap(g_queue);
    }
    for (const Msg& m : got) { if (m.port) midi_handle_second(s, m.b, m.n);  else midi_handle(s, m.b, m.n); }

    // Stuck-note timeout (Settings > MIDI, off by default): a keyboard that loses a note-off when many keys come up together leaves that note sounding until the key is pressed again.
    if (g_prefs.midi_hold_max_s > 0 && !g_down_at.empty()) {
        const uint32_t t = SDL_GetTicks(), lim = (uint32_t)g_prefs.midi_hold_max_s * 1000u;
        for (auto it = g_down_at.begin(); it != g_down_at.end(); ) {
            if (t - it->second < lim) { ++it; continue; }
            if (s.held.count(it->first)) { s.note_off(it->first);  ++g_timed_out; }
            it = g_down_at.erase(it);
        }
    }       // (the keys that are down stay listed with the timeout off too: a controller that disappears lets go of them, see below)

#ifdef ASS_HAVE_MIDI
    const uint32_t now = SDL_GetTicks();
    // An open device that is gone (unplugged, or a battery controller switched off) leaves a dead connection: nothing arrives, and nothing reopens it, because the program
    // thinks it is still open. Every 2 seconds look for its name in the port list; when it is missing, close it (and let go of its keys), so the lookup below opens it again when it returns.
    static uint32_t last_alive = 0;
    if ((!g_device.empty() || !g_device2.empty()) && now - last_alive >= 2000) {
        last_alive = now;
        const std::vector<std::string> ports = midi_ports();
        auto present = [&](const std::string& dev) { for (const std::string& p : ports) if (p == dev || base_name(p) == base_name(dev)) return true;  return false; };
        if (!g_device.empty() && !present(g_device)) {
            for (const auto& kv : g_down_at) if (s.held.count(kv.first)) s.note_off(kv.first);
            g_down_at.clear();
            g_notice = "MIDI controller disconnected: " + base_name(g_device);  g_notice_err = true;
            midi_close();
        }
        if (!g_device2.empty() && !present(g_device2)) { g_notice = "MIDI second port disconnected: " + base_name(g_device2);  g_notice_err = true;  midi_close2(); }
    }
    // The saved device is not open (it was unplugged, or plugged in after the start): look again every 2 seconds.
    if (g_device.empty() && !g_prefs.midi_device.empty() && g_in && now - g_last_try >= 2000) {
        g_last_try = now;
        for (const std::string& p : midi_ports())
            if (base_name(p) == base_name(g_prefs.midi_device)) { if (midi_open(p) && now > 5000) { g_notice = "MIDI controller connected: " + base_name(p);  g_notice_err = false; }  break; }
    }
    // The same for the second port, once the keyboard itself is open (the two names must differ).
    if (g_device2.empty() && !g_prefs.midi_device2.empty() && g_in2 && now - g_last_try2 >= 2000) {
        g_last_try2 = now;
        for (const std::string& p : midi_ports())
            if (base_name(p) == base_name(g_prefs.midi_device2)) { if (midi_open2(p) && now > 5000) { g_notice = "MIDI second port connected: " + base_name(p);  g_notice_err = false; }  break; }
    }
#endif
}
