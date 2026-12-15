#include "project.h"
#include "sidechain.h"
#include "clap_host.h"
#include "notenames.h"

#include "audio.h"
#include "prefs.h"
#include "audiorec.h"
#include "padsio.h"
#include "mixlink.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <chrono>
#include <functional>
#include <cstring>
#include <future>
#include <thread>
#include <atomic>

fs::path project_dir() {
    const char* home = std::getenv("HOME");
    fs::path dir = fs::path(home ? home : ".") / "AverageSynthSoftware";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

// ---------------------------------------------------------------- project file
// A copy of everything a project file holds. The autosave is written from a copy by a background thread, so the GUI
// can keep editing while it runs (the live data must never be read from two threads at once).
struct ProjectData {
    int link[MIX_LINK_SLOTS] = {};                     // the mixer's fader link groups ("link" line; older files have none)
    std::vector<TempoPoint> tempo;
    int ts_num = 4, ts_den = 4;                        // time signature at the start
    std::vector<tsig::Point> ts_changes;               // later changes (the first point of the map is the start)
    int64_t loop_start = 0, loop_end = 0;  bool loop_on = false, loop_follow = false;     // loop region (loop_end <= loop_start: none)
    std::vector<SongMarker> markers;                   // ruler markers
    int key_root = -1;  bool key_minor = false;        // song key (-1 = none)
    notenames::CustomMap notenames;                    // the project's own note names (empty = the defaults of the app settings)
    std::string font;                                  // file name of the soundfont, "-" = none
    struct Ch { int preset; float volume, pan; int velocity; int mono; int transpose; int tune; int muted; int bend_range; float mod; int sustain; int want_bank, want_prog; float expression; float gain_db; float breath; int porta; int portatime; int portalegato; } ch[Synth::NUM_CHANNELS];
    float send[Synth::NUM_CHANNELS][NUM_AUX] = {};     // each channel's amount for each aux bus
    int   send_pre[Synth::NUM_CHANNELS] = {};          // bit k: the send to aux k is taken before the channel's fader
    float breath_bright[Synth::NUM_CHANNELS] = {};   // how much a closed breath darkens the brightness
    bool  oneshot[Synth::NUM_CHANNELS] = {};         // one-shot keys
    bool  custom_wide[Synth::NUM_CHANNELS][NUM_CUSTOM] = {};   // 14 bit lanes
    int   custom_cc[Synth::NUM_CHANNELS][NUM_CUSTOM] = {}, custom_target[Synth::NUM_CHANNELS][NUM_CUSTOM] = {};   // the custom lanes: CC number (-1 = free) and target
    float sfsend[Synth::NUM_CHANNELS] = {};            // trim of the soundfont's own reverb / chorus sends (-1..+1)
    float snd[Synth::NUM_CHANNELS][4] = {};            // WASTE sound controllers: brightness, resonance, release, attack (-1..+1)
    std::string name[Synth::NUM_CHANNELS];             // channel names ("" = the default label)
    FxSettings fx;                                     // reverb, chorus, equalizer
    ClapSlotSave clap[NUM_AUX];                        // the CLAP plugin of each aux whose type is Plugin
    float delay_start = 0.0f, delay_end = 0.0f;        // seconds of silence the .wav export adds before and after the song
    std::vector<NoteEvent> notes[Synth::NUM_CHANNELS]; // only notes that are long enough to be saved
    std::vector<CtlEvent>  ctl[Synth::NUM_CHANNELS][CTL_COUNT];   // bend, modulation, sustain
    std::string samptxt;                               // the channels' sample instruments: "sampler" lines (only channels that have a sound)
    std::string padtxt;                                // the Pads channel: "padhit" lines and the pad layout (the layout only with hits or when it is not the default)
    std::string arec;                                  // the audio recording channels: "arec" / "atake" lines (see audiorec.h)
    std::string origin;                                // autosave only: the project file this work belongs to
};

static ProjectData take_snapshot(const Synth& s) {
    ProjectData d;
    d.tempo = g_tempo;
    d.ts_num = g_ts_num.load();  d.ts_den = g_ts_den.load();
    for (int i = 1; i < g_tsmap.size(); ++i) d.ts_changes.push_back(g_tsmap.at(i));
    d.loop_start = s.loop_start;  d.loop_end = s.loop_end;  d.loop_on = s.loop_on;  d.loop_follow = s.loop_follow;
    d.markers = s.markers;  d.key_root = s.key_root;  d.key_minor = s.key_minor;
    for (int i = 0; i < MIX_LINK_SLOTS; ++i) d.link[i] = g_mix_link[i];
    d.font  = s.font_index >= 0 ? s.fonts[s.font_index].filename().string() : std::string("-");
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        d.ch[c] = { s.ch[c].preset, s.ch[c].volume, s.ch[c].pan, s.ch[c].velocity, g_ch_mono[c].load() ? 1 : 0, s.ch[c].transpose, s.ch[c].tune, s.ch[c].muted ? 1 : 0, s.ch[c].bend_range, s.ch[c].mod, s.ch[c].sustain ? 1 : 0, s.ch[c].want_bank, s.ch[c].want_prog, s.ch[c].expression, s.ch[c].gain_db, s.ch[c].breath, s.ch[c].porta ? 1 : 0, s.ch[c].portatime, s.ch[c].portalegato ? 1 : 0 };
        for (int k = 0; k < 4; ++k) d.snd[c][k] = s.ch[c].snd[k];
        d.sfsend[c] = s.ch[c].sfsend;
        for (int k = 0; k < NUM_AUX; ++k) { d.send[c][k] = g_ch_send[c][k].load();  if (g_ch_send_pre[c][k].load()) d.send_pre[c] |= 1 << k; }
        d.name[c] = s.ch[c].name;
        if (!s.ch[c].smp.zones.empty()) {
            const Synth::SampleCfg& k = s.ch[c].smp;
            std::ostringstream os;
            os << "sampler " << c << " on=" << (k.on ? 1 : 0) << " mode=" << k.shift << " a=" << k.attack << " d=" << k.decay << " s=" << k.sustain << " r=" << k.release << " fc=" << k.cutoff << " fq=" << k.reso << " fa=" << k.fenv << " fd=" << k.fdec << " pa=" << k.penv << " pd=" << k.pdec << " fm=" << (k.formant ? 1 : 0) << "\n";
            for (const Synth::SampleZoneCfg& z : k.zones)
                os << "szone " << c << " root=" << z.root << " fine=" << z.fine << " st=" << z.start << " en=" << z.end << " loop=" << (z.loop ? 1 : 0) << " ls=" << z.loop_start << " le=" << z.loop_end
                   << " gain=" << z.gain << " scale=" << z.scale << " lo=" << z.lo << " hi=" << z.hi << " vlo=" << z.vlo << " vhi=" << z.vhi << " file=" << z.file << "\n";
            d.samptxt += os.str();
        }
        for (const NoteEvent& n : s.tracks[c].notes) if (n.length > 0) d.notes[c].push_back(n);
        for (int t = 0; t < CTL_COUNT; ++t) d.ctl[c][t] = s.tracks[c].ctl[t];
        d.breath_bright[c] = s.ch[c].breath_bright;  d.oneshot[c] = s.ch[c].oneshot;
        for (int i = 0; i < NUM_CUSTOM; ++i) { d.custom_cc[c][i] = s.ch[c].custom_cc[i];  d.custom_target[c][i] = s.ch[c].custom_target[i];  d.custom_wide[c][i] = s.ch[c].custom_wide[i]; }
    }
    fx_get(d.fx);
    for (int k = 0; k < NUM_AUX; ++k) if (d.fx.aux[k].type == AUXT_PLUGIN) d.clap[k] = clap_slot_save(k);
    d.delay_start = g_export_delay_start.load();  d.delay_end = g_export_delay_end.load();
    d.notenames = notenames::g_proj;
    d.arec = arec::to_text();
    {
        std::ostringstream os;
        os << std::setprecision(9);
        if (g_pad_level.load() != 1.0f || g_pad_mute.load()) os << "padch " << g_pad_level.load() << ' ' << (g_pad_mute.load() ? 1 : 0) << "\n";   // the Pads strip
        for (const Synth::PadHit& h : s.pad_hits) os << "padhit " << h.tick << ' ' << h.slot << ' ' << (h.on ? 1 : 0) << ' ' << h.mode << ' ' << h.gain << "\n";   // the recorded pad performance ...
        if (!s.pad_hits.empty() || padsio::differs_from_default(s.pads)) padsio::write(os, s.pads);   // ... with the layout it was played on, and the layout alone when it is not the default (pads set up but not played yet)
        d.padtxt = os.str();
    }
    return d;
}

// ---- file format version
// Line 1 of a project file is "ASSPROJ <n>". Version 1 had positional "ch" lines (every new setting was added at
// the end of the line). Version 2 writes "ch <n> key=value ..." instead: the loader reads the keys it knows, skips
// the ones it does not and uses a default for the missing ones, so a setting can be added without a new version.
// Raise PROJECT_VERSION only when an older loader could not make sense of the file at all.
static constexpr int PROJECT_VERSION = 2;

// 1 or 2 for "ASSPROJ <n>", 0 if the line is not a project header at all, -1 for a version this build does not know.
static int project_header_version(const std::string& line) {
    std::string t = line;
    while (!t.empty() && (t.back() == '\r' || t.back() == ' ')) t.pop_back();
    if (t.rfind("ASSPROJ ", 0) != 0) return 0;
    const char* p = t.c_str() + 8;
    char* end = nullptr;
    long v = std::strtol(p, &end, 10);
    if (end == p || *end != '\0') return 0;
    return (v >= 1 && v <= PROJECT_VERSION) ? (int)v : -1;
}

// The "key=value" words left on a line. Words without "=" and values that are not finite numbers are skipped.
static std::map<std::string, double> read_pairs(std::istream& in) {
    std::map<std::string, double> m;
    std::string word;
    while (in >> word) {
        size_t eq = word.find('=');
        if (eq == 0 || eq == std::string::npos) continue;
        const char* p = word.c_str() + eq + 1;
        char* end = nullptr;
        double v = std::strtod(p, &end);
        if (end == p || *end != '\0' || !std::isfinite(v)) continue;
        m[word.substr(0, eq)] = v;
    }
    return m;
}

// The text of a project file. Used for saving and for the autosave.
static void write_project(const ProjectData& d, std::ostream& f, size_t& total, bool with_origin = false) {
    f << std::setprecision(9);
    f << "ASSPROJ " << PROJECT_VERSION << "\n";
    if (with_origin) f << "origin " << d.origin << "\n";          // load_project skips lines it does not know
    f << "bpm " << d.tempo[0].bpm << "\n";                         // starting tempo
    for (size_t i = 1; i < d.tempo.size(); ++i)                    // tempo changes inside the song
        f << "tempo " << d.tempo[i].tick << ' ' << d.tempo[i].bpm << "\n";
    f << "timesig " << d.ts_num << ' ' << d.ts_den << "\n";       // older versions skip this line; older files have none (4/4)
    for (const tsig::Point& p : d.ts_changes) f << "tschange " << p.tick << ' ' << p.num << ' ' << p.den << "\n";   // later signatures (older versions skip them)
    if (d.loop_end > d.loop_start) f << "loop " << (d.loop_on ? 1 : 0) << ' ' << d.loop_start << ' ' << d.loop_end << ' ' << (d.loop_follow ? 1 : 0) << "\n";   // older versions skip it
    if (d.key_root >= 0) f << "key " << d.key_root << ' ' << (d.key_minor ? 1 : 0) << "\n";            // older versions skip it
    for (const auto& kv : d.notenames) f << "notename " << kv.first << ' ' << kv.second << "\n";   // custom note names; the name is the rest of the line; older versions skip it
    for (const SongMarker& m : d.markers) f << "marker " << m.tick << ' ' << m.name << "\n";        // the name is the rest of the line
    { bool any = false;  for (int i = 0; i < MIX_LINK_SLOTS; ++i) any = any || d.link[i] != 0;
      if (any) { f << "link";  for (int i = 0; i < MIX_LINK_SLOTS; ++i) f << ' ' << d.link[i];  f << "\n"; } }   // older versions skip it
    f << "delay " << d.delay_start << ' ' << d.delay_end << "\n";   // export lead-in / tail in seconds; older versions skip this line, older files have none (0 0)
    f << "font " << d.font << "\n";
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        f << "ch " << c << " preset=" << d.ch[c].preset << " volume=" << d.ch[c].volume << " pan=" << d.ch[c].pan
          << " velocity=" << d.ch[c].velocity << " mono=" << d.ch[c].mono << " transpose=" << d.ch[c].transpose
          << " tune=" << d.ch[c].tune << " muted=" << d.ch[c].muted << " bend_range=" << d.ch[c].bend_range
          << " mod=" << d.ch[c].mod << " sustain=" << d.ch[c].sustain
          << " bank=" << d.ch[c].want_bank << " program=" << d.ch[c].want_prog << " expression=" << d.ch[c].expression << " gain=" << d.ch[c].gain_db << " breath=" << d.ch[c].breath << " porta=" << d.ch[c].porta << " portatime=" << d.ch[c].portatime << " legato=" << d.ch[c].portalegato
          << " reverb=" << d.send[c][FX_REVERB] << " chorus=" << d.send[c][FX_CHORUS] << " send3=" << d.send[c][2] << " send4=" << d.send[c][3] << " sendpre=" << d.send_pre[c]
          << " bright=" << d.snd[c][SND_BRIGHT] << " resonance=" << d.snd[c][SND_RES] << " release=" << d.snd[c][SND_RELEASE] << " attack=" << d.snd[c][SND_ATTACK] << " sfsend=" << d.sfsend[c];
        if (d.breath_bright[c] > 0.0f) f << " breathbright=" << d.breath_bright[c];
        if (d.oneshot[c]) f << " oneshot=1";
        for (int i = 0; i < NUM_CUSTOM; ++i) if (d.custom_cc[c][i] >= 0 || d.custom_target[c][i] != 0) f << " cust" << i << "=" << d.custom_cc[c][i] << " cust" << i << "t=" << d.custom_target[c][i] << (d.custom_wide[c][i] ? " cust" + std::to_string(i) + "w=1" : std::string());     // the custom lanes (only the ones in use)
        f << "\n";     // the wanted instrument (-1: none); older versions skip the keys
    }
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c)
        if (!d.name[c].empty()) f << "chname " << c << ' ' << d.name[c] << "\n";           // "chname <channel> <name to the end of the line>": only named channels; older versions skip it
    // effects: "fx reverb=<on> size= damp= width= predelay= rmix= chorus=<on> rate= depth= cmix=", "eq on=<0/1> bands=<n>", "eqband <i> type= freq= gain= q=" (older versions skip these lines)
    {   // the "fx" line is what older versions read (a reverb and a chorus): it carries the first reverb aux and the first chorus aux (their settings, even when switched off or an aux has another type).
        // The aux lines below it are the full picture: "aux <k> type= on= mute= bal=", then "auxrev <k> ...", "auxcho <k> ...", "auxdly <k> ..." (older versions skip them).
        int ri = 0, ci = 1;
        for (int k = NUM_AUX - 1; k >= 0; --k) { if (d.fx.aux[k].type == AUXT_REVERB) ri = k;  if (d.fx.aux[k].type == AUXT_CHORUS) ci = k; }
        const AuxCfg& ra = d.fx.aux[ri];  const AuxCfg& ca = d.fx.aux[ci];
        f << "fx reverb=" << (ra.type == AUXT_REVERB && ra.on ? 1 : 0) << " size=" << ra.rev.size << " damp=" << ra.rev.damp << " width=" << ra.rev.width
          << " predelay=" << ra.rev.predelay_ms << " rmix=" << ra.rev.mix << " chorus=" << (ca.type == AUXT_CHORUS && ca.on ? 1 : 0)
          << " rate=" << ca.cho.rate << " depth=" << ca.cho.depth << " cmix=" << ca.cho.mix << "\n";
        for (int k = 0; k < NUM_AUX; ++k) {
            const AuxCfg& a = d.fx.aux[k];
            f << "aux " << k << " type=" << a.type << " on=" << (a.on ? 1 : 0) << " mute=" << (a.mute ? 1 : 0) << " bal=" << a.bal << " sc=" << a.sidechain << "\n";
            f << "auxrev " << k << " size=" << a.rev.size << " damp=" << a.rev.damp << " width=" << a.rev.width << " predelay=" << a.rev.predelay_ms << " mix=" << a.rev.mix << "\n";
            f << "auxcho " << k << " rate=" << a.cho.rate << " depth=" << a.cho.depth << " mix=" << a.cho.mix << "\n";
            f << "auxdly " << k << " sync=" << (a.dly.sync ? 1 : 0) << " div=" << a.dly.div << " ms=" << a.dly.time_ms << " feedback=" << a.dly.feedback << " damp=" << a.dly.damp
              << " pingpong=" << (a.dly.pingpong ? 1 : 0) << " mix=" << a.dly.mix << "\n";
            fx::gen_write(f, k, a.gen);
            if (a.type == AUXT_PLUGIN && !d.clap[k].empty()) {          // "auxclap <k> <path> <id> <name> <state> <params>": text in hex, "-" = none (older versions skip the line)
                const ClapSlotSave& c = d.clap[k];
                auto hx = [](const std::string& t) { static const char* H = "0123456789abcdef";  std::string o;  for (unsigned char ch : t) { o += H[ch >> 4];  o += H[ch & 15]; }  return o.empty() ? std::string("-") : o; };
                std::string st = "-";
                if (!c.state.empty()) { static const char* H = "0123456789abcdef";  st.clear();  for (uint8_t b : c.state) { st += H[b >> 4];  st += H[b & 15]; } }
                std::ostringstream ps;  ps << std::setprecision(17);
                for (size_t i = 0; i < c.params.size(); ++i) ps << (i ? "," : "") << c.params[i].first << ":" << c.params[i].second;
                f << "auxclap " << k << " " << hx(c.path) << " " << hx(c.id) << " " << hx(c.name) << " " << st << " " << (c.params.empty() ? std::string("-") : ps.str()) << "\n";
            }
        }
        f << "vocoder on=" << (d.fx.voc.on ? 1 : 0) << " mute=" << (d.fx.voc.mute ? 1 : 0) << " bal=" << d.fx.voc.bal << "\n";
        fx::gen_write(f, NUM_AUX, d.fx.voc.gen);                                   // (the vocoder's numbers: "auxgen" with the index after the last aux)
    }
    f << "eq on=" << (d.fx.eq.on ? 1 : 0) << " bands=" << d.fx.eq.bands << "\n";
    for (int i = 0; i < fx::EQ_MAX_BANDS; ++i)
        f << "eqband " << i << " type=" << d.fx.eq.b[i].type << " freq=" << d.fx.eq.b[i].freq << " gain=" << d.fx.eq.b[i].gain << " q=" << d.fx.eq.b[i].q << "\n";
    // channel equalizers: "ceq <channel> on= bands=" and "ceqband <channel> <i> type= freq= gain= q=", only for channels whose equalizer is not the default (off, flat)
    for (int c = 0; c < EQ_SLOTS; ++c) {                                        // (16 and 17 = Rec 1 / Rec 2)
        const fx::EqParams& e = d.fx.ch_eq[c];
        if (e == fx::EqParams()) continue;
        f << "ceq " << c << " on=" << (e.on ? 1 : 0) << " bands=" << e.bands << "\n";
        for (int i = 0; i < fx::EQ_MAX_BANDS; ++i)
            f << "ceqband " << c << ' ' << i << " type=" << e.b[i].type << " freq=" << e.b[i].freq << " gain=" << e.b[i].gain << " q=" << e.b[i].q << "\n";
    }
    total = 0;
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        f << "track " << c << ' ' << d.notes[c].size() << "\n";
        for (const NoteEvent& n : d.notes[c]) f << n.start << ' ' << n.length << ' ' << n.note << ' ' << n.velocity << "\n";
        total += d.notes[c].size();
    }
    // controller changes, one per line: "cc <channel> <bend|mod|sustain|volume|pan|bright|resonance|release|attack|pressure|expression|breath|porta|portatime> <tick> <value>"
    static const char* CTL_NAME[CTL_COUNT] = { "bend", "mod", "sustain", "volume", "pan", "bright", "resonance", "release", "attack", "pressure", "expression", "breath", "porta", "portatime", "legato", "custom0", "custom1", "custom2", "custom3", "custom4", "custom5", "custom6", "custom7" };
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c)
        for (int t = 0; t < CTL_COUNT; ++t)
            for (const CtlEvent& e : d.ctl[c][t]) f << "cc " << c << ' ' << CTL_NAME[t] << ' ' << e.tick << ' ' << e.value << "\n";
    f << d.samptxt;                                                // "sampler <ch> on= root= ... file=<name>" (a channel that plays its own sound); older versions skip these lines
    f << d.padtxt;                                                 // "padhit <tick> <slot> <on> <mode> <gain>", then "pad" / "padsample" / "padfx"; older versions skip these lines
    f << d.arec;                                                   // "arec <ch> level= balance= mute=" / "atake <ch> <start frame> <file>"; older versions skip these lines
    f << "end\n";
}

// Has anything a project file holds changed? A hash straight from the live data, no copy and no text: well under a
// millisecond for 100 000 notes, so the GUI thread can do it twice a second. Keep it in step with write_project().
uint64_t project_fingerprint(const Synth& s) {
    uint64_t h = 0x9E3779B97F4A7C15ull;
    auto mix = [&h](uint64_t v) { h = (h ^ v) * 0xFF51AFD7ED558CCDull;  h ^= h >> 32; };
    auto bits = [](float v) { uint32_t u;  std::memcpy(&u, &v, 4);  return (uint64_t)u; };
    auto bitsd = [](double v) { uint64_t u;  std::memcpy(&u, &v, 8);  return u; };
    for (const TempoPoint& tp : g_tempo) { mix((uint64_t)tp.tick);  mix(bitsd(tp.bpm)); }
    mix(0x300000000ull + ((uint64_t)g_ts_num.load() << 8) + (uint64_t)g_ts_den.load());
    for (int i = 1; i < g_tsmap.size(); ++i) { mix(0x700000000ull + (uint64_t)g_tsmap.at(i).tick);  mix(((uint64_t)g_tsmap.at(i).num << 8) + (uint64_t)g_tsmap.at(i).den); }
    mix(0x400000000ull + (s.loop_on ? 1 : 0) + (s.loop_follow ? 2 : 0));  mix((uint64_t)s.loop_start);  mix((uint64_t)s.loop_end);
    mix(0x500000000ull + (uint64_t)(s.key_root + 1) * 2 + (s.key_minor ? 1 : 0));
    for (const SongMarker& m : s.markers) { mix(0x600000000ull + (uint64_t)m.tick);  for (char ch : m.name) mix((unsigned char)ch); }
    if (s.font_index >= 0) for (char ch : s.fonts[s.font_index].filename().string()) mix((unsigned char)ch);
    else mix(0xFFFF);
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        mix((uint64_t)s.ch[c].preset);  mix((uint64_t)(int64_t)s.ch[c].want_bank);  mix((uint64_t)(int64_t)s.ch[c].want_prog);  mix(bits(s.ch[c].volume));  mix(bits(s.ch[c].pan));
        mix((uint64_t)s.ch[c].velocity);  mix(g_ch_mono[c].load() ? 1 : 0);
        mix((uint64_t)(int64_t)s.ch[c].tune);  mix(s.ch[c].muted ? 1 : 0);
        uint64_t count = 0;
        for (const NoteEvent& n : s.tracks[c].notes) {
            if (n.length <= 0) continue;
            ++count;
            mix((uint64_t)n.start);  mix((uint64_t)n.length);  mix(((uint64_t)n.note << 32) | (uint32_t)n.velocity);
        }
        mix(0x100000000ull + count);
        for (int t = 0; t < CTL_COUNT; ++t) {
            mix(0x200000000ull + ((uint64_t)t << 32) + s.tracks[c].ctl[t].size());
            for (const CtlEvent& e : s.tracks[c].ctl[t]) { mix((uint64_t)e.tick);  mix((uint64_t)(uint32_t)e.value); }
        }
        for (int i = 0; i < NUM_CUSTOM; ++i) mix(0xC00000000ull + ((uint64_t)(uint32_t)(s.ch[c].custom_cc[i] + 1) << 8) + (uint64_t)s.ch[c].custom_target[i] + (s.ch[c].custom_wide[i] ? 0x10000ull : 0ull));
        mix((uint64_t)(int64_t)s.ch[c].transpose);
        mix((uint64_t)(int64_t)s.ch[c].bend_range);  mix(bits(s.ch[c].mod));  mix(s.ch[c].sustain ? 1 : 0);  mix(bits(s.ch[c].expression));  mix(bits(s.ch[c].gain_db));  mix(bits(s.ch[c].breath));  mix(bits(s.ch[c].breath_bright));  mix(s.ch[c].porta ? 1 : 0);  mix((uint64_t)s.ch[c].portatime);  mix(s.ch[c].portalegato ? 1 : 0);  mix(s.ch[c].oneshot ? 0x4F53ull : 0ull);
        for (int k = 0; k < 4; ++k) mix(bits(s.ch[c].snd[k]));
        mix(bits(s.ch[c].sfsend));
        for (int k = 0; k < NUM_AUX; ++k) { mix(bits(g_ch_send[c][k].load()));  mix(g_ch_send_pre[c][k].load() ? 1 : 0); }
        mix(0x700000000ull + s.ch[c].name.size());  for (unsigned char ch : s.ch[c].name) mix(ch);
        {
            const Synth::SampleCfg& k = s.ch[c].smp;
            mix(0xA00000000ull + k.zones.size() + (k.on ? 100 : 0) + (k.shift * 200) + (k.formant ? 1000 : 0));
            for (float v : { k.attack, k.decay, k.sustain, k.release, k.cutoff, k.reso, k.fenv, k.fdec, k.penv, k.pdec }) mix(bits(v));
            for (const Synth::SampleZoneCfg& z : k.zones) {
                mix(0xB00000000ull + z.file.size() + (z.loop ? 100 : 0));  for (unsigned char ch : z.file) mix(ch);
                mix((uint64_t)(int64_t)z.root);  mix((uint64_t)(int64_t)z.lo);  mix((uint64_t)(int64_t)z.hi);  mix((uint64_t)(int64_t)z.vlo);  mix((uint64_t)(int64_t)z.vhi);
                for (float v : { z.fine, z.start, z.end, z.loop_start, z.loop_end, z.gain, z.scale }) mix(bits(v));
            }
        }
    }
    mix(0x700000000ull);  for (int i = 0; i < MIX_LINK_SLOTS; ++i) mix((uint64_t)g_mix_link[i]);
    mix(0x600000000ull);  mix(bits(g_export_delay_start.load()));  mix(bits(g_export_delay_end.load()));
    mix(arec::fingerprint());
    mix(bits(g_pad_level.load()) + (g_pad_mute.load() ? 77 : 0));
    if (!s.pad_hits.empty() || padsio::differs_from_default(s.pads)) {   // the pad layout is part of the project when it is saved with it
        mix(0xA00000000ull);
        for (int b = 0; b < PAD_BANKS; ++b)
            for (int i = 0; i < PAD_COUNT; ++i) {
                const Pad& p = s.pads.pad[b][i];
                mix((uint64_t)(p.type * 1000 + p.value) + 1);
                if (p.type == PAD_SAMPLE) { for (unsigned char ch : p.path) mix(ch);  mix((uint64_t)p.mode * 10 + (uint64_t)p.sync);  mix(bits(p.gain));  mix(bits(p.send_rev));  mix(bits(p.send_cho));  mix(bits(p.send_x[0]));  mix(bits(p.send_x[1])); }
            }
    }
    for (const Synth::PadHit& h : s.pad_hits) { mix(0x900000000ull + (uint64_t)h.tick);  mix((uint64_t)h.slot * 4 + (h.on ? 1 : 0) + (uint64_t)h.mode * 100);  mix(bits(h.gain)); }
    for (const auto& kv : notenames::g_proj) { mix(0x800000000ull + (uint64_t)kv.first);  for (unsigned char ch : kv.second) mix(ch); }
    {
        FxSettings f;  fx_get(f);
        mix(0x500000000ull + (f.eq.on ? 4 : 0) + ((uint64_t)f.eq.bands << 8));
        for (int k = 0; k < NUM_AUX; ++k) {
            const AuxCfg& a = f.aux[k];
            mix(0x510000000ull + (uint64_t)k * 16 + (uint64_t)a.type + (a.on ? 4096 : 0) + (a.mute ? 8192 : 0) + (a.dly.sync ? 16384 : 0) + (a.dly.pingpong ? 32768 : 0) + ((uint64_t)a.dly.div << 20));
            for (float v : { a.rev.size, a.rev.damp, a.rev.width, a.rev.predelay_ms, a.rev.mix, a.cho.rate, a.cho.depth, a.cho.mix, a.bal, a.dly.time_ms, a.dly.feedback, a.dly.damp, a.dly.mix }) mix(bits(v));
        }
        for (int k = 0; k < NUM_AUX; ++k) if (f.aux[k].type == AUXT_PLUGIN) {       // the plugin and its parameter values
            for (char ch : clap_slot_name(k)) mix((unsigned char)ch);
            if (const std::vector<ClapParamInfo>* ps = clap_slot_params(k)) for (size_t i = 0; i < ps->size(); ++i) mix(bitsd(clap_slot_param_get(k, i)));
        }
        for (const fx::EqBand& b : f.eq.b) { mix((uint64_t)b.type);  mix(bits(b.freq));  mix(bits(b.gain));  mix(bits(b.q)); }
        {   // the vocoder unit
            const AuxCfg& a = f.voc;
            mix(0x520000000ull + (a.on ? 4096 : 0) + (a.mute ? 8192 : 0));  mix(bits(a.bal));  mix(0x530000000ull + (uint64_t)a.sidechain);
            for (int i = 0; i < fx::GEN_MAX; ++i) mix(bits(a.gen.v[fx::GEN_VOCODER][i]));
        }
        for (int c = 0; c < EQ_SLOTS; ++c) {                                            // the channel equalizers (only those that are not the default)
            const fx::EqParams& e = f.ch_eq[c];
            if (e == fx::EqParams()) continue;
            mix(0x800000000ull + (uint64_t)c * 16 + (e.on ? 1 : 0) + ((uint64_t)e.bands << 40));
            for (const fx::EqBand& b : e.b) { mix((uint64_t)b.type);  mix(bits(b.freq));  mix(bits(b.gain));  mix(bits(b.q)); }
        }
    }
    return h;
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
        write_project(take_snapshot(s), f, total);
        f.flush();
        if (!f) { msg = "Write failed (disk full?)"; return false; }
        msg = "Saved " + path.filename().string() + " (" + std::to_string(total) + " notes)";
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) { msg = "Couldn't finish saving: " + ec.message(); return false; }
    s.lost_font.clear();                                             // the file now names the soundfont in use
    project_mark_clean(s);                                           // saved: nothing unsaved any more
    project_autosave_discard();                                      // ... so the autosave is not needed
    return true;
}

// The text a .asproj file of the project as it is now would hold (a package puts it into its .zip; nothing is saved, nothing is marked clean).
std::string project_to_text(const Synth& s) {
    std::ostringstream os;
    size_t total = 0;
    write_project(take_snapshot(s), os, total);
    return os.str();
}

// ---- the soundfont beside the project (background copy)
namespace {
std::thread       g_fc_thread;
std::atomic<bool> g_fc_running{false};
std::atomic<bool> g_fc_done{false};
std::string       g_fc_msg;                    // written by the worker before g_fc_done is set
bool              g_fc_ok = false;

void fc_worker(fs::path src, fs::path dst) {
    const fs::path part = dst.string() + ".part";
    bool ok = false;
    {
        std::ifstream in(src, std::ios::binary);
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        if (in && out) {
            std::vector<char> buf(1 << 20);
            while (in) {
                in.read(buf.data(), (std::streamsize)buf.size());
                const std::streamsize n = in.gcount();
                if (n > 0) out.write(buf.data(), n);
                if (!out) break;
            }
            out.flush();
            ok = in.eof() && (bool)out;
        }
    }
    std::error_code ec;
    if (ok) { fs::rename(part, dst, ec);  ok = !ec; }
    if (!ok) fs::remove(part, ec);
    g_fc_msg = ok ? "Copied " + src.filename().string() + " next to the project"
                  : "Couldn't copy " + src.filename().string() + " next to the project (disk full?)";
    g_fc_ok = ok;
    g_fc_done = true;
}
}  // namespace

bool project_copy_font_start(const Synth& s, const fs::path& project_file, std::string& msg) {
    msg.clear();
    if (s.font_index < 0 || s.font_index >= (int)s.fonts.size()) return false;
    if (g_fc_running.load()) { msg = "A soundfont copy is still running";  return false; }
    const fs::path src = s.fonts[(size_t)s.font_index];
    fs::path dir = project_file.parent_path();
    if (dir.empty()) dir = ".";
    const fs::path dst = dir / src.filename();
    std::error_code ec;
    if (fs::equivalent(src, dst, ec)) return false;                       // the project is saved in the soundfont's own folder
    ec.clear();
    const auto src_size = fs::file_size(src, ec);
    if (ec) { msg = "Can't read " + src.filename().string();  return false; }
    ec.clear();
    if (fs::exists(dst, ec) && fs::file_size(dst, ec) == src_size) return false;   // already there
    if (g_fc_thread.joinable()) g_fc_thread.join();
    g_fc_done = false;
    g_fc_running = true;
    g_fc_thread = std::thread(fc_worker, src, dst);
    msg = "Copying " + src.filename().string() + " (" + std::to_string((unsigned long long)(src_size / (1024 * 1024))) + " MB) next to the project ...";
    return true;
}

bool project_copy_font_running() { return g_fc_running.load(); }

bool project_copy_font_poll(std::string& msg, bool& ok) {
    if (!g_fc_running.load() || !g_fc_done.exchange(false)) return false;
    if (g_fc_thread.joinable()) g_fc_thread.join();
    g_fc_running = false;
    msg = g_fc_msg;
    ok = g_fc_ok;
    return true;
}

void project_copy_font_shutdown() {
    if (g_fc_thread.joinable()) g_fc_thread.join();
    g_fc_running = false;
}

bool load_project(Synth& s, const fs::path& path, std::string& msg) {
    if (g_transport_running.load()) { msg = "Stop playing or recording first"; return false; }

    std::ifstream f(path);
    if (!f) { msg = "Can't open " + path.filename().string(); return false; }

    std::string line;
    int version = 0;
    if (std::getline(f, line)) version = project_header_version(line);
    if (version == 0) { msg = "Not a project file"; return false; }
    if (version < 0) { msg = "This project was made by a newer version of the program"; return false; }

    // Parse everything first, so a bad file never leaves the synth half-loaded.
    struct Cfg { int preset = 0; float volume = 1.0f, pan = 0.0f; int velocity = 102; bool mono = false; int transpose = 0; int tune = 0; bool muted = false;
                int bend_range = Synth::ChannelCfg{}.bend_range; float mod = Synth::ChannelCfg{}.mod; bool sustain = false; float expression = 1.0f; float gain_db = 0.0f; float breath = 1.0f; bool porta = false; int portatime = 64; bool portalegato = false; float breath_bright = 0.0f; bool oneshot = false; bool custom_wide[NUM_CUSTOM] = {}; int custom_cc[NUM_CUSTOM] = { -1, -1, -1, -1, -1, -1, -1, -1 }, custom_target[NUM_CUSTOM] = { 0, 0, 0, 0, 0, 0, 0, 0 };
                 int want_bank = -1, want_prog = -1; float send_rev = 0.0f, send_cho = 0.0f, send_x[2] = { 0.0f, 0.0f }; int send_pre = 0; float snd[4] = { 0, 0, 0, 0 }; float sfsend = 0.0f; };
    double bpm = 120.0;
    int ts_num = 4, ts_den = 4;
    std::vector<tsig::Point> ts_changes;                             // "tschange" lines (older files have none)
    int64_t loop_start = 0, loop_end = 0;  bool loop_on = false, loop_follow = false;
    std::vector<SongMarker> markers;  int key_root = -1;  bool key_minor = false;   // "marker" / "key" lines (older files have none)
    notenames::CustomMap note_names;                                 // "notename" lines (older files have none)
    std::vector<TempoPoint> changes;                                 // "tempo <tick> <bpm>" lines (older files have none)
    std::string font;
    Cfg cfg[Synth::NUM_CHANNELS];
    std::string names[Synth::NUM_CHANNELS];                         // "chname" lines (older files have none)
    Synth::SampleCfg samples[Synth::NUM_CHANNELS];                  // "sampler" lines (older files have none)
    ClapSlotSave claps[NUM_AUX];                                     // "auxclap" lines
    FxSettings fxs;                                                  // "fx", "aux...", "eq", "eqband" lines (older files have none: all defaults)
    bool saw_aux = false;                                            // an "aux" line was read: the file is from a version that has aux buses
    float delay_start = 0.0f, delay_end = 0.0f;                      // "delay" line (older files have none)
    int link[MIX_LINK_SLOTS] = {};                                   // "link" line (older files have none)
    std::vector<NoteEvent> notes[Synth::NUM_CHANNELS];
    std::vector<CtlEvent>  ctl[Synth::NUM_CHANNELS][CTL_COUNT];     // "cc" lines (files from before controller recording have none)
    std::vector<Synth::PadHit> pad_hits;  PadSet pad_layout;  bool pad_layout_read = false;  float pad_level = 1.0f;  bool pad_mute = false;      // "padhit" and pad lines (older files have none)
    arec::Parsed audio;                                              // "arec" / "atake" lines (older files have none)
    bool complete = false;

    constexpr int64_t MAX_TICK = 1'000'000'000'000;      // far beyond any real song; keeps start + length from overflowing
    while (std::getline(f, line)) {
        std::istringstream in(line);
        std::string key;
        in >> key;
        if (key == "bpm") {
            in >> bpm;
        } else if (key == "loop") {
            int on = 0;  int64_t a = 0, b = 0;
            if (in >> on >> a >> b && a >= 0 && b > a && b <= MAX_TICK) { loop_on = on != 0;  loop_start = a;  loop_end = b;  int f = 0;  if (in >> f) loop_follow = f != 0; }
        } else if (key == "key") {
            int r = -1, mi = 0;
            if (in >> r >> mi && r >= 0 && r < 12) { key_root = r;  key_minor = mi != 0; }
        } else if (key == "notename") {
            int n = -1;  std::string nm;
            if (in >> n && n >= 0 && n <= 127) { std::getline(in >> std::ws, nm);  nm = notenames::clean(nm);  if (!nm.empty()) note_names[n] = nm; }
        } else if (key == "marker") {
            int64_t tk = 0;  std::string nm;
            if (in >> tk && tk >= 0 && tk <= MAX_TICK && (int)markers.size() < MAX_MARKERS) { std::getline(in >> std::ws, nm);  markers.push_back({ tk, clean_marker_name(nm) }); }
        } else if (key == "delay") {
            float a = 0.0f, b = 0.0f;
            if (in >> a >> b) { delay_start = std::clamp(a, 0.0f, EXPORT_DELAY_MAX);  delay_end = std::clamp(b, 0.0f, EXPORT_DELAY_MAX); }
        } else if (key == "link") {
            for (int i = 0; i < MIX_LINK_SLOTS; ++i) { int g = 0;  if (!(in >> g)) break;  link[i] = std::clamp(g, 0, MIX_LINK_GROUPS); }
        } else if (key == "timesig") {
            int n = 4, d = 4;
            if (in >> n >> d) { ts_num = tsig::clamp_num(n);  ts_den = tsig::clamp_den(d); }
        } else if (key == "tschange") {
            int64_t tk = 0;  int n = 4, d = 4;
            if (in >> tk >> n >> d && tk > 0 && tk <= MAX_TICK && (int)ts_changes.size() < tsig::MAX_POINTS) ts_changes.push_back({ tk, n, d });
        } else if (key == "tempo") {
            TempoPoint tp{};
            if (in >> tp.tick >> tp.bpm && tp.tick > 0 && tp.tick <= MAX_TICK) changes.push_back(tp);
        } else if (key == "font") {
            std::getline(in >> std::ws, font);
        } else if (key == "ch") {
            int c = -1;
            if (!(in >> c) || c < 0 || c >= Synth::NUM_CHANNELS) continue;
            Cfg v;
            if (version == 1) {
                // Version 1: "ch c preset volume pan velocity mono [transpose [tune [muted]]]". The later fields are
                // missing in older files and stay at their defaults.
                int mono = 0;
                if (in >> v.preset >> v.volume >> v.pan >> v.velocity >> mono) {
                    v.mono = mono != 0;
                    int tr = 0;
                    if (in >> tr) v.transpose = std::clamp(tr, -24, 24);
                    int tu = 0;
                    if (in >> tu) v.tune = std::clamp(tu, -100, 100);
                    int mu = 0;
                    if (in >> mu) v.muted = mu != 0;
                    cfg[c] = v;
                }
            } else {
                // Version 2: "ch c key=value ...". Unknown keys are skipped, missing ones keep their default.
                const std::map<std::string, double> kv = read_pairs(in);
                auto num = [&kv](const char* key, double def, double lo, double hi) {
                    auto it = kv.find(key);
                    return it == kv.end() ? def : std::clamp(it->second, lo, hi);
                };
                v.preset    = (int)num("preset",    v.preset,    0, 100000);
                v.volume    = (float)num("volume",  v.volume,    0, 1);
                v.pan       = (float)num("pan",     v.pan,      -1, 1);
                v.velocity  = (int)num("velocity",  v.velocity,  1, 127);
                v.mono      = num("mono",           v.mono,      0, 1) != 0;
                v.transpose = (int)num("transpose", v.transpose, -24, 24);
                v.tune      = (int)num("tune",      v.tune,     -100, 100);
                v.muted     = num("muted",          v.muted,     0, 1) != 0;
                v.bend_range = (int)num("bend_range", v.bend_range, 1, 12);
                v.mod        = (float)num("mod",      v.mod,        0, 1);
                v.sustain    = num("sustain",         v.sustain,    0, 1) != 0;
                v.expression = (float)num("expression", v.expression, 0, 1);
                v.breath     = (float)num("breath",     v.breath,     0, 1);
                v.breath_bright = (float)num("breathbright", v.breath_bright, 0, 1);
                v.oneshot = num("oneshot", v.oneshot ? 1 : 0, 0, 1) != 0;
                v.porta      = num("porta",             v.porta,      0, 1) != 0;
                v.portatime  = (int)num("portatime",    v.portatime,  0, 127);
                v.portalegato = num("legato",          v.portalegato, 0, 1) != 0;
                for (int i = 0; i < NUM_CUSTOM; ++i) {
                    v.custom_cc[i]     = (int)num(("cust" + std::to_string(i)).c_str(),       v.custom_cc[i],     -1, 127);
                    v.custom_target[i] = (int)num(("cust" + std::to_string(i) + "t").c_str(), v.custom_target[i], 0, CT_COUNT - 1);
                    v.custom_wide[i]   = num(("cust" + std::to_string(i) + "w").c_str(), 0, 0, 1) != 0 && custom_wide_ok(v.custom_cc[i]);
                }
                v.gain_db    = (float)num("gain",       v.gain_db,    GAIN_DB_MIN, GAIN_DB_MAX);
                v.send_rev   = (float)num("reverb",   v.send_rev, 0, 1);
                v.send_cho   = (float)num("chorus",   v.send_cho, 0, 1);
                v.send_x[0]  = (float)num("send3",    v.send_x[0], 0, 1);
                v.send_x[1]  = (float)num("send4",    v.send_x[1], 0, 1);
                v.send_pre   = (int)num("sendpre",    v.send_pre, 0, (1 << NUM_AUX) - 1);
                v.snd[SND_BRIGHT]  = (float)num("bright",    v.snd[SND_BRIGHT],  -1, 1);
                v.snd[SND_RES]     = (float)num("resonance", v.snd[SND_RES],     -1, 1);
                v.snd[SND_RELEASE] = (float)num("release",   v.snd[SND_RELEASE], -1, 1);
                v.snd[SND_ATTACK]  = (float)num("attack",    v.snd[SND_ATTACK],  -1, 1);
                v.sfsend   = (float)num("sfsend",    v.sfsend,           -1, 1);
                v.want_bank  = (int)num("bank",       v.want_bank, -1, 128);
                v.want_prog  = (int)num("program",    v.want_prog, -1, 127);
                cfg[c] = v;
            }
        } else if (key == "chname") {
            int c = -1;
            if (in >> c && c >= 0 && c < Synth::NUM_CHANNELS) { std::string nm;  std::getline(in >> std::ws, nm);  names[c] = clean_channel_name(nm); }
        } else if (key == "ceq" || key == "ceqband") {
            int c = -1, band = 0;
            if (!(in >> c) || c < 0 || c >= EQ_SLOTS) continue;
            if (key == "ceqband" && (!(in >> band) || band < 0 || band >= fx::EQ_MAX_BANDS)) continue;
            const std::map<std::string, double> kv = read_pairs(in);
            auto num = [&kv](const char* k, double def, double lo, double hi) { auto it = kv.find(k); return it == kv.end() ? def : std::clamp(it->second, lo, hi); };
            fx::EqParams& e = fxs.ch_eq[c];
            if (key == "ceq") {
                e.on = num("on", e.on, 0, 1) != 0;
                e.bands = (int)num("bands", e.bands, fx::EQ_MIN_BANDS, fx::EQ_MAX_BANDS);
            } else {
                fx::EqBand& b = e.b[band];
                b.type = (int)num("type", b.type, 0, fx::EQ_TYPE_COUNT - 1);  b.freq = (float)num("freq", b.freq, fx::EQ_FMIN, fx::EQ_FMAX);
                b.gain = (float)num("gain", b.gain, -fx::EQ_GAIN_MAX, fx::EQ_GAIN_MAX);  b.q = (float)num("q", b.q, fx::EQ_Q_MIN, fx::EQ_Q_MAX);
            }
        } else if (key == "auxgen") {                                                  // the effects of fx_more.h: "auxgen <aux> <effect> <param>=<value> ..."
            int k = -1;  std::string gk;
            if (!(in >> k >> gk) || k < 0 || k > NUM_AUX) continue;
            fx::gen_read(k == NUM_AUX ? fxs.voc.gen : fxs.aux[k].gen, gk, read_pairs(in));      // (the index after the last aux = the vocoder unit)
        } else if (key == "auxclap") {                                                 // "auxclap <aux> <path> <id> <name> <state> <params>" (see write_project)
            int k = -1;  std::string hp, hi, hn, hs, pp;
            if (!(in >> k >> hp >> hi >> hn >> hs >> pp) || k < 0 || k >= NUM_AUX) continue;
            auto unhex = [](const std::string& h) { std::vector<uint8_t> o;  if (h == "-") return o;  auto v = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
                                                    for (size_t i = 0; i + 1 < h.size(); i += 2) { const int a = v(h[i]), b = v(h[i + 1]);  if (a < 0 || b < 0) break;  o.push_back((uint8_t)(a * 16 + b)); }  return o; };
            const std::vector<uint8_t> a = unhex(hp), b = unhex(hi), c = unhex(hn);
            ClapSlotSave& cs = claps[k];
            cs.path.assign(a.begin(), a.end());  cs.id.assign(b.begin(), b.end());  cs.name.assign(c.begin(), c.end());
            cs.state = unhex(hs);
            if (pp != "-") { std::istringstream ps(pp);  std::string tok;  while (std::getline(ps, tok, ',')) { const size_t col = tok.find(':');  if (col == std::string::npos) continue;  cs.params.push_back({ (uint32_t)std::strtoul(tok.c_str(), nullptr, 10), std::strtod(tok.c_str() + col + 1, nullptr) }); } }
        } else if (key == "vocoder") {
            const std::map<std::string, double> kv = read_pairs(in);
            auto num = [&kv](const char* n, double def, double lo, double hi) { auto it = kv.find(n); return it == kv.end() ? def : std::clamp(it->second, lo, hi); };
            fxs.voc.on = num("on", fxs.voc.on, 0, 1) != 0;  fxs.voc.mute = num("mute", fxs.voc.mute, 0, 1) != 0;  fxs.voc.bal = (float)num("bal", fxs.voc.bal, -1, 1);
        } else if (key == "aux" || key == "auxrev" || key == "auxcho" || key == "auxdly") {
            int k = -1;
            if (!(in >> k) || k < 0 || k >= NUM_AUX) continue;
            const std::map<std::string, double> kv = read_pairs(in);
            auto num = [&kv](const char* n, double def, double lo, double hi) { auto it = kv.find(n); return it == kv.end() ? def : std::clamp(it->second, lo, hi); };
            AuxCfg& a = fxs.aux[k];
            if (key == "aux") {
                a.type = (int)num("type", a.type, 0, AUXT_PLUGIN);  if (a.type >= AUXT_COUNT && a.type != AUXT_PLUGIN) a.type = AUXT_OFF;  a.on = num("on", a.on, 0, 1) != 0;
                a.mute = num("mute", a.mute, 0, 1) != 0;  a.bal = (float)num("bal", a.bal, -1, 1);  a.sidechain = (int)num("sc", 0, 0, sc::COUNT - 1);
            } else if (key == "auxrev") {
                a.rev.size = (float)num("size", a.rev.size, 0, 1);  a.rev.damp = (float)num("damp", a.rev.damp, 0, 1);  a.rev.width = (float)num("width", a.rev.width, 0, 1);
                a.rev.predelay_ms = (float)num("predelay", a.rev.predelay_ms, 0, 100);  a.rev.mix = (float)num("mix", a.rev.mix, 0, 1);
            } else if (key == "auxcho") {
                a.cho.rate = (float)num("rate", a.cho.rate, 0.05, 10);  a.cho.depth = (float)num("depth", a.cho.depth, 0, 1);  a.cho.mix = (float)num("mix", a.cho.mix, 0, 1);
            } else {
                a.dly.sync = num("sync", a.dly.sync, 0, 1) != 0;  a.dly.div = (int)num("div", a.dly.div, 0, fx::DELAY_DIV_COUNT - 1);
                a.dly.time_ms = (float)num("ms", a.dly.time_ms, 10, 2000);  a.dly.feedback = (float)num("feedback", a.dly.feedback, 0, 0.95);
                a.dly.damp = (float)num("damp", a.dly.damp, 0, 1);  a.dly.pingpong = num("pingpong", a.dly.pingpong, 0, 1) != 0;  a.dly.mix = (float)num("mix", a.dly.mix, 0, 1);
            }
            saw_aux = true;
        } else if (key == "fx" || key == "eq" || key == "eqband") {
            int band = -1;
            if (key == "eqband" && (!(in >> band) || band < 0 || band >= fx::EQ_MAX_BANDS)) continue;
            const std::map<std::string, double> kv = read_pairs(in);
            auto num = [&kv](const char* k, double def, double lo, double hi) { auto it = kv.find(k); return it == kv.end() ? def : std::clamp(it->second, lo, hi); };
            if (key == "fx") {                                       // the old reverb + chorus line: aux 1 and 2 (the "aux" lines of a newer file, if any, come after it and win)
                AuxCfg& ra = fxs.aux[0];  AuxCfg& ca = fxs.aux[1];
                ra.on = num("reverb", ra.on, 0, 1) != 0;
                ra.rev.size = (float)num("size", ra.rev.size, 0, 1);  ra.rev.damp = (float)num("damp", ra.rev.damp, 0, 1);
                ra.rev.width = (float)num("width", ra.rev.width, 0, 1);  ra.rev.predelay_ms = (float)num("predelay", ra.rev.predelay_ms, 0, 100);
                ra.rev.mix = (float)num("rmix", ra.rev.mix, 0, 1);
                ca.on = num("chorus", ca.on, 0, 1) != 0;
                ca.cho.rate = (float)num("rate", ca.cho.rate, 0.05, 10);  ca.cho.depth = (float)num("depth", ca.cho.depth, 0, 1);
                ca.cho.mix = (float)num("cmix", ca.cho.mix, 0, 1);
            } else if (key == "eq") {
                fxs.eq.on = num("on", fxs.eq.on, 0, 1) != 0;
                fxs.eq.bands = (int)num("bands", fxs.eq.bands, fx::EQ_MIN_BANDS, fx::EQ_MAX_BANDS);
            } else {
                fx::EqBand& b = fxs.eq.b[band];
                b.type = (int)num("type", b.type, 0, fx::EQ_TYPE_COUNT - 1);  b.freq = (float)num("freq", b.freq, fx::EQ_FMIN, fx::EQ_FMAX);
                b.gain = (float)num("gain", b.gain, -fx::EQ_GAIN_MAX, fx::EQ_GAIN_MAX);  b.q = (float)num("q", b.q, fx::EQ_Q_MIN, fx::EQ_Q_MAX);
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
                if (e.start < 0 || e.start > MAX_TICK || e.length < 1 || e.note < 0 || e.note > 127) continue;
                e.length = std::min(e.length, MAX_TICK);
                e.velocity = std::clamp(e.velocity, 1, 127);
                notes[c].push_back(e);
            }
        } else if (key == "cc") {
            int c = -1;  std::string name;  CtlEvent e{};
            if (!(in >> c >> name >> e.tick >> e.value) || c < 0 || c >= Synth::NUM_CHANNELS || e.tick < 0 || e.tick > MAX_TICK) continue;
            static const char* NAMES[CTL_COUNT] = { "bend", "mod", "sustain", "volume", "pan", "bright", "resonance", "release", "attack", "pressure", "expression", "breath", "porta", "portatime", "legato", "custom0", "custom1", "custom2", "custom3", "custom4", "custom5", "custom6", "custom7" };
            int t = -1;
            for (int k = 0; k < CTL_COUNT; ++k) if (name == NAMES[k]) t = k;
            if (t < 0) continue;                                      // a controller this version does not know: skipped
            e.value = t == CTL_BEND ? std::clamp(e.value, 0, BEND_MAX) : (t == CTL_SUSTAIN || t == CTL_LEGATO) ? (e.value >= 64 ? 127 : 0) : (t >= CTL_CUSTOM0 && t < CTL_CUSTOM0 + NUM_CUSTOM) ? std::clamp(e.value, 0, CUSTOM_WIDE_MAX) : std::clamp(e.value, 0, 127);   // (a custom lane may be 14 bit: cut to 127 below when it is not)
            ctl[c][t].push_back(e);
        } else if (key == "padch") {
            double lv = 1.0;  int m = 0;
            if (in >> lv >> m) { pad_level = (float)std::clamp(std::isfinite(lv) ? lv : 1.0, 0.0, 1.0);  pad_mute = m != 0; }
        } else if (key == "padhit") {
            Synth::PadHit h;  int on = 1;  double g = 1.0;
            if (in >> h.tick >> h.slot >> on >> h.mode >> g && h.tick >= 0 && h.tick <= MAX_TICK && h.slot >= 0 && h.slot < smp::SLOTS && h.mode >= 0 && h.mode <= 2) {
                h.on = on != 0;  h.gain = (float)std::clamp(std::isfinite(g) ? g : 1.0, 0.0, 2.0);
                if (pad_hits.size() < 1000000) pad_hits.push_back(h);
            }
        } else if (key == "pad" || key == "padsample" || key == "padfx") {
            pad_layout_read = true;
            padsio::read_line(key, in, pad_layout);
        } else if (key == "sampler" || key == "szone") {
            int c = -1;
            if (in >> c && c >= 0 && c < Synth::NUM_CHANNELS) {
                Synth::SampleZoneCfg z;  bool has_file = false;  std::string tok;
                Synth::SampleCfg& k = samples[c];
                auto num = [](const std::string& t, size_t at, double def) { try { const double v = std::stod(t.substr(at));  return std::isfinite(v) ? v : def; } catch (...) { return def; } };
                while (in >> tok) {
                    if (tok.rfind("file=", 0) == 0) {
                        std::string rest;  std::getline(in, rest);
                        z.file = tok.substr(5) + rest;
                        while (!z.file.empty() && (z.file.back() == '\r' || z.file.back() == ' ')) z.file.pop_back();
                        has_file = !z.file.empty();
                        break;
                    }
                    const size_t eq = tok.find('=');
                    if (eq == std::string::npos) continue;
                    const std::string name = tok.substr(0, eq);
                    const double v = num(tok, eq + 1, 0.0);
                    if (name == "on") k.on = v != 0;                        else if (name == "mode") k.shift = std::clamp((int)v, 0, 2);
                    else if (name == "a") k.attack = (float)std::clamp(v, 0.0, 10.0);        else if (name == "d") k.decay = (float)std::clamp(v, 0.001, 20.0);
                    else if (name == "s") k.sustain = (float)std::clamp(v, 0.0, 1.0);        else if (name == "r") k.release = (float)std::clamp(v, 0.001, 20.0);
                    else if (name == "fc") k.cutoff = (float)std::clamp(v, 20.0, 20000.0);   else if (name == "fq") k.reso = (float)std::clamp(v, 0.0, 1.0);
                    else if (name == "fa") k.fenv = (float)std::clamp(v, -8.0, 8.0);         else if (name == "fd") k.fdec = (float)std::clamp(v, 0.005, 20.0);
                    else if (name == "pa") k.penv = (float)std::clamp(v, -48.0, 48.0);       else if (name == "pd") k.pdec = (float)std::clamp(v, 0.005, 20.0);
                    else if (name == "fm") k.formant = v != 0;
                    else if (name == "root") z.root = (int)std::clamp(v, 0.0, 127.0);        else if (name == "fine") z.fine = (float)std::clamp(v, -100.0, 100.0);
                    else if (name == "loop") z.loop = v != 0;                                else if (name == "st") z.start = (float)std::max(0.0, v);
                    else if (name == "en") z.end = (float)std::max(0.0, v);                  else if (name == "ls") z.loop_start = (float)std::max(0.0, v);
                    else if (name == "le") z.loop_end = (float)std::max(0.0, v);             else if (name == "gain") z.gain = (float)std::clamp(v, 0.0, 4.0);
                    else if (name == "scale") z.scale = (float)std::clamp(v, 0.0, 400.0);
                    else if (name == "lo") z.lo = (int)std::clamp(v, 0.0, 127.0);            else if (name == "hi") z.hi = (int)std::clamp(v, 0.0, 127.0);
                    else if (name == "vlo") z.vlo = (int)std::clamp(v, 1.0, 127.0);          else if (name == "vhi") z.vhi = (int)std::clamp(v, 1.0, 127.0);
                }
                if (has_file && (int)k.zones.size() < Synth::MAX_ZONES) k.zones.push_back(z);   // ("sampler" lines of audio109 / 110 have the first sound's fields and file= too)
            }
        } else if (key == "arec" || key == "atake") {
            arec::parse_line(key, in, audio);
        } else if (key == "end") {
            complete = true;
            break;
        }
    }
    if (!complete) { msg = "File is incomplete"; return false; }

    // Apply
    s.all_notes_off();
    std::string extra;
    s.missing_font.clear();
    s.lost_font.clear();
    if (!font.empty() && font != "-") {
        bool found = false;
        for (size_t i = 0; i < s.fonts.size(); ++i)
            if (s.fonts[i].filename().string() == font) {
                if ((int)i != s.font_index) s.select_soundfont((int)i);        // resets every instrument; set below
                found = true;
                break;
            }

        if (!found && fs::path(font).filename() == fs::path(font)) {       // not installed: look beside the project (and in its soundfonts folder, or the old sf2 folder)
            for (const fs::path& dir : { path.parent_path(), path.parent_path() / "soundfonts", path.parent_path() / "sf2" }) {
                const fs::path cand = dir / font;
                std::error_code ec;
                if (!fs::is_regular_file(cand, ec)) continue;
                s.fonts.push_back(cand);
                const int before = s.font_index;
                s.select_soundfont((int)s.fonts.size() - 1);
                if (s.font_index == (int)s.fonts.size() - 1) { found = true;  extra = " - using the soundfont next to the project"; }
                else { s.fonts.pop_back();  s.font_index = before; }          // it would not load: treated as missing
                break;
            }
        }
        if (!found) {                                                      // keep the current font; the project now differs from its file
            s.missing_font = font;  s.lost_font = font;
            extra = " - soundfont " + font + " is not installed, using " +
                    (s.font_index >= 0 ? s.fonts[s.font_index].filename().string() : std::string("the current one")) + " instead";
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);                   // the audio thread reads the tempo map
        tempo_reset(bpm);
        for (const TempoPoint& tp : changes) tempo_set(tp.tick, tp.bpm);
        std::vector<tsig::Point> pts{ { 0, ts_num, ts_den } };
        pts.insert(pts.end(), ts_changes.begin(), ts_changes.end());
        tsig::Map m;  m.assign(pts);
        audio_set_time_sig_map(m);
    }
    s.loop_start = loop_start;  s.loop_end = loop_end;  s.loop_on = loop_on;  s.loop_follow = loop_follow;  s.sync_loop();
    std::stable_sort(markers.begin(), markers.end(), [](const SongMarker& a, const SongMarker& b) { return a.tick < b.tick; });
    s.markers = markers;  s.key_root = key_root;  s.key_minor = key_minor;
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        s.ch[c].preset   = std::clamp(cfg[c].preset, 0, std::max(0, s.preset_count - 1));
        s.ch[c].want_bank = cfg[c].want_bank;  s.ch[c].want_prog = cfg[c].want_prog;
        {                                                            // a wished instrument is looked up by bank + program in this font (the saved index is for the project's font)
            const int idx = s.resolve_instrument(cfg[c].want_bank, cfg[c].want_prog);
            if (idx >= 0) s.ch[c].preset = idx;
            else if (cfg[c].want_bank < 0) s.remember_instrument(c);   // an older file: the wish is what the file's index plays
        }
        s.ch[c].volume   = std::clamp(cfg[c].volume, 0.0f, 1.0f);
        s.ch[c].pan      = std::clamp(cfg[c].pan, -1.0f, 1.0f);
        s.ch[c].velocity = std::clamp(cfg[c].velocity, 1, 127);
        g_ch_mono[c]     = cfg[c].mono;
        s.ch[c].transpose = cfg[c].transpose;
        s.ch[c].tune      = cfg[c].tune;
        s.ch[c].muted     = cfg[c].muted;
        s.ch[c].bend_range = cfg[c].bend_range;
        s.ch[c].mod        = cfg[c].mod;
        for (int k = 0; k < 4; ++k) s.ch[c].snd[k] = cfg[c].snd[k];
        s.ch[c].sfsend     = std::clamp(cfg[c].sfsend, -1.0f, 1.0f);
        s.ch[c].sustain    = cfg[c].sustain;
        s.ch[c].expression = std::clamp(cfg[c].expression, 0.0f, 1.0f);
        s.ch[c].breath     = std::clamp(cfg[c].breath, 0.0f, 1.0f);
        s.ch[c].breath_bright = std::clamp(cfg[c].breath_bright, 0.0f, 1.0f);  s.ch[c].oneshot = cfg[c].oneshot;
        s.ch[c].porta      = cfg[c].porta;
        s.ch[c].portatime  = std::clamp(cfg[c].portatime, 0, 127);
        s.ch[c].portalegato = cfg[c].portalegato != 0;
        for (int i = 0; i < NUM_CUSTOM; ++i) { s.ch[c].custom_cc[i] = cfg[c].custom_cc[i];  s.ch[c].custom_target[i] = cfg[c].custom_target[i];  s.ch[c].custom_wide[i] = cfg[c].custom_wide[i]; }
        s.ch[c].gain_db    = std::clamp(cfg[c].gain_db, GAIN_DB_MIN, GAIN_DB_MAX);
        s.ch[c].name       = names[c];
        s.ch[c].smp        = samples[c];
        s.ch[c].solo       = false;                                  // solo is never saved
        g_ch_send[c][FX_REVERB] = std::clamp(cfg[c].send_rev, 0.0f, 1.0f);
        g_ch_send[c][FX_CHORUS] = std::clamp(cfg[c].send_cho, 0.0f, 1.0f);
        for (int k = 2; k < NUM_AUX; ++k) g_ch_send[c][k] = std::clamp(cfg[c].send_x[k - 2], 0.0f, 1.0f);
        for (int k = 0; k < NUM_AUX; ++k) g_ch_send_pre[c][k] = (cfg[c].send_pre >> k & 1) != 0;
    }
    fx_move_vocoder(fxs);                                            // (a file from before the vocoder had its own unit)
    fx_set(fxs);
    std::string clap_note;                                           // the CLAP plugins of the aux buses: loaded after the settings are in place (a missing one is kept as a record, silent)
    for (int k = 0; k < NUM_AUX; ++k) {
        if (fxs.aux[k].type != AUXT_PLUGIN || claps[k].empty()) { clap_slot_unload(k);  continue; }
        std::string perr;
        clap_slot_load_saved(k, claps[k], (double)g_sample_rate, perr);
        if (!perr.empty() && !clap_slot_loaded(k)) clap_note += (clap_note.empty() ? "" : "; ") + std::string("Aux ") + std::to_string(k + 1) + ": " + (claps[k].name.empty() ? claps[k].id : claps[k].name) + " - " + perr;
    }
    g_export_delay_start = delay_start;  g_export_delay_end = delay_end;
    for (int i = 0; i < MIX_LINK_SLOTS; ++i) g_mix_link[i] = link[i];
    notenames::g_proj = note_names;  notenames::touch();
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        s.apply_channels_locked();
    }
    s.apply_samples();                                            // the sample instruments (reads the sound files)
    s.refresh_preset_name();
    s.scan_missing_instruments();

    size_t total = 0;
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        for (int t = 0; t < CTL_COUNT; ++t) {
            s.tracks[c].ctl[t] = std::move(ctl[c][t]);
            if (t >= CTL_CUSTOM0 && t < CTL_CUSTOM0 + NUM_CUSTOM && !s.ch[c].custom_wide[t - CTL_CUSTOM0]) for (CtlEvent& e : s.tracks[c].ctl[t]) e.value = std::min(e.value, 127);
            std::stable_sort(s.tracks[c].ctl[t].begin(), s.tracks[c].ctl[t].end(),
                             [](const CtlEvent& a, const CtlEvent& b) { return a.tick < b.tick; });
        }
        s.tracks[c].notes = std::move(notes[c]);
        std::stable_sort(s.tracks[c].notes.begin(), s.tracks[c].notes.end(),
                         [](const NoteEvent& a, const NoteEvent& b) { return a.start < b.start; });
        total += s.tracks[c].notes.size();
    }
    {
        const std::string w = arec::apply(audio);                    // the recorded takes (read from the samples folder)
        if (!w.empty()) extra += " - " + w;
    }
    g_pad_level = pad_level;  g_pad_mute = pad_mute;  g_pad_solo = false;
    s.pad_hits.clear();                                             // the Pads channel: the hits, and the pad layout they were played on
    if (!pad_hits.empty()) {
        std::stable_sort(pad_hits.begin(), pad_hits.end(), [](const Synth::PadHit& a, const Synth::PadHit& b) { return a.tick != b.tick ? a.tick < b.tick : a.on < b.on; });
        s.pad_hits = std::move(pad_hits);
    }
    if (pad_layout_read) {                                          // the project's pad layout (with hits, or a layout alone); a file without one leaves the pads as they are
        pad_layout.bank = s.pads.bank;  pad_layout.channel = s.pads.channel;  pad_layout.enabled = s.pads.enabled;
        s.pads = pad_layout;
        for (int i = 0; i < PAD_COUNT; ++i) s.pad_sample_slot[i] = -1;
    }
    s.clear_history();                                              // a new project starts with a clean undo history
    s.play_from = 0;
    project_mark_clean(s);                                          // what was just loaded is the saved state ...
    if (!s.missing_font.empty()) { s.saved_fp = 0;  s.dirty = true; }   // ... unless the soundfont had to be replaced
    project_autosave_discard();
    msg = "Loaded " + path.filename().string() + " (" + std::to_string(total) + " notes)" + extra;
    if (!clap_note.empty()) msg += ". Plugin not loaded (that aux is silent): " + clap_note;
    return true;
}

void project_open(Synth& s, const fs::path& path) {
    std::string m;
    if (load_project(s, path, m)) s.project_path = path;
    s.status = m;
}

// Reads only the "font" line of a project file (no notes are parsed).
int project_font_index(const Synth& s, const fs::path& path) {
    std::ifstream f(path);
    std::string line;
    if (!f || !std::getline(f, line) || project_header_version(line) <= 0) return -1;
    std::string font;
    while (std::getline(f, line)) {
        if (line.rfind("font ", 0) == 0) { font = line.substr(5); break; }
        if (line.rfind("track", 0) == 0 || line == "end") break;     // the font line comes before the notes
    }
    while (!font.empty() && (font.back() == '\r' || font.back() == ' ')) font.pop_back();
    if (font.empty() || font == "-") return -1;
    for (size_t i = 0; i < s.fonts.size(); ++i)
        if (s.fonts[i].filename().string() == font) return (int)i != s.font_index ? (int)i : -1;
    return -1;
}

// ---------------------------------------------------------------- unsaved changes and autosave
// One hidden file in the project folder, ~/AverageSynthSoftware/.unsaved.autosave, holds the work of the running
// session. It is written when something changed, at most every AUTOSAVE_SECS, never while playing or recording, and by
// a background thread. Saving, opening, "New" and a normal exit delete it. If the program dies it stays, and the next
// start offers to recover it. (The first lines of the file say which project it belongs to.)

static bool     g_autosave_wrote = false;   // this session wrote the autosave file (so it may delete it)
static uint64_t g_autosave_fp = 0;          // the project state that file holds
static uint64_t g_job_fp = 0;               // ... the state the running write will hold
static std::future<bool> g_job;             // the background write, valid while one is running or not yet collected

static fs::path autosave_file() { return project_dir() / ".unsaved.autosave"; }

static bool write_autosave(ProjectData d, fs::path target) {     // runs on the worker thread: touches no live data
    fs::path tmp = target;  tmp += ".part";                      // write aside, then rename, like Save
    {
        std::ofstream f(tmp);
        if (!f) return false;
        size_t total = 0;
        write_project(d, f, total, true);
        f.flush();
        if (!f) { std::error_code ec; fs::remove(tmp, ec);  return false; }
    }
    std::error_code ec;
    fs::rename(tmp, target, ec);
    if (ec) { fs::remove(tmp, ec);  return false; }
    return true;
}

// Picks up the result of a finished background write (wait = block until it is finished).
static void autosave_collect(bool wait) {
    if (!g_job.valid()) return;
    if (!wait && g_job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    if (g_job.get()) { g_autosave_wrote = true;  g_autosave_fp = g_job_fp; }
}

void project_autosave_discard() {
    autosave_collect(true);                                      // never delete while a write is in flight
    if (g_autosave_wrote) { std::error_code ec; fs::remove(autosave_file(), ec); }
    g_autosave_wrote = false;
    g_autosave_fp = 0;
}

void project_tick(Synth& s, bool force) {
    using clk = std::chrono::steady_clock;
    static clk::time_point last_check{}, last_write = clk::now();
    autosave_collect(false);
    const clk::time_point now = clk::now();
    if (!force && now - last_check < std::chrono::milliseconds(500)) return;
    last_check = now;
    s.follow_loop_end();                                          // (the loop end that follows the song end)

    const uint64_t fp = project_fingerprint(s);
    s.dirty = fp != s.saved_fp;
    if (!s.dirty) { project_autosave_discard();  return; }       // saved, or undone back to the saved state
    if (force || g_transport_running.load()) return;
    if (fp == g_autosave_fp || g_job.valid()) return;            // already up to date, or a write is still running
    if (g_prefs.autosave_secs <= 0) return;                      // Settings > Autosave: off
    if (now - last_write < std::chrono::seconds(g_prefs.autosave_secs)) return;
    last_write = now;

    ProjectData d = take_snapshot(s);                            // copied here, on the GUI thread; written over there
    d.origin = s.project_path.string();
    g_job_fp = fp;
    g_job = std::async(std::launch::async, write_autosave, std::move(d), autosave_file());
}

fs::path project_find_autosave() {
    std::error_code ec;
    const fs::path f = autosave_file();
    return fs::exists(f, ec) ? f : fs::path();
}

bool project_recover(Synth& s, const fs::path& file, std::string& msg) {
    std::string origin;                                          // the "origin <path>" line near the top
    {
        std::ifstream f(file);
        std::string line;
        for (int i = 0; i < 3 && std::getline(f, line); ++i)
            if (line.rfind("origin ", 0) == 0) origin = line.substr(7);
    }
    autosave_collect(true);
    g_autosave_wrote = false;                                    // load_project() deletes "our" autosave: not the one being recovered
    if (!load_project(s, file, msg)) return false;
    s.project_path = origin;                                     // empty: it was never saved
    s.saved_fp = 0;  s.dirty = true;                             // the recovered work counts as unsaved changes
    g_autosave_wrote = true;                                     // the file is ours now: removed when saved or clean again
    g_autosave_fp = project_fingerprint(s);
    msg = "Recovered unsaved work" + (origin.empty() ? std::string() : " of " + s.project_path.filename().string()) +
          " - save it to keep it";
    return true;
}

// Empties the song: no notes, 120 bpm, every channel back to the default instrument, volume, pan and velocity.
// The soundfont, the selected channel and the view stay as they are.
bool new_project(Synth& s, std::string& msg) {
    if (g_transport_running.load()) { msg = "Stop playing or recording first"; return false; }
    s.all_notes_off();
    int def = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        def = sf_get_presetindex(g_sf[0], 0, 0);                // GM piano, if the font has one
        if (def < 0) def = 0;
        tempo_reset(120.0);
        audio_reset_time_sig(4, 4);
    }
    s.loop_start = s.loop_end = 0;  s.loop_on = false;  s.loop_follow = false;  s.sync_loop();
    s.markers.clear();  s.key_root = -1;  s.key_minor = false;
    fx_reset();                                                  // effects: defaults, no sends
    for (int k = 0; k < NUM_AUX; ++k) clap_slot_unload(k);
    g_export_delay_start = 0.0f;  g_export_delay_end = 0.0f;
    for (int i = 0; i < MIX_LINK_SLOTS; ++i) g_mix_link[i] = 0;
    notenames::g_proj.clear();  notenames::touch();
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        s.ch[c] = Synth::ChannelCfg{};
        s.ch[c].preset = def;
        g_ch_mono[c] = false;
        s.tracks[c].notes.clear();
        for (auto& l : s.tracks[c].ctl) l.clear();
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        s.apply_channels_locked();
    }
    s.apply_samples();                                            // the sample instruments (reads the sound files)
    s.refresh_preset_name();
    s.scan_missing_instruments();
    arec::clear_all();                                           // the audio takes of the old project
    s.pad_hits.clear();                                          // the Pads channel
    g_pad_level = 1.0f;  g_pad_mute = false;  g_pad_solo = false;
    s.clear_history();
    s.play_from = 0;
    s.project_path.clear();
    s.lost_font.clear();
    project_mark_clean(s);
    project_autosave_discard();
    msg = "New project";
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

// Format 0: the events of all the format-1 tracks in one track, in time order. Each track keeps its own order (so a note-off
// stays before the next note-on) and the tempo track goes first at equal ticks. The tracks are our own, so the bytes are
// simple: no running status. Track and instrument names are dropped (there is no track to name); one name is written instead.
static std::vector<uint8_t> merge_tracks_to_one(const std::vector<std::vector<uint8_t>>& tracks, const std::string& name) {
    struct E { int64_t tick; std::vector<uint8_t> bytes; };
    std::vector<E> all;
    int64_t end_tick = 0;
    for (const auto& t : tracks) {
        size_t i = 0;
        int64_t tick = 0;
        auto vlq = [&]() { uint32_t v = 0; while (i < t.size()) { const uint8_t b = t[i++]; v = (v << 7) | (b & 0x7F); if (!(b & 0x80)) break; } return v; };
        while (i < t.size()) {
            tick += vlq();
            if (i >= t.size()) break;
            const uint8_t st = t[i];
            std::vector<uint8_t> b;
            if (st == 0xFF) {
                const size_t start = i;
                if (i + 2 > t.size()) break;
                const uint8_t type = t[i + 1];
                i += 2;
                const uint32_t len = vlq();
                if (i + len > t.size()) break;
                i += len;
                if (type == 0x2F) { end_tick = std::max(end_tick, tick);  continue; }
                if (type == 0x03 || type == 0x04) continue;
                for (size_t k = start; k < i; ++k) b.push_back(t[k]);                 // (a loop, not assign(): GCC 13 wrongly warns about a null source there)
            } else {
                const size_t n = ((st & 0xF0) == 0xC0 || (st & 0xF0) == 0xD0) ? 2 : 3;
                if (i + n > t.size()) break;
                for (size_t k = i; k < i + n; ++k) b.push_back(t[k]);
                i += n;
            }
            end_tick = std::max(end_tick, tick);
            all.push_back({ tick, std::move(b) });
        }
    }
    std::stable_sort(all.begin(), all.end(), [](const E& a, const E& b) { return a.tick < b.tick; });
    std::vector<uint8_t> o;
    put_meta(o, 0x03, std::vector<uint8_t>(name.begin(), name.end()));
    int64_t last = 0;
    for (const E& e : all) {
        put_vlq(o, (uint32_t)(e.tick - last));
        last = e.tick;
        o.insert(o.end(), e.bytes.begin(), e.bytes.end());
    }
    put_vlq(o, (uint32_t)(end_tick - last));
    o.push_back(0xFF);  o.push_back(0x2F);  o.push_back(0);
    return o;
}

bool export_midi(Synth& s, const fs::path& path_in, std::string& msg, bool copy_font, int format) {
    if (g_transport_running.load()) { msg = "Stop playing or recording first"; return false; }
    SpeedScope normal_speed;                               // the delay-end maths below must not follow the practice speed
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
                const int idx = sf_get_presetindex(g_sf[0], b, p);
                if (idx < 0) continue;
                for (int c = 0; c < Synth::NUM_CHANNELS; ++c)
                    if (program[c] < 0 && s.ch[c].preset == idx) { bank[c] = b; program[c] = p; --left; }
            }
        for (int c = 0; c < Synth::NUM_CHANNELS; ++c)                       // the instrument the channel is meant to have, even if this font lacks it
            if (s.ch[c].want_bank >= 0 && s.ch[c].want_prog >= 0) { bank[c] = s.ch[c].want_bank;  program[c] = s.ch[c].want_prog; }
        const int count = sf_get_presetcount(g_sf[0]);
        for (int c = 0; c < Synth::NUM_CHANNELS; ++c)
            if (s.ch[c].preset >= 0 && s.ch[c].preset < count) {
                const char* nm = sf_get_presetname(g_sf[0], s.ch[c].preset);
                if (nm) inst_name[c] = nm;
            }
    }
    const std::string font_name = s.font_index >= 0 && s.font_index < (int)s.fonts.size()
                                ? s.fonts[s.font_index].filename().string() : std::string();

    std::vector<std::vector<uint8_t>> tracks;

    // Track 0: tempo, time signature, the loop markers, and where the file ends
    {
        std::vector<uint8_t> t;
        struct Meta { int64_t tick; std::vector<uint8_t> bytes; };               // one meta event at an absolute tick (the delta is worked out when writing)
        std::vector<Meta> metas;
        auto meta = [&](int64_t tick, uint8_t type, const std::vector<uint8_t>& data) {
            Meta m{ tick, { 0xFF, type } };
            std::vector<uint8_t> len;  put_vlq(len, (uint32_t)data.size());
            m.bytes.insert(m.bytes.end(), len.begin(), len.end());
            m.bytes.insert(m.bytes.end(), data.begin(), data.end());
            metas.push_back(std::move(m));
        };
        auto tempo = [&](int64_t tick, double bpm) {
            const uint32_t us = (uint32_t)std::llround(60000000.0 / bpm);      // microseconds per quarter note
            meta(tick, 0x51, { (uint8_t)(us >> 16), (uint8_t)(us >> 8), (uint8_t)us });
        };
        tempo(0, g_tempo[0].bpm);
        {                                                                          // time signature: numerator, denominator as a power of two,
            for (int i = 0; i < g_tsmap.size(); ++i) {                             // every signature of the song, at its bar line
                const tsig::Point& p = g_tsmap.at(i);                              // MIDI clocks per metronome click, 32nds per quarter
                meta(p.tick, 0x58, { (uint8_t)p.num, (uint8_t)tsig::den_exponent(p.den), (uint8_t)(24 * 4 / p.den), 8 });
            }
        }
        if (!font_name.empty()) {                                              // which soundfont the song was made with
            const std::string txt = "SoundFont: " + font_name;
            meta(0, 0x01, std::vector<uint8_t>(txt.begin(), txt.end()));
        }
        if (s.key_root >= 0) meta(0, 0x59, { (uint8_t)(int8_t)key_to_sf(s.key_root, s.key_minor), (uint8_t)(s.key_minor ? 1 : 0) });   // key signature
        for (const SongMarker& m : s.markers) {                                // ruler markers (a name that would read as a loop marker gets a trailing dot)
            std::string nm = m.name, low;
            for (char ch : nm) low += (char)std::tolower((unsigned char)ch);
            if (low == "loopstart" || low == "loopend") nm += '.';
            meta(m.tick, 0x06, std::vector<uint8_t>(nm.begin(), nm.end()));
        }
        for (size_t i = 1; i < g_tempo.size(); ++i) tempo(g_tempo[i].tick, g_tempo[i].bpm);   // tempo changes
        if (s.loop_on && s.has_loop()) {                                       // the loop region, as the markers many players and editors know
            const std::string a = "loopStart", b = "loopEnd";
            meta(s.loop_start, 0x06, std::vector<uint8_t>(a.begin(), a.end()));
            meta(s.loop_end,   0x06, std::vector<uint8_t>(b.begin(), b.end()));
        }
        std::stable_sort(metas.begin(), metas.end(), [](const Meta& x, const Meta& y) { return x.tick < y.tick; });
        int64_t last = 0;
        for (const Meta& m : metas) { put_vlq(t, (uint32_t)(m.tick - last));  last = m.tick;  t.insert(t.end(), m.bytes.begin(), m.bytes.end()); }
        int64_t end_tick = last;
        if (g_export_delay_end.load() > 0.0f) {                                // "Delay end": the file ends that long after the last sound, so a player keeps the reverb tail
            int64_t song_end = 0;
            for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
                for (const NoteEvent& n : s.tracks[c].notes) if (n.length > 0) song_end = std::max(song_end, n.start + n.length);
                for (const auto& l : s.tracks[c].ctl) if (!l.empty()) song_end = std::max(song_end, l.back().tick);
            }
            const int64_t frames = ticks_to_frames(song_end) + (int64_t)std::llround((double)g_export_delay_end.load() * g_sample_rate);
            end_tick = std::max(end_tick, frames_to_ticks(frames));
        }
        put_vlq(t, (uint32_t)(end_tick - last));  t.push_back(0xFF);  t.push_back(0x2F);  t.push_back(0);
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

    size_t total = 0, ctl_count = 0;
    for (int m = 0; m < 16; ++m) {
        std::vector<int> group;                                               // our channels written to MIDI channel m
        for (int c = 0; c < Synth::NUM_CHANNELS; ++c) if (has[c] && midi_ch[c] == m) group.push_back(c);
        if (group.empty()) continue;

        // One MIDI message at a tick. rank orders messages that share a tick: note-offs, then controllers, then note-ons
        // (the same order playback uses, so a repeated note retriggers and a pedal change lands before the next note).
        struct Ev { int64_t tick; int rank; uint8_t status, d1, d2; };
        std::vector<Ev> evs;
        for (int c : group)
            for (const NoteEvent& n : s.tracks[c].notes) {
                if (n.length < 1) continue;
                const int key = s.sound_key(c, n.note);                  // the file sounds like the program: transpose included
                if (key < 0) continue;                                    // shifted out of the MIDI range
                evs.push_back({ n.start,            2, (uint8_t)(0x90 | m), (uint8_t)key, (uint8_t)n.velocity });
                evs.push_back({ n.start + n.length, 0, (uint8_t)(0x80 | m), (uint8_t)key, 0 });
                ++total;
            }

        // Controller data of the channel that decides this MIDI channel (the first one, when drum channels are merged).
        // Before a lane's first event the channel's own setting holds, so that setting is written at tick 0.
        {
            const int cc0 = group[0];
            const Track& tr = s.tracks[cc0];
            const Synth::ChannelCfg& chn = s.ch[cc0];
            for (size_t gi = 1; gi < group.size(); ++gi)
                for (const auto& l : s.tracks[group[gi]].ctl)
                    if (!l.empty() && notes_msg.find("controllers of channel") == std::string::npos)
                        notes_msg += ", merged drum channels: controllers of channel " + std::to_string(cc0 + 1) + " used";
            auto cc = [&](int64_t tick, int num, int val) { evs.push_back({ tick, 1, (uint8_t)(0xB0 | m), (uint8_t)num, (uint8_t)std::clamp(val, 0, 127) }); ++ctl_count; };
            auto first_tick = [&](int type) -> int64_t { return tr.ctl[type].empty() ? -1 : tr.ctl[type].front().tick; };
            const bool pitchfx = !drum[cc0];                                      // drum kits ignore bend and modulation

            // volume (CC 7) and pan (CC 10): the engine squares the volume like General MIDI does, so the numbers carry over
            // expression (CC 11): a second volume, multiplied with CC 7 by players; the lane's points, and before its first point the knob's value
            if (first_tick(CTL_EXPRESSION) != 0 && chn.expression < 0.999f) cc(0, 11, (int)std::lround(chn.expression * 127.0f));
            for (const CtlEvent& e : tr.ctl[CTL_EXPRESSION]) cc(e.tick, 11, e.value);
            // breath (CC 2): the same way (127 = open is what a file without it has)
            if (first_tick(CTL_BREATH) != 0 && chn.breath < 0.999f) cc(0, 2, (int)std::lround(chn.breath * 127.0f));
            for (const CtlEvent& e : tr.ctl[CTL_BREATH]) cc(e.tick, 2, e.value);
            // portamento: the glide time (CC 5) before the switch (CC 65); before their first points the channel's settings
            if (first_tick(CTL_PORTATIME) != 0 && (chn.porta || chn.portatime != 64)) cc(0, 5, chn.portatime);
            for (const CtlEvent& e : tr.ctl[CTL_PORTATIME]) cc(e.tick, 5, e.value);
            if (first_tick(CTL_PORTA) != 0 && chn.porta) cc(0, 65, 127);
            for (const CtlEvent& e : tr.ctl[CTL_PORTA]) cc(e.tick, 65, e.value);
            // legato (CC 68, the legato footswitch): the glide only between overlapping keys
            if (first_tick(CTL_LEGATO) != 0 && chn.portalegato) cc(0, 68, 127);
            for (const CtlEvent& e : tr.ctl[CTL_LEGATO]) cc(e.tick, 68, e.value >= 64 ? 127 : 0);
            // the custom lanes, as the CC number each one has (a lane without a number is not written)
            for (int i = 0; i < NUM_CUSTOM; ++i)
                if (chn.custom_cc[i] >= 0) for (const CtlEvent& e : tr.ctl[CTL_CUSTOM0 + i]) {
                    if (chn.custom_wide[i] && custom_wide_ok(chn.custom_cc[i])) { cc(e.tick, chn.custom_cc[i], e.value >> 7);  cc(e.tick, chn.custom_cc[i] + 32, e.value & 127); }     // a 14 bit lane: MSB, then LSB
                    else cc(e.tick, chn.custom_cc[i], e.value);
                }
            if (first_tick(CTL_VOLUME) != 0) cc(0, 7, vol_to_value(chn.volume));
            for (const CtlEvent& e : tr.ctl[CTL_VOLUME]) cc(e.tick, 7, e.value);
            if (g_ch_mono[cc0].load()) {                                                       // mono ignores pan here, so the file does too
                cc(0, 10, 64);
            } else {
                if (first_tick(CTL_PAN) != 0) cc(0, 10, pan_to_value(chn.pan));
                for (const CtlEvent& e : tr.ctl[CTL_PAN]) cc(e.tick, 10, e.value);
            }
            {   // reverb (CC 91) and chorus (CC 93) send: written always, because players start with their own reverb send (40) when a file says nothing.
                // Only what is heard: a send counts while its effect is switched on.
                FxSettings fxs;  fx_get(fxs);
                int ri = -1, ci = -1;                                              // the first active reverb / chorus aux (the delay and the others have no MIDI controller)
                for (int k = 0; k < NUM_AUX; ++k) { if (fxs.aux[k].active() && fxs.aux[k].type == AUXT_REVERB && ri < 0) ri = k;  if (fxs.aux[k].active() && fxs.aux[k].type == AUXT_CHORUS && ci < 0) ci = k; }
                cc(0, 91, ri >= 0 ? (int)std::lround(g_ch_send[cc0][ri].load() * 127.0f) : 0);
                cc(0, 93, ci >= 0 ? (int)std::lround(g_ch_send[cc0][ci].load() * 127.0f) : 0);
            }
            if (pitchfx) {
                if (chn.tune != 0) {                                              // fine tune = RPN 1: 14 bits, 8192 = in tune, +-100 cents
                    const int v = std::clamp(8192 + (int)std::lround((double)chn.tune * 8192.0 / 100.0), 0, 16383);
                    cc(0, 101, 0); cc(0, 100, 1); cc(0, 6, v >> 7); cc(0, 38, v & 127); cc(0, 101, 127); cc(0, 100, 127);
                }
                if (!tr.ctl[CTL_BEND].empty()) {                                  // bend range = RPN 0, then "no RPN" so nothing else changes it
                    cc(0, 101, 0); cc(0, 100, 0); cc(0, 6, chn.bend_range); cc(0, 38, 0); cc(0, 101, 127); cc(0, 100, 127);
                    for (const CtlEvent& e : tr.ctl[CTL_BEND]) {
                        const int v = std::clamp(e.value, 0, BEND_MAX);
                        evs.push_back({ e.tick, 1, (uint8_t)(0xE0 | m), (uint8_t)(v & 0x7F), (uint8_t)(v >> 7) }); ++ctl_count;
                    }
                }
                if (first_tick(CTL_MOD) != 0 && chn.mod > 0.0f) cc(0, 1, (int)std::lround(chn.mod * 127.0f));
                for (const CtlEvent& e : tr.ctl[CTL_MOD]) cc(e.tick, 1, e.value);
            }
            // WASTE sound controllers: brightness CC 74, resonance CC 71, release CC 72, attack CC 73 (64 = unchanged), and channel pressure
            for (int k = 0; k < 4; ++k) {
                if (first_tick(CTL_BRIGHT + k) != 0 && chn.snd[k] != 0.0f) cc(0, SND_CC[k], snd_to_value(k, chn.snd[k]));
                for (const CtlEvent& e : tr.ctl[CTL_BRIGHT + k]) cc(e.tick, SND_CC[k], e.value);
            }
            for (const CtlEvent& e : tr.ctl[CTL_PRESSURE]) { evs.push_back({ e.tick, 1, (uint8_t)(0xD0 | m), (uint8_t)std::clamp(e.value, 0, 127), 0 }); ++ctl_count; }
            if (chn.sustain) cc(0, 64, 127);                                      // latched on: the pedal is down for the whole song
            else for (const CtlEvent& e : tr.ctl[CTL_SUSTAIN]) cc(e.tick, 64, e.value >= 64 ? 127 : 0);
        }
        std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) {
            return a.tick != b.tick ? a.tick < b.tick : a.rank < b.rank;
        });

        const int c0 = group[0];                                              // the first one decides the instrument
        if (group.size() > 1)                                                 // several drum channels share the one kit channel
            for (int c : group)
                if (program[c] != program[c0] && notes_msg.find("drum kits differ") == std::string::npos)
                    notes_msg += ", drum kits differ (used the kit of channel " + std::to_string(c0 + 1) + ")";

        std::vector<uint8_t> t;
        std::string nm = !s.ch[c0].name.empty() ? s.ch[c0].name : (m == 9 && drum[c0]) ? "Drums" : "Channel " + std::to_string(c0 + 1);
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
            t.push_back(e.status);
            t.push_back(e.d1);
            if ((e.status & 0xF0) != 0xC0 && (e.status & 0xF0) != 0xD0) t.push_back(e.d2);
        }
        put_meta(t, 0x2F, {});
        tracks.push_back(std::move(t));
    }
    if (total == 0) { msg = "Nothing recorded yet, nothing to export"; return false; }

    if (format == 0) {                               // one track with everything
        std::vector<std::vector<uint8_t>> one;
        one.push_back(merge_tracks_to_one(tracks, "Average Synth Software"));
        tracks = std::move(one);
    }
    std::vector<uint8_t> out = { 'M', 'T', 'h', 'd' };
    put32(out, 6);
    put16(out, format == 0 ? 0 : 1);                 // format 1: several tracks played together; format 0: a single track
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
    msg = "Exported " + path.filename().string() + " (" + std::to_string(total) + " notes, " + std::to_string(ctl_count) + " controller events" + (format == 0 ? ", format 0" : "") + ")" + notes_msg;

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
