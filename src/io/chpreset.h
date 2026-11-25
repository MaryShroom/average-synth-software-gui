// Channel presets: the settings of one channel as a named plain-text file in <config dir>/chpresets/ (~/.config/average-synth-software/chpresets/),
// one file per preset, <name>.chpreset. They live in the program's config, not in a project, so a favourite channel set-up fits any project.
//
//   # Average Synth Software channel preset
//   chpreset 1
//   channel bank=0 program=24 volume=0.8 gain=0 expression=1 pan=0 velocity=102 mono=0 transpose=0 tune=0 bend_range=2 bright=0 resonance=0 release=0 attack=0 reverb=0.2 chorus=0 breath=1 porta=0 glide=64 legato=0
//   ceq on=1 bands=5
//   ceqband 1 type=1 freq=100 gain=3 q=0.71
//
// What is in a preset: the instrument (as a bank and a program: the soundfont itself is not stored), volume, gain, expression, pan, velocity, mono,
// transpose, tune, bend range, the four Sound settings (WASTE), breath, portamento on / off and the glide time (not Pressure: it follows the key, it is not a setting), the Rev / Cho sends and the channel's equalizer. What is not: notes, recorded lanes,
// mute, solo, sustain, modulation, the channel's name. A channel with its own sounds (Sampler tab) saves them as part of the instrument: "sampler" and "szone" lines
// (the settings, the key / velocity ranges and the file names; the sound files stay in the samples folder). Loading can skip the instrument ("Apply instrument" off) and the effects (the sends and the
// equalizer: "Keep effects" on). Header-only, no ImGui.
#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "audio.h"
#include "eqpreset.h"
#include "fx.h"
#include "prefs.h"
#include "synth.h"

namespace chp {

namespace fs = std::filesystem;
inline const char* EXT = ".chpreset";

struct Preset {
    int   bank = -1, program = -1;                 // the instrument (-1: none known)
    float volume = 1.0f, gain_db = 0.0f, expression = 1.0f, pan = 0.0f;
    int   velocity = 102;
    bool  mono = false;
    int   transpose = 0, tune = 0, bend_range = 2;
    // the performance settings of the channel: breath (CC 2, 1 = open), portamento on / off (CC 65) and the glide time (CC 5, a MIDI value 0..127). A preset file from before these existed
    // has no such keys: has_perf is false and loading it leaves them alone (Default and the factory presets set them to their defaults).
    bool  has_perf = true;
    float breath = 1.0f;
    float breath_bright = 0.0f;  bool oneshot = false;
    bool  porta = false;
    int   portatime = 64;
    bool  portalegato = false;                     // portamento only between overlapping keys (the held note slides, no new attack)
    float sfsend = 0.0f;                           // trim of the soundfont's own reverb / chorus sends, -1..+1
    // the custom CC lanes of the channel (the CC number and the target of each; the lane data is the song's and is not part of a preset). A preset file from before these existed
    // has none: has_cust is false and loading it leaves the lanes alone.
    bool  has_cust = false;
    int   custom_cc[NUM_CUSTOM] = { -1, -1, -1, -1, -1, -1, -1, -1 };
    int   custom_target[NUM_CUSTOM] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    bool  custom_wide[NUM_CUSTOM]   = {};                 // 14 bit lanes
    float snd[4] = { 0, 0, 0, 0 };                 // brightness, resonance, release, attack
    float send[NUM_AUX] = {};                      // the sends to aux 1..4 (aux 1 / 2 are the reverb / chorus of a default setup)
    int   send_pre = 0;                            // bit k: the send to aux k is taken before the fader
    fx::EqParams eq;                               // the channel equalizer (its on flag is part of the preset)
    bool  has_smp = false;                         // the channel plays its own sounds (the Sampler tab): they are part of the instrument. The sound files stay in the samples folder, the preset keeps their names.
    Synth::SampleCfg smp;
};

inline fs::path dir() { return prefs_config_dir() / "chpresets"; }
inline fs::path file_of(const std::string& name) { return dir() / (name + EXT); }
inline bool exists(const std::string& name) { std::error_code ec;  return fs::exists(file_of(name), ec); }

// A name that is safe as a file name (the same rules as the equalizer presets, without the ".chpreset" ending).
inline std::string clean_name(const std::string& in) {
    std::string t = eqp::clean_name(in);
    if (t.size() > 9 && t.compare(t.size() - 9, 9, EXT) == 0) { t.resize(t.size() - 9);  t = eqp::clean_name(t); }
    return t;
}

// What channel c is now.
inline Preset capture(Synth& s, int c) {
    Preset p;
    if (s.ch[c].want_bank < 0) s.remember_instrument(c);                   // the instrument it plays now is the one to keep
    p.bank = s.ch[c].want_bank;  p.program = s.ch[c].want_prog;
    p.volume = s.ch[c].volume;  p.gain_db = s.ch[c].gain_db;  p.expression = s.ch[c].expression;  p.pan = g_ch_pan[c].load();
    p.velocity = s.ch[c].velocity;  p.mono = g_ch_mono[c].load();
    p.transpose = s.ch[c].transpose;  p.tune = s.ch[c].tune;  p.bend_range = s.ch[c].bend_range;
    for (int k = 0; k < 4; ++k) p.snd[k] = s.ch[c].snd[k];
    p.sfsend = s.ch[c].sfsend;
    p.breath = s.ch[c].breath;  p.breath_bright = s.ch[c].breath_bright;  p.oneshot = s.ch[c].oneshot;  p.porta = s.ch[c].porta;  p.portatime = s.ch[c].portatime;  p.portalegato = s.ch[c].portalegato;
    p.has_cust = true;  for (int i = 0; i < NUM_CUSTOM; ++i) { p.custom_cc[i] = s.ch[c].custom_cc[i];  p.custom_target[i] = s.ch[c].custom_target[i];  p.custom_wide[i] = s.ch[c].custom_wide[i]; }
    for (int k = 0; k < NUM_AUX; ++k) { p.send[k] = g_ch_send[c][k].load();  if (g_ch_send_pre[c][k].load()) p.send_pre |= 1 << k; }
    FxSettings f;  fx_get(f);
    p.eq = f.ch_eq[c];
    if (!s.ch[c].smp.zones.empty()) { p.has_smp = true;  p.smp = s.ch[c].smp; }
    return p;
}

// The sampler part of a preset (it goes with the instrument): a preset with sounds replaces the channel's sounds and settings; a preset with a soundfont instrument
// and no sounds switches the channel's sampler off (its sounds stay in the Sampler tab); a preset with neither (Default) leaves the channel's sampler alone.
inline void apply_sampler(Synth& s, int c, const Preset& p) {
    if (p.has_smp) {
        s.ch[c].smp = p.smp;
        if ((int)s.ch[c].smp.zones.size() > Synth::MAX_ZONES) s.ch[c].smp.zones.resize(Synth::MAX_ZONES);
        s.samp_rt[c].clear();
        s.apply_sample(c);
    } else if (p.bank >= 0 && s.ch[c].smp.on) {
        s.ch[c].smp.on = false;
        s.apply_sample(c);
    }
}

// Puts a preset on channel c. Returns a note for the status line ("" = all applied); the instrument is left alone when this soundfont lacks it.
inline std::string apply(Synth& s, int c, const Preset& p, bool apply_instrument, bool keep_effects) {
    std::string note;
    if (apply_instrument && p.bank >= 0) {
        const int idx = s.resolve_instrument(p.bank, p.program);
        if (idx >= 0) { if (s.channel != c) s.select_channel(c);  s.select_preset(idx); }
        else note = "the instrument is not in this soundfont, the channel keeps its own";
    }
    if (apply_instrument) apply_sampler(s, c, p);
    s.set_volume(c, p.volume);  s.set_gain_db(c, p.gain_db);  s.set_expression(c, p.expression);
    s.ch[c].velocity = std::clamp(p.velocity, 1, 127);
    s.set_pan(c, p.pan);  s.set_mono(c, p.mono);
    s.set_transpose(c, p.transpose);  s.set_tune(c, p.tune);  s.set_bend_range(c, p.bend_range);
    for (int k = 0; k < 4; ++k) s.set_snd(c, k, p.snd[k]);
    s.set_sfsend(c, p.sfsend);
    if (p.has_perf) { s.set_breath(c, p.breath);  s.set_breath_bright(c, p.breath_bright);  s.set_oneshot(c, p.oneshot);  s.set_porta(c, p.porta);  s.set_portatime(c, p.portatime);  s.set_portalegato(c, p.portalegato); }
    if (p.has_cust) for (int i = 0; i < NUM_CUSTOM; ++i) { s.set_custom_assign(c, i, p.custom_cc[i], p.custom_target[i]);  s.set_custom_wide(c, i, p.custom_wide[i]); }       // (a lane with data keeps how it was: its values would change meaning)       // (after the knobs: a target that lets go goes back to its knob)
    if (!keep_effects) {
        for (int k = 0; k < NUM_AUX; ++k) { g_ch_send[c][k] = std::clamp(p.send[k], 0.0f, 1.0f);  g_ch_send_pre[c][k] = (p.send_pre >> k & 1) != 0; }
        FxSettings f;  fx_get(f);
        f.ch_eq[c] = p.eq;  f.ch_eq[c].clamp();
        fx_set(f);
    }
    return note;
}

inline std::string to_text(const Preset& p) {
    std::ostringstream o;
    o << "# Average Synth Software channel preset\nchpreset 1\n";
    o << "channel bank=" << p.bank << " program=" << p.program << " volume=" << p.volume << " gain=" << p.gain_db << " expression=" << p.expression
      << " pan=" << p.pan << " velocity=" << p.velocity << " mono=" << (p.mono ? 1 : 0) << " transpose=" << p.transpose << " tune=" << p.tune
      << " bend_range=" << p.bend_range << " bright=" << p.snd[SND_BRIGHT] << " resonance=" << p.snd[SND_RES] << " release=" << p.snd[SND_RELEASE]
      << " attack=" << p.snd[SND_ATTACK] << " sfsend=" << p.sfsend << " reverb=" << p.send[0] << " chorus=" << p.send[1]
      << " send3=" << p.send[2] << " send4=" << p.send[3] << " sendpre=" << p.send_pre;
    if (p.has_perf) o << " breath=" << p.breath << " breathbright=" << p.breath_bright << (p.oneshot ? " oneshot=1" : "") << " porta=" << (p.porta ? 1 : 0) << " glide=" << p.portatime << " legato=" << (p.portalegato ? 1 : 0);
    if (p.has_cust) { o << " custom=1";  for (int i = 0; i < NUM_CUSTOM; ++i) if (p.custom_cc[i] >= 0 || p.custom_target[i] != 0) o << " cust" << i << "=" << p.custom_cc[i] << " cust" << i << "t=" << p.custom_target[i] << (p.custom_wide[i] ? " cust" + std::to_string(i) + "w=1" : std::string()); }
    o << "\n";
    if (p.has_smp) {
        const Synth::SampleCfg& k = p.smp;
        o << "sampler on=" << (k.on ? 1 : 0) << " mode=" << k.shift << " a=" << k.attack << " d=" << k.decay << " s=" << k.sustain << " r=" << k.release << " fc=" << k.cutoff << " fq=" << k.reso
          << " fa=" << k.fenv << " fd=" << k.fdec << " pa=" << k.penv << " pd=" << k.pdec << " fm=" << (k.formant ? 1 : 0) << "\n";
        for (const Synth::SampleZoneCfg& z : k.zones)
            o << "szone root=" << z.root << " fine=" << z.fine << " st=" << z.start << " en=" << z.end << " loop=" << (z.loop ? 1 : 0) << " ls=" << z.loop_start << " le=" << z.loop_end
              << " gain=" << z.gain << " scale=" << z.scale << " lo=" << z.lo << " hi=" << z.hi << " vlo=" << z.vlo << " vhi=" << z.vhi << " file=" << z.file << "\n";     // (file last: a name may hold spaces)
    }
    o << "ceq on=" << (p.eq.on ? 1 : 0) << " bands=" << p.eq.bands << "\n";
    for (int i = 0; i < p.eq.bands; ++i) {
        const fx::EqBand& b = p.eq.b[i];
        o << "ceqband " << (i + 1) << " type=" << b.type << " freq=" << b.freq << " gain=" << b.gain << " q=" << b.q << "\n";
    }
    return o.str();
}

inline std::map<std::string, double> read_pairs(std::istringstream& ls) {
    std::map<std::string, double> m;
    std::string kv;
    while (ls >> kv) {
        const size_t eq = kv.find('=');
        if (eq == 0 || eq == std::string::npos) continue;
        char* endp = nullptr;
        const double d = std::strtod(kv.c_str() + eq + 1, &endp);
        if (endp == kv.c_str() + eq + 1 || !(d == d)) continue;
        m[kv.substr(0, eq)] = d;
    }
    return m;
}

// Reads a preset; false (and msg) when the text is not one. Unknown keys are skipped, missing ones keep the default, values are clamped.
inline bool parse(const std::string& text, Preset& out, std::string& msg) {
    std::istringstream in(text);
    std::string line;
    bool header = false, have_channel = false;
    Preset p;
    p.has_perf = false;                              // (until a file says otherwise)
    int bands = -1;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ls(line);
        std::string key;
        if (!(ls >> key) || key[0] == '#') continue;
        if (key == "chpreset") {
            int v = 0;
            if (!(ls >> v) || v < 1) { msg = "Not a channel preset";  return false; }
            if (v > 1) { msg = "This preset was made by a newer version of the program";  return false; }
            header = true;
        } else if (!header) {
            continue;
        } else if (key == "channel") {
            const auto kv = read_pairs(ls);
            auto num = [&kv](const char* k, double def, double lo, double hi) { auto it = kv.find(k);  return it == kv.end() ? def : std::clamp(it->second, lo, hi); };
            p.bank = (int)num("bank", p.bank, -1, 128);  p.program = (int)num("program", p.program, -1, 127);
            p.volume = (float)num("volume", p.volume, 0, 1);  p.gain_db = (float)num("gain", p.gain_db, GAIN_DB_MIN, GAIN_DB_MAX);
            p.expression = (float)num("expression", p.expression, 0, 1);  p.pan = (float)num("pan", p.pan, -1, 1);
            p.velocity = (int)num("velocity", p.velocity, 1, 127);  p.mono = num("mono", p.mono, 0, 1) != 0;
            p.transpose = (int)num("transpose", p.transpose, -24, 24);  p.tune = (int)num("tune", p.tune, -100, 100);
            p.bend_range = (int)num("bend_range", p.bend_range, 1, 12);
            p.snd[SND_BRIGHT] = (float)num("bright", 0, -1, 1);  p.snd[SND_RES] = (float)num("resonance", 0, -1, 1);
            p.snd[SND_RELEASE] = (float)num("release", 0, -1, 1);  p.snd[SND_ATTACK] = (float)num("attack", 0, -1, 1);  p.sfsend = (float)num("sfsend", 0, -1, 1);
            p.send[0] = (float)num("reverb", 0, 0, 1);  p.send[1] = (float)num("chorus", 0, 0, 1);
            p.send[2] = (float)num("send3", 0, 0, 1);  p.send[3] = (float)num("send4", 0, 0, 1);  p.send_pre = (int)num("sendpre", 0, 0, (1 << NUM_AUX) - 1);
            if (kv.count("breath") || kv.count("porta") || kv.count("glide") || kv.count("legato")) {
                p.has_perf = true;
                p.breath = (float)num("breath", 1, 0, 1);  p.breath_bright = (float)num("breathbright", 0, 0, 1);  p.oneshot = num("oneshot", 0, 0, 1) != 0;  p.porta = num("porta", 0, 0, 1) != 0;  p.portatime = (int)num("glide", 64, 0, 127);  p.portalegato = num("legato", 0, 0, 1) != 0;
            }
            if (kv.count("custom")) {
                p.has_cust = true;
                for (int i = 0; i < NUM_CUSTOM; ++i) {
                    p.custom_cc[i] = (int)num(("cust" + std::to_string(i)).c_str(), -1, -1, 127);
                    p.custom_target[i] = (int)num(("cust" + std::to_string(i) + "t").c_str(), 0, 0, CT_COUNT - 1);
                    p.custom_wide[i]   = num(("cust" + std::to_string(i) + "w").c_str(), 0, 0, 1) != 0 && custom_wide_ok(p.custom_cc[i]);
                }
            }
            have_channel = true;
        } else if (key == "sampler") {
            const auto kv = read_pairs(ls);
            auto num = [&kv](const char* k, double def, double lo, double hi) { auto it = kv.find(k);  return it == kv.end() ? def : std::clamp(it->second, lo, hi); };
            Synth::SampleCfg& k = p.smp;
            k.on = num("on", 1, 0, 1) != 0;  k.shift = (int)num("mode", 0, 0, 2);
            k.attack = (float)num("a", k.attack, 0, 10);  k.decay = (float)num("d", k.decay, 0.001, 20);  k.sustain = (float)num("s", k.sustain, 0, 1);  k.release = (float)num("r", k.release, 0.001, 20);
            k.cutoff = (float)num("fc", k.cutoff, 20, 20000);  k.reso = (float)num("fq", k.reso, 0, 1);  k.fenv = (float)num("fa", k.fenv, -8, 8);  k.fdec = (float)num("fd", k.fdec, 0.005, 20);
            k.penv = (float)num("pa", k.penv, -48, 48);  k.pdec = (float)num("pd", k.pdec, 0.005, 20);  k.formant = num("fm", 0, 0, 1) != 0;
            p.has_smp = true;
        } else if (key == "szone") {
            const size_t fp = line.find(" file=");
            std::istringstream hs(fp == std::string::npos ? line : line.substr(0, fp));
            std::string k0;  hs >> k0;
            const auto kv = read_pairs(hs);
            auto num = [&kv](const char* k, double def, double lo, double hi) { auto it = kv.find(k);  return it == kv.end() ? def : std::clamp(it->second, lo, hi); };
            if (fp == std::string::npos || (int)p.smp.zones.size() >= Synth::MAX_ZONES) continue;
            Synth::SampleZoneCfg z;
            z.file = line.substr(fp + 6);
            z.root = (int)num("root", z.root, 0, 127);  z.fine = (float)num("fine", 0, -100, 100);
            z.start = (float)num("st", 0, 0, 1e5);  z.end = (float)num("en", 0, 0, 1e5);  z.loop = num("loop", 0, 0, 1) != 0;
            z.loop_start = (float)num("ls", 0, 0, 1e5);  z.loop_end = (float)num("le", 0, 0, 1e5);  z.gain = (float)num("gain", 1, 0, 4);  z.scale = (float)num("scale", 100, 0, 400);
            z.lo = (int)num("lo", 0, 0, 127);  z.hi = (int)num("hi", 127, 0, 127);  z.vlo = (int)num("vlo", 1, 1, 127);  z.vhi = (int)num("vhi", 127, 1, 127);
            if (z.hi < z.lo) z.hi = z.lo;  if (z.vhi < z.vlo) z.vhi = z.vlo;
            if (!z.file.empty()) p.smp.zones.push_back(z);
            p.has_smp = true;
        } else if (key == "ceq") {
            const auto kv = read_pairs(ls);
            auto it = kv.find("on");  if (it != kv.end()) p.eq.on = it->second != 0;
            it = kv.find("bands");  if (it != kv.end()) bands = (int)std::clamp(it->second, (double)fx::EQ_MIN_BANDS, (double)fx::EQ_MAX_BANDS);
        } else if (key == "ceqband") {
            int idx = 0;
            if (!(ls >> idx) || idx < 1 || idx > fx::EQ_MAX_BANDS) continue;
            const auto kv = read_pairs(ls);
            fx::EqBand& b = p.eq.b[idx - 1];
            auto it = kv.find("type");  if (it != kv.end()) b.type = (int)std::clamp(it->second, 0.0, (double)fx::EQ_TYPE_COUNT - 1);
            it = kv.find("freq");  if (it != kv.end()) b.freq = (float)it->second;
            it = kv.find("gain");  if (it != kv.end()) b.gain = (float)it->second;
            it = kv.find("q");  if (it != kv.end()) b.q = (float)it->second;
        }
    }
    if (!header || !have_channel) { msg = "Not a channel preset";  return false; }
    if (p.has_smp && p.smp.zones.empty()) p.has_smp = false;                    // a "sampler" line without any sound is nothing
    if (bands >= 0) p.eq.bands = bands;
    p.eq.clamp();
    out = p;
    return true;
}

inline bool write_file(const fs::path& path, const Preset& p, std::string& msg) {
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

inline bool read_file(const fs::path& path, Preset& out, std::string& msg) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) { msg = "Can't open " + path.filename().string();  return false; }
    if (size > 65536) { msg = path.filename().string() + " is not a channel preset (too big)";  return false; }
    std::ifstream f(path, std::ios::binary);
    if (!f) { msg = "Can't open " + path.filename().string();  return false; }
    std::stringstream ss;  ss << f.rdbuf();
    return parse(ss.str(), out, msg);
}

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

inline bool save(const std::string& name, const Preset& p, std::string& msg) {
    if (name.empty()) { msg = "Type a name for the preset";  return false; }
    return write_file(file_of(name), p, msg);
}
inline bool load(const std::string& name, Preset& out, std::string& msg) { return read_file(file_of(name), out, msg); }
inline bool remove(const std::string& name) { std::error_code ec;  return fs::remove(file_of(name), ec); }
inline bool rename(const std::string& from, const std::string& to) { std::error_code ec;  fs::rename(file_of(from), file_of(to), ec);  return !ec; }

}  // namespace chp
