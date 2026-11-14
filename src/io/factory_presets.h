// Factory presets: channel presets and mixer presets that come with the program (read only, listed under "Factory presets" in the two Presets... windows,
// after the ones you saved). They are built here as ordinary chp::Preset / mixp::Preset values, so they load through the same code as a file, and they
// follow the format when it grows. To keep one of your own, load it and save it under another name. Instruments are General MIDI programs (bank 0, the
// drum kit is bank 128): a soundfont that has them (FluidR3 and the like) plays them as meant; with "Apply instrument" off only the settings are used.
// Header-only, no ImGui.
#pragma once

#include "mixpreset.h"

namespace fp {

inline const char* MARK = "\002";                                   // in front of a factory name where a list gives a name back: no file of this name
inline bool is_factory(const std::string& n) { return !n.empty() && n[0] == '\002'; }
inline std::string shown(const std::string& n) { return is_factory(n) ? n.substr(1) : n; }

namespace detail {

// A channel: instrument, sends, and the Sound settings (brightness, attack, release, resonance).
inline chp::Preset ch(int bank, int prog, float rev, float cho, float bright = 0, float att = 0, float rel = 0, float res = 0,
                      bool mono = false, float vol = 1.0f, float pan = 0.0f) {
    chp::Preset p;
    p.bank = bank;  p.program = prog;  p.send[0] = rev;  p.send[1] = cho;
    p.snd[SND_BRIGHT] = bright;  p.snd[SND_ATTACK] = att;  p.snd[SND_RELEASE] = rel;  p.snd[SND_RES] = res;
    p.mono = mono;  p.volume = vol;  p.pan = pan;
    return p;
}

// Switches the channel equalizer on and sets one band of it (1 .. 5: low shelf, three peaks, high shelf).
inline void eq(chp::Preset& p, int band, int type, float freq, float gain, float q) {
    p.eq.on = true;
    p.eq.b[band - 1].type = type;  p.eq.b[band - 1].freq = freq;  p.eq.b[band - 1].gain = gain;  p.eq.b[band - 1].q = q;
}

struct Named { const char* name;  chp::Preset p; };

inline chp::Preset piano() { chp::Preset p = ch(0, 0, 0.25f, 0.0f);  eq(p, 2, fx::EQ_PEAK, 250.0f, -1.5f, 1.0f);  return p; }
inline chp::Preset epiano() { return ch(0, 4, 0.2f, 0.35f, 0.1f); }
inline chp::Preset organ() { return ch(0, 19, 0.5f, 0.0f, 0.0f, 0.1f, 0.2f); }
inline chp::Preset nylon() { return ch(0, 24, 0.2f, 0.1f); }
inline chp::Preset bass() {
    chp::Preset p = ch(0, 33, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, true, 0.9f);
    eq(p, 1, fx::EQ_LOW_SHELF, 100.0f, 3.0f, 0.71f);  eq(p, 2, fx::EQ_PEAK, 250.0f, -2.0f, 1.0f);
    return p;
}
inline chp::Preset strings() { return ch(0, 48, 0.4f, 0.15f, 0.0f, 0.3f, 0.3f); }
inline chp::Preset brass() { return ch(0, 61, 0.25f, 0.0f, 0.1f); }
inline chp::Preset lead() { return ch(0, 80, 0.2f, 0.15f, 0.15f, 0.0f, 0.0f, 0.0f, true); }
inline chp::Preset pad() { return ch(0, 89, 0.5f, 0.4f, 0.0f, 0.5f, 0.5f); }
inline chp::Preset drums() { return ch(128, 0, 0.15f, 0.0f); }

inline const std::vector<Named>& channels() {
    static const std::vector<Named> v = {
        { "Bright E-Piano", epiano() },   { "Brass Section", brass() },   { "Church Organ", organ() },   { "Fingered Bass", bass() },
        { "Grand Piano", piano() },       { "Nylon Guitar", nylon() },    { "Square Lead", lead() },     { "Standard Drum Kit", drums() },
        { "Strings Ensemble", strings() }, { "Warm Pad", pad() } };
    return v;
}

inline mixp::Preset blank() {                                     // 16 channels with no instrument named (they keep theirs), the effects as the program starts
    mixp::Preset m;
    return m;
}

inline void place(mixp::Preset& m, int channel, chp::Preset p, float pan, float vol) {     // channel 1 .. 16
    p.pan = pan;  p.volume = vol;
    m.ch[channel - 1] = p;
}

struct NamedMix { const char* name;  mixp::Preset m; };

inline const std::vector<NamedMix>& mixes() {
    static const std::vector<NamedMix> v = [] {
        std::vector<NamedMix> r;
        {   mixp::Preset m = blank();                             // a small band: chords, bass, strings, brass, a lead, a pad and drums (channel 10)
            place(m, 1, piano(), -0.2f, 0.85f);  place(m, 2, bass(), 0.0f, 0.9f);  place(m, 3, strings(), 0.25f, 0.7f);  place(m, 4, brass(), 0.3f, 0.7f);
            place(m, 5, lead(), -0.3f, 0.7f);  place(m, 6, pad(), 0.0f, 0.6f);  place(m, 10, drums(), 0.0f, 0.9f);
            r.push_back({ "GM Band", m });
        }
        {   mixp::Preset m = blank();                             // a piano and strings in a big room
            place(m, 1, piano(), -0.1f, 0.9f);  place(m, 2, strings(), 0.1f, 0.65f);
            m.aux[0].rev.size = 0.78f;  m.aux[0].rev.damp = 0.35f;  m.aux[0].rev.predelay_ms = 20.0f;  m.aux[0].rev.mix = 0.4f;
            r.push_back({ "Piano and Strings", m });
        }
        {   mixp::Preset m = blank();                             // a lead, a pad, a bass and an electric piano, with a wide chorus
            place(m, 1, lead(), -0.25f, 0.75f);  place(m, 2, pad(), 0.25f, 0.6f);  place(m, 3, bass(), 0.0f, 0.9f);  place(m, 4, epiano(), 0.2f, 0.7f);
            m.aux[0].rev.size = 0.45f;  m.aux[0].rev.mix = 0.3f;  m.aux[1].cho.rate = 0.6f;  m.aux[1].cho.depth = 0.6f;  m.aux[1].cho.mix = 0.5f;
            r.push_back({ "Synth Stack", m });
        }
        return r;
    }();
    return v;
}

}  // namespace detail

inline std::vector<std::string> chan_names() { std::vector<std::string> v;  for (const auto& n : detail::channels()) v.push_back(n.name);  return v; }
inline std::vector<std::string> mix_names() { std::vector<std::string> v;  for (const auto& n : detail::mixes()) v.push_back(n.name);  return v; }

// `clicked` is what the list gave back: a factory name (with MARK in front) or the name of a saved file.
inline bool chan_load(const std::string& clicked, chp::Preset& out, std::string& msg) {
    if (!is_factory(clicked)) return chp::load(clicked, out, msg);
    for (const auto& n : detail::channels()) if (shown(clicked) == n.name) { out = n.p;  return true; }
    msg = "No such factory preset";  return false;
}
inline bool mix_load(const std::string& clicked, mixp::Preset& out, std::string& msg) {
    if (!is_factory(clicked)) return mixp::load(clicked, out, msg);
    for (const auto& n : detail::mixes()) if (shown(clicked) == n.name) { out = n.m;  return true; }
    msg = "No such factory preset";  return false;
}

}  // namespace fp
