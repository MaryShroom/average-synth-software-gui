// Reading a Standard MIDI File into the data of a project. No access to the synth or the soundfont: the instrument lookup is a callback,
// so this part can be tested on its own. import_midi() (midi_import.cpp) applies the result to the Synth.
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "audio.h"
#include "synth.h"

struct MidiImport {
    struct Chan {
        std::vector<NoteEvent> notes;
        std::vector<CtlEvent>  ctl[CTL_COUNT];
        int   preset = -1;                 // instrument chosen by the callback (-1: nothing recorded on this channel)
        int   want_bank = -1, want_prog = -1;   // what the file asked for (bank 128 = drum kit), kept even when the soundfont lacks it
        bool  drum = false;
        float volume = 100.0f / 127.0f;    // knob values before the first controller event (General MIDI defaults)
        float pan = 0.0f;
        int   bend_range = 2;
        float expression = 1.0f;                  // CC11: the highest value the channel uses (the Volume lane holds the rest of the movement)
        float send_rev = 0.0f, send_cho = 0.0f;   // CC91 / CC93 (0..1), the value at the channel's first note
        int   tune = 0;                           // RPN 1 fine tune in cents (-100..100), at the first note
        int   transpose = 0;                      // RPN 2 coarse tune in semitones (-24..24), at the first note
        int   custom_cc[NUM_CUSTOM] = { -1, -1, -1, -1, -1, -1, -1, -1 };   // the CC number of each custom lane (the controllers the file has that no other lane takes; -1 = free)
        bool  custom_wide[NUM_CUSTOM] = {};       // a custom lane that got both halves (CC n and n + 32) of a 14 bit controller: its values are 0..16383
        std::string name;                         // the name of the track that holds only this channel's notes ("" = none)
    } ch[Synth::NUM_CHANNELS];
    std::vector<SongMarker> markers;       // text markers (not loopStart / loopEnd), sorted
    int key_root = -1;  bool key_minor = false;   // the first key signature (-1 = none)
    std::vector<TempoPoint> tempo;         // tempo[0].tick == 0
    int ts_num = 4, ts_den = 4;            // the signature at the start of the file
    tsig::Map tsmap;                       // all of the file's signatures (the first is the start)
    int ts_moved = 0;                      // changes that were not on a bar line and were moved to one
    int64_t loop_start = -1, loop_end = -1;   // "loopStart" / "loopEnd" markers (ticks), -1 = none
    size_t notes = 0;
    int channels_used = 0;
    std::string warnings;                  // ", ..." pieces appended to the status text
};

// Instrument lookup: (drum kit?, bank MSB, program) -> preset index of the soundfont, or -1 when there is none.
using MidiPresetFn = std::function<int(bool drum, int bank, int program)>;

namespace midi_detail {

struct Reader {
    const uint8_t* p;  size_t n;  size_t i = 0;  bool ok = true;
    int  u8()  { if (i >= n) { ok = false; return 0; } return p[i++]; }
    uint32_t u16() { const uint32_t a = (uint32_t)u8(); return (a << 8) | (uint32_t)u8(); }
    uint32_t u32() { const uint32_t a = u16(); return (a << 16) | u16(); }
    uint32_t vlq() { uint32_t v = 0; for (int k = 0; k < 4; ++k) { const int b = u8(); v = (v << 7) | (uint32_t)(b & 0x7F); if (!(b & 0x80)) return v; } ok = false; return v; }
    bool skip(size_t k) { if (k > n - i) { i = n; ok = false; return false; } i += k; return true; }
};

enum Kind { K_NOTE_OFF = 0, K_META = 1, K_CC = 2, K_PROG = 3, K_BEND = 4, K_NOTE_ON = 5, K_PRESS = 6, K_KEYPRESS = 7 };   // also the order of events at the same tick

struct Ev { int64_t tick; int kind; size_t seq; int ch, a, b; };     // meta: ch = 0 tempo (a = microseconds per quarter), 1 time signature (a = numerator, b = power of two), 2 / 3 loopStart / loopEnd marker

}  // namespace midi_detail

inline bool midi_import_build(const std::vector<uint8_t>& data, const MidiPresetFn& find_preset, MidiImport& out, std::string& err) {
    using namespace midi_detail;
    constexpr int64_t MAX_TICK = 1'000'000'000'000;
    constexpr size_t  MAX_NOTES = 300000, MAX_LANE = 200000, MAX_TEMPO = 2000;
    err.clear();
    Reader r{ data.data(), data.size() };
    if (data.size() < 14 || data[0] != 'M' || data[1] != 'T' || data[2] != 'h' || data[3] != 'd') { err = "Not a MIDI file"; return false; }
    r.i = 4;
    const uint32_t hlen = r.u32();
    const int format = (int)r.u16();
    const int ntrks  = (int)r.u16();
    const uint32_t div = r.u16();
    if (hlen < 6 || !r.ok) { err = "Damaged MIDI header"; return false; }
    r.i = 8 + hlen;
    if (format > 2) { err = "Unknown MIDI file format"; return false; }
    if (format == 2) { err = "MIDI format 2 (several independent songs) is not supported"; return false; }
    // SMPTE division: the high byte is minus the frames per second (24, 25, 29 = 29.97 drop frame, 30), the low byte the ticks per frame.
    // Time is then absolute seconds and tempo events mean nothing; the song is laid out at a fixed 120 BPM (PPQ * 2 ticks per second).
    const bool smpte = (div & 0x8000) != 0;
    double ticks_per_sec = 0.0;
    if (smpte) {
        const int fps = -(int)(int8_t)(div >> 8), tpf = (int)(div & 0xFF);
        if (!(fps == 24 || fps == 25 || fps == 29 || fps == 30) || tpf == 0) { err = "Damaged MIDI header (unknown SMPTE time division)"; return false; }
        ticks_per_sec = (fps == 29 ? 29.97 : (double)fps) * tpf;
    } else if (div == 0) { err = "Damaged MIDI header (no time division)"; return false; }
    auto scale = [&](int64_t t) {
        if (smpte) return (int64_t)std::llround((double)t * (double)PPQ * 2.0 / ticks_per_sec);
        return (t * (int64_t)PPQ + (int64_t)div / 2) / (int64_t)div;
    };

    std::vector<Ev> evs;
    size_t seq = 0;
    int truncated = 0, tracks_read = 0;
    std::string chan_name[16];                                                    // track name of each MIDI channel (a track that holds one channel only)
    std::vector<std::string> marker_txt;                                          // the text of each marker event (Ev.a indexes it)
    int aftertouch = 0, sysex_other = 0;                                          // ignored messages, counted for the warning
    for (int t = 0; t < ntrks && r.i + 8 <= data.size(); ++t) {
        const uint32_t id = r.u32();
        const uint32_t len = r.u32();
        const size_t end = (size_t)std::min<uint64_t>((uint64_t)r.i + len, data.size());
        if (id != 0x4D54726B) { r.i = end; --t; continue; }                         // not "MTrk": skip the chunk
        ++tracks_read;
        Reader tr{ data.data(), end, r.i };
        int64_t tick = 0;
        int running = 0;
        std::string trk_name;  unsigned trk_chans = 0;                              // this track's name, and the channels its notes use
        while (tr.i < end && tr.ok) {
            const uint32_t dt = tr.vlq();
            tick += dt;
            if (!tr.ok) break;
            if (tick > MAX_TICK / PPQ) break;
            int st = tr.u8();
            if (st < 0x80) { if (!running) { tr.ok = false; break; } --tr.i; st = running; }
            else if (st < 0xF0) running = st;
            else running = 0;                                                         // meta and system messages end running status
            if (st == 0xFF) {
                const int type = tr.u8();
                const uint32_t ml = tr.vlq();
                if (!tr.ok || ml > end - tr.i) { tr.ok = false; break; }
                const size_t at = tr.i;
                if (type == 0x2F) { tr.i = end; break; }
                if (type == 0x03 && trk_name.empty()) trk_name.assign((const char*)data.data() + at, ml);   // track name
                else if (type == 0x51 && ml >= 3 && !smpte)
                    evs.push_back({ scale(tick), K_META, seq++, 0, (int)((data[at] << 16) | (data[at + 1] << 8) | data[at + 2]), 0 });
                else if (type == 0x58 && ml >= 2)
                    evs.push_back({ scale(tick), K_META, seq++, 1, (int)data[at], (int)data[at + 1] });
                else if (type == 0x06 && ml >= 1) {                                      // a marker: loopStart / loopEnd mark the loop, any other text is a ruler marker
                    std::string txt, low;
                    for (uint32_t k = 0; k < ml && k < 64; ++k) { txt += (char)data[at + k];  low += (char)std::tolower(data[at + k]); }
                    if (low == "loopstart") evs.push_back({ scale(tick), K_META, seq++, 2, 0, 0 });
                    else if (low == "loopend") evs.push_back({ scale(tick), K_META, seq++, 3, 0, 0 });
                    else if (marker_txt.size() < (size_t)MAX_MARKERS) { evs.push_back({ scale(tick), K_META, seq++, 4, (int)marker_txt.size(), 0 });  marker_txt.push_back(txt); }
                }
                else if (type == 0x59 && ml >= 2) evs.push_back({ scale(tick), K_META, seq++, 5, (int)(int8_t)data[at], (int)data[at + 1] });   // key signature
                tr.i = at + ml;
            } else if (st == 0xF0 || st == 0xF7) {
                const uint32_t ml = tr.vlq();
                if (ml > 0 && tr.i < end && data[tr.i] != 0x7E) ++sysex_other;               // universal non-real-time (GM on / off) is harmless; the rest is not used
                if (!tr.skip(ml)) break;
            } else if (st >= 0xF1) {
                if (st == 0xF2) tr.skip(2); else if (st == 0xF1 || st == 0xF3) tr.skip(1);
            } else {
                const int c = st & 15, hi = st & 0xF0;
                if (hi == 0xC0)      { const int a = tr.u8();  if (tr.ok) evs.push_back({ scale(tick), K_PROG, seq++, c, a & 127, 0 }); }
                else if (hi == 0xD0) { const int a = tr.u8();  if (tr.ok) evs.push_back({ scale(tick), K_PRESS, seq++, c, 0, a & 127 }); }      // channel pressure
                else {
                    const int a = tr.u8(), b = tr.u8();
                    if (!tr.ok) break;
                    if (hi == 0xA0)      evs.push_back({ scale(tick), K_KEYPRESS, seq++, c, 0, b & 127 });     // key pressure: read as channel pressure where the channel has none (decided below)
                    else if (hi == 0x80) evs.push_back({ scale(tick), K_NOTE_OFF, seq++, c, a & 127, 0 });
                    else if (hi == 0x90) { evs.push_back({ scale(tick), b > 0 ? K_NOTE_ON : K_NOTE_OFF, seq++, c, a & 127, b & 127 });  if (b > 0) trk_chans |= 1u << c; }
                    else if (hi == 0xB0) evs.push_back({ scale(tick), K_CC, seq++, c, a & 127, b & 127 });
                    else if (hi == 0xE0) evs.push_back({ scale(tick), K_BEND, seq++, c, 0, (a & 127) | ((b & 127) << 7) });
                }
            }
        }
        if (!tr.ok) ++truncated;
        if (!trk_name.empty() && trk_chans && (trk_chans & (trk_chans - 1)) == 0) {   // named, and exactly one channel plays in it
            int mc = 0;  while (!((trk_chans >> mc) & 1u)) ++mc;
            if (chan_name[mc].empty()) chan_name[mc] = trk_name;
        }
        r.i = end;
    }
    if (tracks_read == 0) { err = "No tracks in the MIDI file"; return false; }
    std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) {
        return a.tick != b.tick ? a.tick < b.tick : a.kind != b.kind ? a.kind < b.kind : a.seq < b.seq; });

    // which MIDI channels have notes: the others are free for instrument changes that need a channel of their own
    bool has_notes[16] = {};
    for (const Ev& e : evs) if (e.kind == K_NOTE_ON) has_notes[e.ch] = true;
    bool owned[Synth::NUM_CHANNELS] = {};                                        // our channels in use
    for (int c = 0; c < 16; ++c) owned[c] = has_notes[c];

    struct State { int bank = 0, lsb = 0, program = 0, rpn_m = 127, rpn_l = 127; bool bend_range_set = false; int fine_m = 64, fine_l = 0, coarse = 64; };
    State st[16];
    struct Seg { int key; int our; };
    std::vector<Seg> segs[16];
    int origin[Synth::NUM_CHANNELS];                                             // the MIDI channel whose controllers each of our channels carries
    for (int& o : origin) o = -1;
    std::vector<CtlEvent> lane[16][CTL_COUNT];
    struct Pending { int our; size_t index; };
    std::map<int, std::deque<Pending>> open;
    // The soft pedal (CC 67) and the sostenuto pedal (CC 66) are applied to the notes, like the live keyboard does: new notes under the soft pedal are 0.75 x as loud;
    // the keys that were down when the sostenuto went down last until it goes up.
    bool soft_down[16] = {}, sost_down[16] = {};
    std::set<std::pair<int, size_t>> sost_set[16];                               // (our channel, note index) of the keys held by the sostenuto
    std::vector<Pending> sost_def[16];                                           // ... of those, the ones whose key came up while the pedal was down
    int soft_notes = 0, sost_notes = 0, keypress_used = 0;
    std::vector<std::pair<int64_t, int>> brlog[16];                              // bend range changes (tick, semitones) per MIDI channel, in file order; the range before the first one is 2
    int ignored_progs = 0, no_kit = 0, clamped_tempo = 0, odd_ts = 0, ts_changes = 0;
    int cc91[16], cc93[16], rev_first[16], cho_first[16], rev_at[16], cho_at[16], fine_at[16], coarse_at[16];   // reverb / chorus send and tuning: now, first ever, at the first note
    bool noted[16] = {};
    int send_changes = 0, tune_changes = 0;
    std::map<int, int> ignored_cc;
    int custom_cc_[16][NUM_CUSTOM];  for (auto& r : custom_cc_) for (int& v : r) v = -1;
    int cust_msb_[16][NUM_CUSTOM], cust_lsb_[16][NUM_CUSTOM];  bool cust_wide_[16][NUM_CUSTOM];      // the last MSB / LSB of each custom lane, and whether it saw an LSB (a custom lane keeps 14 bit values until the end)
    for (int m = 0; m < 16; ++m) for (int i = 0; i < NUM_CUSTOM; ++i) { cust_msb_[m][i] = -1;  cust_lsb_[m][i] = 0;  cust_wide_[m][i] = false; }      // per MIDI channel: the controllers that went to the custom lanes
    std::map<int, int> custom_over;                                                           // controllers that found no free custom lane (CC -> messages)
    for (int i = 0; i < 16; ++i) { cc91[i] = cc93[i] = rev_first[i] = cho_first[i] = rev_at[i] = cho_at[i] = -1;  fine_at[i] = 8192;  coarse_at[i] = 64; }
    // Expression (CC11) per MIDI channel. A CC11 that never changes (one value, from the start) is the Expression knob only. One that moves goes into the
    // Expression lane; the knob then holds the value at tick 0 (127, the MIDI default, when the first CC11 comes later). Volume (CC7) is its own lane.
    int cc11_first[16], cc11_first_tick[16];  bool cc11_seen[16] = {}, cc11_lane[16] = {};
    for (int i = 0; i < 16; ++i) { cc11_first[i] = -1;  cc11_first_tick[i] = 0; }
    for (const Ev& e : evs)
        if (e.kind == K_CC && e.a == 11) {
            cc11_seen[e.ch] = true;
            if (cc11_first[e.ch] < 0) { cc11_first[e.ch] = e.b;  cc11_first_tick[e.ch] = (int)std::min<int64_t>(e.tick, INT32_MAX);  if (e.tick > 0) cc11_lane[e.ch] = true; }
            else if (e.b != cc11_first[e.ch]) cc11_lane[e.ch] = true;
        }
        else if (e.kind == K_CC && e.a == 121 && cc11_first[e.ch] >= 0 && cc11_first[e.ch] != 127) cc11_lane[e.ch] = true;     // a reset after a fixed CC 11 puts the expression back to full: that needs the lane
    int64_t last_tick = 0;
    bool full = false;
    bool has_chanpress[16] = {};                                                 // key pressure (0xA0) only counts on a channel that has no channel pressure (0xD0)
    for (const Ev& e : evs) if (e.kind == K_PRESS) has_chanpress[e.ch] = true;

    std::vector<std::pair<int64_t, double>> tempos;
    bool have_ts = false;

    auto sost_release = [&](int mc, int64_t tick) {
        for (const Pending& p : sost_def[mc]) {
            NoteEvent& n = out.ch[p.our].notes[p.index];
            n.length = std::max<int64_t>(1, tick - n.start);
            if (out.ch[p.our].drum) n.length = std::min<int64_t>(n.length, PPQ / 4);
            ++sost_notes;
        }
        sost_def[mc].clear();  sost_set[mc].clear();  sost_down[mc] = false;
    };
    auto add_lane = [&](int mc, int type, int64_t tick, int value) {
        auto& l = lane[mc][type];
        if (!l.empty() && l.back().tick == tick) { l.back().value = value;  return; }
        if (!l.empty() && l.back().value == value) return;
        if (l.size() >= MAX_LANE) return;
        l.push_back({ tick, value });
    };

    for (const Ev& e : evs) {
        last_tick = std::max(last_tick, e.tick);
        const int mc = e.ch;
        switch (e.kind) {
            case K_META:
                if (e.ch == 2) { if (out.loop_start < 0) out.loop_start = e.tick; }
                else if (e.ch == 3) { if (out.loop_end < 0) out.loop_end = e.tick; }
                else if (e.ch == 4) { out.markers.push_back({ e.tick, clean_marker_name(marker_txt[(size_t)e.a]) }); }
                else if (e.ch == 5) { if (out.key_root < 0 && e.a >= -7 && e.a <= 7) { out.key_minor = e.b == 1;  key_from_sf(e.a, out.key_minor, out.key_root); } }
                else if (e.ch == 0) {
                    if (e.a > 0) tempos.push_back({ e.tick, 60000000.0 / (double)e.a });
                } else {
                    if (e.a >= tsig::NUM_MIN && e.a <= tsig::NUM_MAX && e.b >= 0 && e.b <= 5) {      // events come in tick order
                        const int den = 1 << e.b;
                        if (!have_ts && e.tick <= 0) out.tsmap.reset(e.a, den);
                        else if (!out.tsmap.set_at(e.tick, e.a, den)) ++ts_changes;                  // (the map is full)
                        else if (out.tsmap.bar_start(e.tick) != e.tick) ++out.ts_moved;
                        have_ts = true;
                    } else ++odd_ts;
                }
                break;
            case K_PROG:  st[mc].program = e.a;  break;
            case K_BEND:  add_lane(mc, CTL_BEND, e.tick, std::clamp(e.b, 0, BEND_MAX));  break;
            case K_PRESS: add_lane(mc, CTL_PRESSURE, e.tick, e.b);  break;
            case K_KEYPRESS: if (!has_chanpress[mc]) { add_lane(mc, CTL_PRESSURE, e.tick, e.b);  keypress_used = 1; } else ++aftertouch;  break;
            case K_CC: {
                State& s = st[mc];
                switch (e.a) {
                    case 0:   s.bank = e.b;  break;
                    case 32:  s.lsb = e.b;   break;
                    case 1:   add_lane(mc, CTL_MOD, e.tick, e.b);  break;
                    case 7:   add_lane(mc, CTL_VOLUME, e.tick, e.b);  break;
                    case 10:  add_lane(mc, CTL_PAN, e.tick, e.b);  break;
                    case 64:  add_lane(mc, CTL_SUSTAIN, e.tick, e.b >= 64 ? 127 : 0);  break;
                    case 74:  add_lane(mc, CTL_BRIGHT, e.tick, e.b);  break;
                    case 71:  add_lane(mc, CTL_RESONANCE, e.tick, e.b);  break;
                    case 72:  add_lane(mc, CTL_RELEASE, e.tick, e.b);  break;
                    case 73:  add_lane(mc, CTL_ATTACK, e.tick, e.b);  break;
                    case 11:  if (cc11_lane[mc]) add_lane(mc, CTL_EXPRESSION, e.tick, e.b);  break;
                    case 121: {                                                                       // reset all controllers: the lanes that exist go back to neutral at that tick
                        static const int NEUTRAL[][2] = { { CTL_BEND, BEND_CENTER }, { CTL_MOD, 0 }, { CTL_SUSTAIN, 0 }, { CTL_EXPRESSION, 127 }, { CTL_PRESSURE, 0 } };
                        for (const auto& n : NEUTRAL) if (!lane[mc][n[0]].empty()) add_lane(mc, n[0], e.tick, n[1]);
                        soft_down[mc] = false;  if (sost_down[mc]) sost_release(mc, e.tick);
                        break; }
                    case 2:   add_lane(mc, CTL_BREATH, e.tick, e.b);  break;                           // breath, portamento (on / off, time): lanes (the channel's own settings hold what they have before their first point)
                    case 65:  add_lane(mc, CTL_PORTA, e.tick, e.b >= 64 ? 127 : 0);  break;
                    case 5:   add_lane(mc, CTL_PORTATIME, e.tick, e.b);  break;
                    case 68:  add_lane(mc, CTL_LEGATO, e.tick, e.b >= 64 ? 127 : 0);  break;
                    case 101: s.rpn_m = e.b;  break;
                    case 100: s.rpn_l = e.b;  break;
                    case 6:
                        if (s.rpn_m == 0 && s.rpn_l == 0) { out.ch[mc].bend_range = std::clamp(e.b, 1, 12);  s.bend_range_set = true;  brlog[mc].push_back({ e.tick, std::clamp(e.b, 1, 12) }); }
                        else if (s.rpn_m == 0 && s.rpn_l == 1) { s.fine_m = e.b;  s.fine_l = 0; }       // fine tune: MSB (64 = in tune), then the LSB in CC38
                        else if (s.rpn_m == 0 && s.rpn_l == 2) s.coarse = e.b;                          // coarse tune in semitones (64 = in tune)
                        if (noted[mc] && s.rpn_m == 0 && (s.rpn_l == 1 || s.rpn_l == 2) && (((s.fine_m << 7) | s.fine_l) != fine_at[mc] || s.coarse != coarse_at[mc])) ++tune_changes;
                        break;
                    case 38:  if (s.rpn_m == 0 && s.rpn_l == 1) { s.fine_l = e.b;  if (noted[mc] && ((s.fine_m << 7) | s.fine_l) != fine_at[mc]) ++tune_changes; }  break;
                    case 91:  cc91[mc] = e.b;  if (rev_first[mc] < 0) rev_first[mc] = e.b;
                              if (noted[mc] && e.b != (rev_at[mc] >= 0 ? rev_at[mc] : rev_first[mc])) ++send_changes;
                              break;
                    case 93:  cc93[mc] = e.b;  if (cho_first[mc] < 0) cho_first[mc] = e.b;
                              if (noted[mc] && e.b != (cho_at[mc] >= 0 ? cho_at[mc] : cho_first[mc])) ++send_changes;
                              break;
                    case 66:
                        if (e.b >= 64 && !sost_down[mc]) {                                              // down: the keys that are held now
                            sost_down[mc] = true;
                            for (int k = 0; k < 128; ++k) { auto it = open.find(mc * 128 + k); if (it != open.end()) for (const Pending& p : it->second) sost_set[mc].insert({ p.our, p.index }); }
                        } else if (e.b < 64 && sost_down[mc]) sost_release(mc, e.tick);
                        break;
                    case 67:  soft_down[mc] = e.b >= 64;  break;
                    case 76: case 77: case 78: ++ignored_cc[e.a];  break;
                    case 98: case 99: ++ignored_cc[99];  break;                                        // NRPN (manufacturer-specific sound edits)
                    default:                                                                           // any other controller: a custom lane of the channel (the first four different ones)
                        if (e.a >= 33 && e.a <= 63) {                                                   // the fine half of a 14 bit controller: it refines the custom lane of its coarse half, else it is not used
                            for (int i = 0; i < NUM_CUSTOM; ++i) if (custom_cc_[mc][i] == e.a - 32 && custom_wide_ok(e.a - 32) && cust_msb_[mc][i] >= 0) {
                                cust_lsb_[mc][i] = e.b;  cust_wide_[mc][i] = true;
                                add_lane(mc, CTL_CUSTOM0 + i, e.tick, (cust_msb_[mc][i] << 7) | e.b);
                            }
                            break;
                        }
                        if (e.a >= 120) break;                                                          // (the channel mode messages)
                        {
                            int slot = -1;
                            for (int i = 0; i < NUM_CUSTOM; ++i) if (custom_cc_[mc][i] == e.a) slot = i;
                            for (int i = 0; i < NUM_CUSTOM && slot < 0; ++i) if (custom_cc_[mc][i] < 0) { custom_cc_[mc][i] = e.a;  slot = i; }
                            if (slot >= 0) { cust_msb_[mc][slot] = e.b;  add_lane(mc, CTL_CUSTOM0 + slot, e.tick, (e.b << 7) | cust_lsb_[mc][slot]); }       // (14 bit values for now)
                            else ++custom_over[e.a];
                        }
                        break;
                }
                break;
            }
            case K_NOTE_ON: {
                if (!noted[mc]) {                                                    // the send and tuning values a channel starts with
                    noted[mc] = true;
                    rev_at[mc] = cc91[mc];  cho_at[mc] = cc93[mc];
                    fine_at[mc] = (st[mc].fine_m << 7) | st[mc].fine_l;  coarse_at[mc] = st[mc].coarse;
                }
                if (full) break;
                if (out.notes >= MAX_NOTES) { full = true;  break; }
                const State& s = st[mc];
                const bool drum = mc == 9 || s.bank == 128 || s.bank == 120;                 // General MIDI: channel 10 is always the drums
                const int  bank = drum ? 128 : s.bank;
                const int  key  = drum ? (1 << 20) | s.program : (bank << 8) | s.program;
                int our = -1;
                for (const Seg& g : segs[mc]) if (g.key == key) { our = g.our; break; }
                if (our < 0) {
                    if (segs[mc].empty()) our = mc;
                    else {
                        for (int c = 0; c < Synth::NUM_CHANNELS && our < 0; ++c) if (!owned[c]) our = c;
                        if (our < 0) { our = segs[mc][0].our;  ++ignored_progs; }          // no free channel: the first instrument keeps playing
                        else owned[our] = true;
                    }
                    if (std::none_of(segs[mc].begin(), segs[mc].end(), [&](const Seg& g) { return g.our == our; })) {
                        segs[mc].push_back({ key, our });
                        origin[our] = mc;
                        MidiImport::Chan& oc = out.ch[our];
                        oc.drum = drum;
                        oc.preset = find_preset(drum, bank, s.program);
                        oc.want_bank = drum ? 128 : bank;  oc.want_prog = s.program;
                        if (oc.preset < 0 && drum) ++no_kit;
                    } else segs[mc].push_back({ key, our });
                }
                MidiImport::Chan& oc = out.ch[our];
                int vel = std::max(1, e.b);
                if (soft_down[mc]) { vel = std::max(1, (int)std::lround(vel * 0.75));  ++soft_notes; }
                oc.notes.push_back(NoteEvent{ e.tick, -1, e.a, vel });
                open[mc * 128 + e.a].push_back({ our, oc.notes.size() - 1 });
                ++out.notes;
                break;
            }
            case K_NOTE_OFF: {
                auto it = open.find(mc * 128 + e.a);
                if (it == open.end() || it->second.empty()) break;
                const Pending p = it->second.front();
                it->second.pop_front();
                if (sost_down[mc] && sost_set[mc].count({ p.our, p.index })) { sost_def[mc].push_back(p);  break; }   // held by the sostenuto: ends when the pedal comes up
                NoteEvent& n = out.ch[p.our].notes[p.index];
                n.length = std::max<int64_t>(1, e.tick - n.start);
                if (out.ch[p.our].drum) n.length = std::min<int64_t>(n.length, PPQ / 4);   // a drum hit is one short step, like a recorded one
                break;
            }
        }
    }
    for (int m = 0; m < 16; ++m) if (!sost_def[m].empty()) { sost_release(m, last_tick);  }   // the pedal is still down at the end
    for (auto& kv : open)                                                        // notes still sounding at the end of the file
        for (const Pending& p : kv.second) {
            NoteEvent& n = out.ch[p.our].notes[p.index];
            n.length = std::max<int64_t>(PPQ / 4, last_tick - n.start);
            if (out.ch[p.our].drum) n.length = std::min<int64_t>(n.length, PPQ / 4);
        }
    if (out.notes == 0) { err = "The MIDI file has no notes"; return false; }

    // A channel's bend range is one knob, but a file can change it inside the song. The channel takes the widest range it uses and the bend lane is rescaled
    // to it (a bend of +1 semitone under range 2 is +1/12 of the wheel under range 12), with a point where the range changes under a held bend.
    int bend_rescaled = 0;
    for (int m = 0; m < 16; ++m) {
        int widest = 2;
        for (const auto& b : brlog[m]) widest = std::max(widest, b.second);
        bool varies = false;
        for (size_t i = 1; i < brlog[m].size(); ++i) if (brlog[m][i].second != brlog[m][i - 1].second) varies = true;
        if (!brlog[m].empty() && brlog[m][0].second != 2 && brlog[m][0].first > 0) varies = true;     // (the default 2 holds until the first change)
        if (!varies) continue;
        std::vector<CtlEvent>& lb = lane[m][CTL_BEND];
        if (lb.empty()) { out.ch[m].bend_range = widest;  continue; }
        auto range_at = [&](int64_t tick) { int r = 2;  for (const auto& b : brlog[m]) { if (b.first <= tick) r = b.second;  else break; }  return r; };
        auto scaled = [&](int v, int r) { return std::clamp(BEND_CENTER + (int)std::lround((double)(v - BEND_CENTER) * r / widest), 0, BEND_MAX); };
        std::vector<CtlEvent> nb;
        size_t li = 0;  int held = BEND_CENTER;
        std::vector<int64_t> change_ticks;  for (const auto& b : brlog[m]) change_ticks.push_back(b.first);
        std::sort(change_ticks.begin(), change_ticks.end());
        change_ticks.erase(std::unique(change_ticks.begin(), change_ticks.end()), change_ticks.end());
        size_t ci = 0;
        auto flush_changes = [&](int64_t until) {                                // range changes before 'until': the held bend is read again under the new range
            while (ci < change_ticks.size() && change_ticks[ci] < until) {
                const int64_t t = change_ticks[ci++];
                if (held != BEND_CENTER) nb.push_back({ t, scaled(held, range_at(t)) });
            }
        };
        for (; li < lb.size(); ++li) {
            flush_changes(lb[li].tick);
            held = lb[li].value;
            nb.push_back({ lb[li].tick, scaled(lb[li].value, range_at(lb[li].tick)) });
        }
        flush_changes(INT64_MAX);
        std::stable_sort(nb.begin(), nb.end(), [](const CtlEvent& a, const CtlEvent& b) { return a.tick < b.tick; });
        std::vector<CtlEvent> clean;
        for (const CtlEvent& e : nb) {
            if (!clean.empty() && clean.back().tick == e.tick) { clean.back().value = e.value;  continue; }
            if (!clean.empty() && clean.back().value == e.value) continue;
            clean.push_back(e);
        }
        const bool changed = clean.size() != lb.size() || !std::equal(clean.begin(), clean.end(), lb.begin(), [](const CtlEvent& x, const CtlEvent& y) { return x.tick == y.tick && x.value == y.value; });
        lb = std::move(clean);
        out.ch[m].bend_range = widest;
        if (changed) ++bend_rescaled;
    }

    // controllers go to every channel that carries a MIDI channel's notes; the knobs start where the file starts
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        MidiImport::Chan& oc = out.ch[c];
        if (oc.notes.empty()) { oc = MidiImport::Chan(); continue; }
        ++out.channels_used;
        const int mc = origin[c] >= 0 ? origin[c] : c;
        for (int t = 0; t < CTL_COUNT; ++t) oc.ctl[t] = lane[mc][t];
        for (int i = 0; i < NUM_CUSTOM; ++i) {
            oc.custom_cc[i] = custom_cc_[mc][i];
            oc.custom_wide[i] = cust_wide_[mc][i];
            if (!oc.custom_wide[i]) {                                                          // no LSB in the file: a plain 7 bit lane
                std::vector<CtlEvent> n7;
                for (CtlEvent e : oc.ctl[CTL_CUSTOM0 + i]) { e.value >>= 7;  if (n7.empty() || n7.back().value != e.value) n7.push_back(e); }
                oc.ctl[CTL_CUSTOM0 + i] = std::move(n7);
            }
        }
        if (cc11_seen[mc]) oc.expression = (cc11_lane[mc] && cc11_first_tick[mc] > 0 ? 127 : cc11_first[mc]) / 127.0f;
        if (!lane[mc][CTL_VOLUME].empty()) oc.volume = (float)lane[mc][CTL_VOLUME].front().value / 127.0f;
        if (!lane[mc][CTL_PAN].empty()) { const int v = lane[mc][CTL_PAN].front().value;  oc.pan = v <= 64 ? (float)(v - 64) / 64.0f : (float)(v - 64) / 63.0f; }
        // The bend range sits in the channel that parsed it: copy to channels split from the same MIDI channel
        if (origin[c] >= 0 && origin[c] != c) oc.bend_range = out.ch[origin[c]].bend_range;
        {   // reverb / chorus send and tuning: the value at the first note, else the first one the file sets, else none
            const int rv = rev_at[mc] >= 0 ? rev_at[mc] : rev_first[mc], cv = cho_at[mc] >= 0 ? cho_at[mc] : cho_first[mc];
            oc.send_rev = rv > 0 ? (float)rv / 127.0f : 0.0f;
            oc.send_cho = cv > 0 ? (float)cv / 127.0f : 0.0f;
            if (!oc.drum) {                                                           // drum kits do not tune or transpose
                oc.tune = std::clamp((int)std::lround((double)(fine_at[mc] - 8192) * 100.0 / 8192.0), -100, 100);
                oc.transpose = std::clamp(coarse_at[mc] - 64, -24, 24);
            }
        }
        oc.name = clean_channel_name(chan_name[mc]);
        if (mc == 9 && oc.drum) { std::string l; for (char ch : oc.name) l += (char)std::tolower((unsigned char)ch); if (l == "drums") oc.name.clear(); }   // our own default label
        std::stable_sort(oc.notes.begin(), oc.notes.end(), [](const NoteEvent& a, const NoteEvent& b) { return a.start < b.start; });
    }

    // tempo map: the first point is the start tempo; equal neighbours are dropped
    std::stable_sort(tempos.begin(), tempos.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    out.tempo.clear();
    out.tempo.push_back({ 0, 120.0 });
    for (const auto& tp : tempos) {
        double bpm = tp.second;
        if (bpm < BPM_MIN || bpm > BPM_MAX) { ++clamped_tempo;  bpm = std::clamp(bpm, BPM_MIN, BPM_MAX); }
        if (tp.first <= 0) { out.tempo[0].bpm = bpm;  continue; }
        if (out.tempo.back().tick == tp.first) { out.tempo.back().bpm = bpm;  continue; }
        if (std::fabs(out.tempo.back().bpm - bpm) < 0.005) continue;
        if (out.tempo.size() >= MAX_TEMPO) break;
        out.tempo.push_back({ tp.first, bpm });
    }

    if (truncated) out.warnings += ", " + std::to_string(truncated) + " damaged track(s) read as far as possible";
    if (full) out.warnings += ", stopped at " + std::to_string(MAX_NOTES) + " notes";
    if (ignored_progs) out.warnings += ", " + std::to_string(ignored_progs) + " instrument change(s) ignored (no free channel)";
    if (no_kit) out.warnings += ", the soundfont has no drum kit";
    out.ts_num = out.tsmap.at(0).num;  out.ts_den = out.tsmap.at(0).den;
    if (odd_ts) out.warnings += ", a time signature was not supported and is ignored";
    if (ts_changes) out.warnings += ", too many time signature changes: the rest ignored";
    if (out.ts_moved) out.warnings += ", " + std::to_string(out.ts_moved) + " time signature change" + (out.ts_moved > 1 ? "s" : "") + " moved to a bar line";
    if (clamped_tempo) out.warnings += ", tempo limited to 10-400 BPM";
    if (smpte) out.warnings += ", SMPTE timing laid out at 120 BPM";
    {   // the controllers that went to custom lanes, and the ones that found no lane
        std::string used, over;
        for (int m = 0; m < 16; ++m) for (int i = 0; i < NUM_CUSTOM; ++i) if (custom_cc_[m][i] >= 0 && !lane[m][CTL_CUSTOM0 + i].empty()) {
            const std::string n = "CC " + std::to_string(custom_cc_[m][i]);
            if (used.find(n + ",") == std::string::npos && used.find(n + ".") == std::string::npos) { if (!used.empty()) used += ", ";  used += n; }
        }
        for (const auto& kv : custom_over) { if (!over.empty()) over += ", ";  over += "CC " + std::to_string(kv.first); }
        if (!used.empty()) out.warnings += ", " + used + " in custom lanes";
        if (!over.empty()) out.warnings += ", " + over + " not used (a channel has eight custom lanes)";
    }
    if (send_changes) out.warnings += ", reverb / chorus send changes inside the song are not followed (the value at the first note is used)";
    if (tune_changes) out.warnings += ", tuning changes inside the song are not followed (the value at the first note is used)";
    {
        std::string ign;
        auto add = [&](const char* what) { if (!ign.empty()) ign += ", ";  ign += what; };
        auto has = [&](int cc) { return ignored_cc.count(cc) != 0; };
        if (has(76) || has(77) || has(78)) add("vibrato settings");
        if (has(99)) add("NRPN");
        if (aftertouch) add("aftertouch");
        if (sysex_other) add("SysEx");
        if (!ign.empty()) out.warnings += ", not used by this synth: " + ign;
        if (keypress_used) out.warnings += ", key pressure read as channel pressure (one value for all keys)";
        if (soft_notes) out.warnings += ", soft pedal: " + std::to_string(soft_notes) + " note" + (soft_notes > 1 ? "s" : "") + " made softer";
        if (sost_notes) out.warnings += ", sostenuto pedal: " + std::to_string(sost_notes) + " note" + (sost_notes > 1 ? "s" : "") + " held longer";
        if (bend_rescaled) out.warnings += ", the pitch bend range changes inside the song: the widest range is used and the bends are scaled to it";
    }
    return true;
}
