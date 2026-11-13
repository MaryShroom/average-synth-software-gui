// Mixer presets: the 16 channels and the effects as one named plain-text file in <config dir>/mixpresets/ (~/.config/average-synth-software/mixpresets/),
// <name>.mixpreset. Like the channel presets (chpreset.h) it lives in the program's config, not in a project.
//
//   # Average Synth Software mixer preset
//   mixpreset 1
//   fx reverb=1 size=0.55 damp=0.45 width=1 predelay=10 rmix=0.35 chorus=1 rate=0.8 depth=0.5 cmix=0.5
//   eq on=0 bands=5
//   eqband 1 type=1 freq=100 gain=0 q=0.71
//   [channel 1]
//   chpreset 1
//   channel bank=0 program=0 volume=1 ...          (the lines of a channel preset, see chpreset.h)
//   [channel 2]
//   ...
//
// What is in it: every channel as a channel preset (instrument, volume, pan, sound, sends, equalizer ... ) and the effects: the Reverb and Chorus
// (on / off and their settings), the master equalizer, and the Rec 1 / Rec 2 strips (level, balance and the two sends). What is not: the master volume
// (it belongs to the speakers, not to a mix), the Rec inputs and their gain (they belong to the microphone and the machine), notes, takes, lanes, mute, solo.
// A preset without "rec" lines (made before, or a factory preset) leaves the Rec strips as they are. Loading can keep the instruments ("Keep instruments") and the effects ("Keep effects": the sends, the channel
// equalizers and the effects' own settings stay as they are). Header-only, no ImGui.
#pragma once

#include "chpreset.h"
#include "audiorec.h"

namespace mixp {

namespace fs = std::filesystem;
inline const char* EXT = ".mixpreset";

struct Preset {
    chp::Preset ch[Synth::NUM_CHANNELS];
    bool reverb_on = true, chorus_on = true;
    fx::ReverbParams reverb;
    fx::ChorusParams chorus;
    fx::EqParams eq;                                  // the master equalizer
    bool has_rec = false;                             // the Rec 1 / Rec 2 strips are part of this preset
    struct Rec { float level = 1.0f, balance = 0.0f, send[2] = { 0.0f, 0.0f }; } rec[arec::CHANNELS];   // send: reverb, chorus
};

inline fs::path dir() { return prefs_config_dir() / "mixpresets"; }
inline fs::path file_of(const std::string& name) { return dir() / (name + EXT); }
inline bool exists(const std::string& name) { std::error_code ec;  return fs::exists(file_of(name), ec); }

inline std::string clean_name(const std::string& in) {
    std::string t = eqp::clean_name(in);
    const size_t n = std::strlen(EXT);
    if (t.size() > n && t.compare(t.size() - n, n, EXT) == 0) { t.resize(t.size() - n);  t = eqp::clean_name(t); }
    return t;
}

inline Preset capture(Synth& s) {
    Preset m;
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) m.ch[c] = chp::capture(s, c);
    FxSettings f;  fx_get(f);
    m.reverb_on = f.reverb_on;  m.reverb = f.reverb;  m.chorus_on = f.chorus_on;  m.chorus = f.chorus;  m.eq = f.eq;
    m.has_rec = true;
    for (int a = 0; a < arec::CHANNELS; ++a) {
        m.rec[a].level = arec::g_chan[a].level;  m.rec[a].balance = arec::g_chan[a].balance;
        m.rec[a].send[0] = g_rec_send[a][FX_REVERB].load();  m.rec[a].send[1] = g_rec_send[a][FX_CHORUS].load();
    }
    return m;
}

// Puts a mixer preset on all channels. Returns a note ("" = all applied): how many instruments this soundfont lacks.
inline std::string apply(Synth& s, const Preset& m, bool keep_instruments, bool keep_effects) {
    const int selected = s.channel;
    int missing = 0;
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        if (!keep_instruments && m.ch[c].bank >= 0 && s.resolve_instrument(m.ch[c].bank, m.ch[c].program) < 0) ++missing;
        chp::apply(s, c, m.ch[c], !keep_instruments, keep_effects);
    }
    if (s.channel != selected) s.select_channel(selected);
    if (m.has_rec) {                                                      // level and balance like a channel's volume and pan; the sends go with "Keep effects"
        for (int a = 0; a < arec::CHANNELS; ++a) {
            arec::Chan& ac = arec::g_chan[a];
            ac.level = m.rec[a].level;  ac.balance = m.rec[a].balance;
            audio_chan_mix(a, ac.level, ac.balance, ac.mute);
            if (!keep_effects) { g_rec_send[a][FX_REVERB] = m.rec[a].send[0];  g_rec_send[a][FX_CHORUS] = m.rec[a].send[1]; }
        }
    }
    if (!keep_effects) {
        FxSettings f;  fx_get(f);
        f.reverb_on = m.reverb_on;  f.reverb = m.reverb;  f.chorus_on = m.chorus_on;  f.chorus = m.chorus;  f.eq = m.eq;
        fx_set(f);
    }
    return missing ? std::to_string(missing) + (missing == 1 ? " instrument is" : " instruments are") + " not in this soundfont, those channels keep their own" : std::string();
}

inline std::string to_text(const Preset& m) {
    std::ostringstream o;
    o << "# Average Synth Software mixer preset\nmixpreset 1\n";
    o << "fx reverb=" << (m.reverb_on ? 1 : 0) << " size=" << m.reverb.size << " damp=" << m.reverb.damp << " width=" << m.reverb.width
      << " predelay=" << m.reverb.predelay_ms << " rmix=" << m.reverb.mix << " chorus=" << (m.chorus_on ? 1 : 0) << " rate=" << m.chorus.rate
      << " depth=" << m.chorus.depth << " cmix=" << m.chorus.mix << "\n";
    o << "eq on=" << (m.eq.on ? 1 : 0) << " bands=" << m.eq.bands << "\n";
    for (int i = 0; i < m.eq.bands; ++i) {
        const fx::EqBand& b = m.eq.b[i];
        o << "eqband " << (i + 1) << " type=" << b.type << " freq=" << b.freq << " gain=" << b.gain << " q=" << b.q << "\n";
    }
    if (m.has_rec) for (int a = 0; a < arec::CHANNELS; ++a)
        o << "rec " << (a + 1) << " level=" << m.rec[a].level << " balance=" << m.rec[a].balance << " reverb=" << m.rec[a].send[0] << " chorus=" << m.rec[a].send[1] << "\n";
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) o << "[channel " << (c + 1) << "]\n" << chp::to_text(m.ch[c]);
    return o.str();
}

inline bool parse(const std::string& text, Preset& out, std::string& msg) {
    std::istringstream in(text);
    std::string line;
    bool header = false;
    Preset m;
    int bands = -1;
    int cur = -1;                                                         // the channel section being read (-1: the top part)
    std::string block[Synth::NUM_CHANNELS];
    bool have[Synth::NUM_CHANNELS] = {};
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("[channel ", 0) == 0) {
            const int n = std::atoi(line.c_str() + 9);
            cur = (n >= 1 && n <= Synth::NUM_CHANNELS) ? n - 1 : -2;      // -2: a section we do not know, skipped
            if (cur >= 0) have[cur] = true;
            continue;
        }
        if (cur >= 0) { block[cur] += line;  block[cur] += '\n';  continue; }
        if (cur == -2) continue;
        std::istringstream ls(line);
        std::string key;
        if (!(ls >> key) || key[0] == '#') continue;
        if (key == "mixpreset") {
            int v = 0;
            if (!(ls >> v) || v < 1) { msg = "Not a mixer preset";  return false; }
            if (v > 1) { msg = "This preset was made by a newer version of the program";  return false; }
            header = true;
        } else if (!header) {
            continue;
        } else if (key == "fx") {
            const auto kv = chp::read_pairs(ls);
            auto num = [&kv](const char* k, double def, double lo, double hi) { auto it = kv.find(k);  return it == kv.end() ? def : std::clamp(it->second, lo, hi); };
            m.reverb_on = num("reverb", m.reverb_on, 0, 1) != 0;
            m.reverb.size = (float)num("size", m.reverb.size, 0, 1);  m.reverb.damp = (float)num("damp", m.reverb.damp, 0, 1);
            m.reverb.width = (float)num("width", m.reverb.width, 0, 1);  m.reverb.predelay_ms = (float)num("predelay", m.reverb.predelay_ms, 0, 100);
            m.reverb.mix = (float)num("rmix", m.reverb.mix, 0, 1);
            m.chorus_on = num("chorus", m.chorus_on, 0, 1) != 0;
            m.chorus.rate = (float)num("rate", m.chorus.rate, 0.05, 10);  m.chorus.depth = (float)num("depth", m.chorus.depth, 0, 1);
            m.chorus.mix = (float)num("cmix", m.chorus.mix, 0, 1);
        } else if (key == "rec") {
            int idx = 0;
            if (!(ls >> idx) || idx < 1 || idx > arec::CHANNELS) continue;
            const auto kv = chp::read_pairs(ls);
            auto num = [&kv](const char* k, double def, double lo, double hi) { auto it = kv.find(k);  return it == kv.end() ? def : std::clamp(it->second, lo, hi); };
            Preset::Rec& r = m.rec[idx - 1];
            r.level = (float)num("level", r.level, 0, 2);  r.balance = (float)num("balance", r.balance, -1, 1);
            r.send[0] = (float)num("reverb", r.send[0], 0, 1);  r.send[1] = (float)num("chorus", r.send[1], 0, 1);
            m.has_rec = true;
        } else if (key == "eq") {
            const auto kv = chp::read_pairs(ls);
            auto it = kv.find("on");  if (it != kv.end()) m.eq.on = it->second != 0;
            it = kv.find("bands");  if (it != kv.end()) bands = (int)std::clamp(it->second, (double)fx::EQ_MIN_BANDS, (double)fx::EQ_MAX_BANDS);
        } else if (key == "eqband") {
            int idx = 0;
            if (!(ls >> idx) || idx < 1 || idx > fx::EQ_MAX_BANDS) continue;
            const auto kv = chp::read_pairs(ls);
            fx::EqBand& b = m.eq.b[idx - 1];
            auto it = kv.find("type");  if (it != kv.end()) b.type = (int)std::clamp(it->second, 0.0, (double)fx::EQ_TYPE_COUNT - 1);
            it = kv.find("freq");  if (it != kv.end()) b.freq = (float)it->second;
            it = kv.find("gain");  if (it != kv.end()) b.gain = (float)it->second;
            it = kv.find("q");  if (it != kv.end()) b.q = (float)it->second;
        }
    }
    if (!header) { msg = "Not a mixer preset";  return false; }
    if (bands >= 0) m.eq.bands = bands;
    m.eq.clamp();
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) if (have[c] && !chp::parse(block[c], m.ch[c], msg)) return false;   // a missing channel keeps its default
    out = m;
    return true;
}

inline bool save(const std::string& name, const Preset& p, std::string& msg) {
    if (name.empty()) { msg = "Type a name for the preset";  return false; }
    const fs::path path = file_of(name);
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    fs::path tmp = path;  tmp += ".part";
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

inline bool load(const std::string& name, Preset& out, std::string& msg) {
    const fs::path path = file_of(name);
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) { msg = "Can't open " + path.filename().string();  return false; }
    if (size > 1024 * 1024) { msg = path.filename().string() + " is not a mixer preset (too big)";  return false; }
    std::ifstream f(path, std::ios::binary);
    if (!f) { msg = "Can't open " + path.filename().string();  return false; }
    std::stringstream ss;  ss << f.rdbuf();
    return parse(ss.str(), out, msg);
}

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

inline bool remove(const std::string& name) { std::error_code ec;  return fs::remove(file_of(name), ec); }
inline bool rename(const std::string& from, const std::string& to) { std::error_code ec;  fs::rename(file_of(from), file_of(to), ec);  return !ec; }

}  // namespace mixp
