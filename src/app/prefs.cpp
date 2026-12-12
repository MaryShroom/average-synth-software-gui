#include "prefs.h"
#include "padsio.h"
#include "notenames.h"

#include "audio.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <cmath>
extern int g_settings_group;   // ui_settings.cpp: the group shown in the Settings tab

Prefs g_prefs;
std::string g_render_active;
std::string g_render_gpu;
bool g_render_accel = false, g_render_vsync = false, g_render_cpu_gl = false;
int  g_render_maxtex = 0;
std::vector<std::string> g_render_drivers;
static int g_latency_auto = 20;       // what audio_open() measured, to tell "left alone" from "set by the user"

fs::path prefs_config_dir() {
    fs::path base;
    if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x) base = x;
    else if (const char* h = std::getenv("HOME"); h && *h)       base = fs::path(h) / ".config";
    else                                                         base = ".";
    return base / "average-synth-software";
}

static fs::path prefs_path() { return prefs_config_dir() / "settings.conf"; }

void prefs_load() {
    std::ifstream f(prefs_path());
    if (!f) return;                                                  // first run: defaults
    std::string line;
    bool have_db = false, frame_v = false;                           // frame_v: the file was written by a build where the title bar is a choice (older files always said native_frame 1 by default)
    while (std::getline(f, line)) {
        std::istringstream in(line);
        std::string key;
        if (!(in >> key) || key[0] == '#') continue;
        if (key == "render_driver") {                                // the one text value: letters, digits, '_' and '-' only
            std::string name;
            in >> name;
            if (!name.empty() && name.size() <= 32 && std::all_of(name.begin(), name.end(), [](unsigned char ch) { return std::isalnum(ch) || ch == '_' || ch == '-'; }))
                g_prefs.render_driver = name;
            continue;
        }
        if (key == "theme") {                                        // a name: the rest of the line
            std::string name;
            std::getline(in, name);
            while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) name.erase(name.begin());
            while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
            if (!name.empty() && name.size() <= 64) g_prefs.theme = name;
            continue;
        }
        if (key == "midi_map") {                                     // midi_map <function> <control>
            int tg = -1, src = -2;
            if (in >> tg >> src && tg >= 0 && tg < 32 && src >= -1 && src < 2000) {
                if ((int)g_prefs.midi_bind.size() <= tg) g_prefs.midi_bind.resize(tg + 1, -2);
                g_prefs.midi_bind[tg] = src;
            }
            continue;
        }
        if (key == "plugmidi") {                                     // plugmidi <control> <parameter id> <hex plugin id> <hex label>   ("-" = empty)
            int src = -1;  unsigned long pid = 0;  std::string hid, hlab;
            if (in >> src >> pid >> hid >> hlab && src >= 0 && src < 2000 && g_prefs.plug_bind.size() < 256) {
                auto unhex = [](const std::string& h) { std::string o;  if (h == "-") return o;  for (size_t i = 0; i + 1 < h.size(); i += 2) o += (char)std::strtol(h.substr(i, 2).c_str(), nullptr, 16);  return o; };
                Prefs::PlugBind b;  b.source = src;  b.param = (uint32_t)pid;  b.plugin = unhex(hid);  b.label = unhex(hlab);
                if (!b.plugin.empty()) g_prefs.plug_bind.push_back(b);
            }
            continue;
        }
        if (key == "last_project") {                                 // a path: the rest of the line
            std::string name;
            std::getline(in, name);
            while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) name.erase(name.begin());
            while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
            if (name.size() <= 1000) g_prefs.last_project = name;
            continue;
        }
        if (key == "midi_device2") {
            std::string name;
            std::getline(in, name);
            while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) name.erase(name.begin());
            while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
            if (name.size() <= 200) g_prefs.midi_device2 = name;
            continue;
        }
        if (key == "midi_device") {                                  // the rest of the line (a device name has spaces)
            std::string name;
            std::getline(in, name);
            while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) name.erase(name.begin());
            while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
            if (name.size() <= 200) g_prefs.midi_device = name;
            continue;
        }
        if (key == "audio_in0" || key == "audio_in1") {                 // the rest of the line (a device name has spaces)
            std::string name;
            std::getline(in, name);
            while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) name.erase(name.begin());
            while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
            if (name.size() <= 200) g_prefs.audio_in[key == "audio_in1" ? 1 : 0] = name;
            continue;
        }
        if (key == "sf_dir") {                                          // a SoundFont folder (the rest of the line)
            std::string name;
            std::getline(in, name);
            while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) name.erase(name.begin());
            while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
            if (!name.empty() && name.size() <= 1000 && g_prefs.sf_dirs.size() < 64) g_prefs.sf_dirs.push_back(name);
            continue;
        }
        if (key == "notename") {                                      // a default custom note name: the pitch, then the name (rest of the line)
            int n = -1;  std::string name;
            if (in >> n) { std::getline(in >> std::ws, name);  while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back(); }
            if (n >= 0 && n <= 127) notenames::set_custom(notenames::g_app, n, name);
            continue;
        }
        if (padsio::read_line(key, in, g_prefs.pads)) continue;      // pad / padsample / padfx
        double v = 0;
        if (!(in >> v) || !std::isfinite(v)) continue;
        if      (key == "snap")       g_prefs.snap_idx   = (int)std::clamp(v, 0.0, 4.0);
        else if (key == "zoom")       g_prefs.zoom       = (float)std::clamp(v, 20.0, 300.0);
        else if (key == "roll_row_h") g_prefs.roll_row_h = (float)std::clamp(v, 10.0, 80.0);
        else if (key == "ch_row_h")   g_prefs.ch_row_h   = (float)std::clamp(v, 56.0, 400.0);
        else if (key == "ghost")      g_prefs.ghost      = v != 0;
        else if (key == "ui_scale")   g_prefs.ui_scale   = v < 37.5 ? 0 : (int)std::clamp(v, 75.0, 200.0);
        else if (key == "win_w")      g_prefs.win_w      = (int)std::clamp(v, 0.0, 16384.0);
        else if (key == "win_h")      g_prefs.win_h      = (int)std::clamp(v, 0.0, 16384.0);
        else if (key == "win_max")    g_prefs.win_max    = v != 0;
        else if (key == "native_frame") g_prefs.native_frame = v != 0;
        else if (key == "frame_v")    frame_v = true;
        else if (key == "smooth_text") g_prefs.smooth_text = v != 0;
        else if (key == "follow")     g_prefs.follow_mode = (int)std::clamp(v, 0.0, 2.0);
        else if (key == "follow_pos") g_prefs.follow_pos  = (int)std::clamp(v, 0.0, 100.0);
        else if (key == "pencil")     g_prefs.pencil     = v != 0;
        else if (key == "master_db")  { g_prefs.master_db = (float)std::clamp(v, (double)Synth::MASTER_DB_MIN, (double)Synth::MASTER_DB_MAX); have_db = true; }
        else if (key == "volume" && !have_db)                     // before 0.4.0: a 0..1 slider that was squared
            g_prefs.master_db = v <= 0.0 ? Synth::MASTER_DB_MIN
                                         : (float)std::clamp(40.0 * std::log10(v), (double)Synth::MASTER_DB_MIN, (double)Synth::MASTER_DB_MAX);
        else if (key == "limiter")    g_prefs.limiter    = v != 0;
        else if (key == "vel_curve")  g_prefs.vel_curve  = v != 0.0 ? 1 : 0;
        else if (key == "sample_rate") { g_prefs.sample_rate = v == 48000 ? 48000 : 44100;  audio_set_sample_rate(g_prefs.sample_rate); }
        else if (key == "audio_buffer") { g_prefs.audio_buffer = (int)std::clamp(v, 128.0, 2048.0);  g_audio_buffer = g_prefs.audio_buffer; }
        else if (key == "wav_format")    g_prefs.wav_format    = (int)std::clamp(v, 0.0, 2.0);
        else if (key == "roll_labels")   g_prefs.roll_labels   = (int)std::clamp(v, 0.0, 3.0);
        else if (key == "visual_tab")    g_prefs.visual_tab    = v != 0.0;
        else if (key == "theme_working") g_prefs.theme_working = v != 0.0;
        else if (key == "ruler_snap2")   g_prefs.ruler_snap    = (int)std::clamp(v, 0.0, 5.0);   // (the old yes / no key "ruler_snap" is ignored)
        else if (key == "aud_lossy")     g_prefs.audio_lossy   = (int)std::clamp(v, 0.0, 2.0);
        else if (key == "aud_kbps")      g_prefs.audio_kbps    = (int)std::clamp(v, 64.0, 320.0);
        else if (key == "aud_flac")      g_prefs.audio_flac    = v != 0;
        else if (key == "wav_rate")      g_prefs.wav_rate      = (v == 48000 || v == 88200 || v == 96000) ? (int)v : 44100;
        else if (key == "wav_normalize") g_prefs.wav_normalize = v != 0;
        else if (key == "waste_loopxf") g_waste_loopxf = (int)std::clamp(v, 0.0, 2.0);
        else if (key == "settings_group") g_settings_group = (int)std::clamp(v, 0.0, 4.0);
        else if (key == "waste_steal") g_waste_steal = (int)std::clamp(v, 0.0, 2.0);
        else if (key == "waste_sendlvl") g_waste_sendlvl = (int)std::clamp(v, 0.0, 200.0);
        else if (key == "waste_atten")  g_waste_atten = (int)std::clamp(v, 0.0, 2.0);
        else if (key == "waste_interp") g_waste_interp = (int)std::clamp(v, 0.0, 2.0);
        else if (key == "sf_engine")   g_sf_engine = (int)std::clamp(v, 0.0, 1.0);
        else if (key == "max_voices") g_prefs.max_voices = (int)std::clamp(v, (double)MAX_VOICES_MIN, (double)MAX_VOICES_MAX);
        else if (key == "metro_vol")  g_prefs.metro_vol  = std::clamp(v, 0.0, 1.0);
        else if (key == "metronome")  g_prefs.metronome  = v != 0;
        else if (key == "sf_custom")   g_prefs.sf_custom = v != 0;
        else if (key == "arec_arm")    g_prefs.arec_arm_mask = (int)std::clamp(v, 0.0, 3.0);
        else if (key == "arec_format") g_prefs.arec_format = (int)std::clamp(v, 0.0, 2.0);
        else if (key == "arec_gain0")  g_prefs.arec_gain_db[0] = (float)std::clamp(v, (double)-12.0, (double)36.0);
        else if (key == "arec_gain1")  g_prefs.arec_gain_db[1] = (float)std::clamp(v, (double)-12.0, (double)36.0);
        else if (key == "arec_offset") g_prefs.arec_offset_ms = (int)std::clamp(v, -250.0, 250.0);
        else if (key == "latency_ms") g_prefs.latency_ms = (int)std::clamp(v, -1.0, 250.0);
        else if (key == "keys")       g_prefs.keys       = v != 0;
        else if (key == "pads_on")    g_prefs.pads.enabled = v != 0;
        else if (key == "pad_bank")   g_prefs.pads.bank    = (int)std::clamp(v, 0.0, (double)PAD_BANKS - 1);
        else if (key == "pad_channel") g_prefs.pads.channel = (int)std::clamp(v, -2.0, (double)Synth::NUM_CHANNELS - 1);
        else if (key == "mid_font")   g_prefs.copy_font  = v != 0;
        else if (key == "fps_mode")   g_prefs.fps_mode = (int)std::clamp(v, 0.0, 2.0);
        else if (key == "vsync")      g_prefs.vsync = v != 0;
        else if (key == "power_save") g_prefs.power_save = v != 0;
        else if (key == "sf_lowmem") g_prefs.sf_lowmem = v != 0;
        else if (key == "compact_samples") g_prefs.compact_samples = v != 0;
        else if (key == "keep_awake") g_prefs.keep_awake = v != 0;
        else if (key == "keep_awake_cores") g_prefs.keep_awake_cores = (int)std::clamp(v, 0.0, 8.0);
        else if (key == "keep_awake_duty") g_prefs.keep_awake_duty = (int)std::clamp(v, 10.0, 100.0);
        else if (key == "smp_copy")   g_prefs.smp_copy = v != 0;
        else if (key == "eq_curve")   g_prefs.eq_curve = (int)std::clamp(v, 0.0, 2.0);
        else if (key == "bm_type")    g_prefs.bm_type = (int)std::clamp(v, 0.0, 3.0);
        else if (key == "metro_sound") g_prefs.metro_sound = (int)std::clamp(v, 0.0, 3.0);
        else if (key == "export_speed") g_prefs.export_speed = (int)std::clamp(v, 25.0, 200.0);
        else if (key == "knob_image")  g_prefs.knob_image = v != 0;
        else if (key == "knob_scale")  g_prefs.knob_scale = (int)std::clamp(v, 75.0, 150.0);
        else if (key == "fx_min")      g_prefs.fx_min = (int)std::clamp(v, 0.0, 31.0);
        else if (key == "tab_style")   g_prefs.tab_style = (int)std::clamp(v, 0.0, 3.0);
        else if (key == "start_tab")   g_prefs.start_tab = (int)std::clamp(v, 0.0, 12.0);
        else if (key == "show_seeker") g_prefs.show_seeker = v != 0;
        else if (key == "scale_shade") g_prefs.scale_shade = v != 0;
        else if (key == "seeker_size") g_prefs.seeker_size = (int)std::clamp(v, 0.0, 2.0);
        else if (key == "seeker_snap") g_prefs.seeker_snap = (int)std::clamp(v, 0.0, 3.0);
        else if (key == "reopen_last") g_prefs.reopen_last = v != 0;
        else if (key == "midi_follow_ch") g_prefs.midi_follow_ch = v != 0.0;
        else if (key == "plugin_pdc") g_plugin_pdc = v != 0.0;
        else if (key == "midi_takeover") g_prefs.midi_takeover = v != 0.0;
        else if (key == "midi_hold_max_s") g_prefs.midi_hold_max_s = (int)std::clamp(v, 0.0, 3600.0);
        else if (key == "octave_start") g_prefs.octave_start = (int)std::clamp(v, -5.0, 5.0);
        else if (key == "autosave_secs") g_prefs.autosave_secs = (int)std::clamp(v, 0.0, 3600.0);
        else if (key == "mid_format") g_prefs.mid_format = v == 0 ? 0 : 1;
        else if (key == "pkg_font")   g_prefs.pkg_font = v != 0;
        else if (key == "proj_font")  g_prefs.project_font = v != 0;
        else if (key == "note_style") { notenames::g_naming.style    = (int)std::clamp(v, 0.0, 2.0);  notenames::touch(); }
        else if (key == "note_acc")   { notenames::g_naming.acc      = (int)std::clamp(v, 0.0, 2.0);  notenames::touch(); }
        else if (key == "note_c4")    { notenames::g_naming.middle_c = (int)std::clamp(v, 3.0, 5.0);  notenames::touch(); }
        // unknown keys are skipped, so a newer file still loads in an older build
    }
    if (!frame_v) g_prefs.native_frame = false;                      // an older file: the own title bar is the default now (Settings can switch back)
}

void prefs_apply(Synth& s) {
    g_latency_auto = g_latency_ms.load();                            // measured by audio_open()
    if (g_prefs.latency_ms >= 0) g_latency_ms = g_prefs.latency_ms;
    s.master_db     = g_prefs.master_db;
    g_limiter_on    = g_prefs.limiter;
    g_vel_curve     = g_prefs.vel_curve;
    audio_set_max_voices(g_prefs.max_voices);                        // the first soundfont is already loaded: limit it now, later ones follow g_max_voices
    g_metro_vol     = g_prefs.metro_vol;
    g_metronome     = g_prefs.metronome;
    g_metro_sound   = g_prefs.metro_sound;
    s.octave_shift  = g_prefs.octave_start;
    s.keys_enabled  = g_prefs.keys;
    s.pads          = g_prefs.pads;
    for (int b = 0; b < PAD_BANKS; ++b)                                    // load the samples now, so the first press does not wait for a file
        for (int i = 0; i < PAD_COUNT; ++i)
            if (s.pads.pad[b][i].type == PAD_SAMPLE) {
                audio_sample_ensure(b * PAD_COUNT + i, s.pads.pad[b][i].path);
                audio_sample_set_sends(b * PAD_COUNT + i, s.pads.pad[b][i].send_rev, s.pads.pad[b][i].send_cho, s.pads.pad[b][i].send_x[0], s.pads.pad[b][i].send_x[1]);
            }
}

void prefs_save(const Synth& s) {
    const fs::path path = prefs_path();
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    fs::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        if (!f) return;                                              // best effort: a lost preference is no reason to complain
        const int lat = g_latency_ms.load();
        f << std::setprecision(6);
        f << "# Average Synth Software preferences (one 'name value' per line; 1 = on, 0 = off)\n";
        f << "master_db "  << s.master_db << "\n";
        f << "limiter "    << (g_limiter_on.load() ? 1 : 0) << "\n";
        f << "vel_curve "  << g_vel_curve.load() << "\n";
        f << "sample_rate " << g_prefs.sample_rate << "\n";
        f << "audio_buffer " << g_prefs.audio_buffer << "\n";
        f << "max_voices " << g_max_voices.load() << "\n";
        f << "sf_engine " << g_sf_engine.load() << "\n";
        f << "waste_interp " << g_waste_interp.load() << "\n";
        f << "waste_atten " << g_waste_atten.load() << "\n";
        f << "waste_loopxf " << g_waste_loopxf.load() << "\n";
        f << "waste_sendlvl " << g_waste_sendlvl.load() << "\n";
        f << "waste_steal " << g_waste_steal.load() << "\n";
        f << "settings_group " << g_settings_group << "\n";
        f << "wav_format " << g_prefs.wav_format << "\n";
        f << "roll_labels " << g_prefs.roll_labels << "\n";
        f << "visual_tab " << (g_prefs.visual_tab ? 1 : 0) << "\n";
        f << "theme " << g_prefs.theme << "\n";
        f << "theme_working " << (g_prefs.theme_working ? 1 : 0) << "\n";
        f << "ruler_snap2 " << g_prefs.ruler_snap << "\n";
        f << "aud_lossy " << g_prefs.audio_lossy << "\n";
        f << "aud_kbps " << g_prefs.audio_kbps << "\n";
        f << "aud_flac " << (g_prefs.audio_flac ? 1 : 0) << "\n";
        f << "wav_rate " << g_prefs.wav_rate << "\n";
        f << "wav_normalize " << (g_prefs.wav_normalize ? 1 : 0) << "\n";
        f << "metro_vol "  << g_metro_vol.load() << "\n";
        f << "metro_sound " << g_prefs.metro_sound << "\n";
        f << "octave_start " << g_prefs.octave_start << "\n";
        f << "midi_follow_ch " << (g_prefs.midi_follow_ch ? 1 : 0) << "\n";
        f << "plugin_pdc " << (g_plugin_pdc.load() ? 1 : 0) << "\n";
        f << "midi_takeover " << (g_prefs.midi_takeover ? 1 : 0) << "\n";
        f << "midi_hold_max_s " << g_prefs.midi_hold_max_s << "\n";
        f << "export_speed " << g_prefs.export_speed << "\n";
        f << "knob_image " << (g_prefs.knob_image ? 1 : 0) << "\n";
        f << "knob_scale " << g_prefs.knob_scale << "\n";
        f << "fx_min " << g_prefs.fx_min << "\n";
        f << "tab_style " << g_prefs.tab_style << "\n";
        f << "start_tab " << g_prefs.start_tab << "\n";
        f << "show_seeker " << (g_prefs.show_seeker ? 1 : 0) << "\n";
        f << "scale_shade " << (g_prefs.scale_shade ? 1 : 0) << "\n";
        f << "seeker_size " << g_prefs.seeker_size << "\n";
        f << "seeker_snap " << g_prefs.seeker_snap << "\n";
        f << "reopen_last " << (g_prefs.reopen_last ? 1 : 0) << "\n";
        f << "note_style " << notenames::g_naming.style << "\n";
        f << "note_acc " << notenames::g_naming.acc << "\n";
        f << "note_c4 " << notenames::g_naming.middle_c << "\n";
        for (const auto& kv : notenames::g_app) f << "notename " << kv.first << ' ' << kv.second << "\n";
        if (!s.project_path.empty()) f << "last_project " << s.project_path.string() << "\n";
        f << "autosave_secs " << g_prefs.autosave_secs << "\n";
        f << "metronome "  << (g_metronome.load() ? 1 : 0) << "\n";
        f << "latency_ms " << (lat == g_latency_auto ? -1 : lat) << "\n";   // -1: not changed, keep measuring
        f << "keys "       << (s.keys_enabled ? 1 : 0) << "\n";
        f << "snap "       << g_prefs.snap_idx << "\n";
        f << "zoom "       << g_prefs.zoom << "\n";
        f << "roll_row_h " << g_prefs.roll_row_h << "\n";
        f << "ch_row_h "   << g_prefs.ch_row_h << "\n";
        f << "ghost "      << (g_prefs.ghost ? 1 : 0) << "\n";
        f << "follow "     << g_prefs.follow_mode << "\n";
        f << "render_driver " << g_prefs.render_driver << "\n";
        for (int i = 0; i < 2; ++i) if (!g_prefs.audio_in[i].empty()) f << "audio_in" << i << " " << g_prefs.audio_in[i] << "\n";
        if (g_prefs.sf_custom) { f << "sf_custom 1\n";  for (const std::string& d : g_prefs.sf_dirs) f << "sf_dir " << d << "\n"; }
        f << "arec_arm " << g_prefs.arec_arm_mask << "\n";
        f << "arec_format " << g_prefs.arec_format << "\n";
        for (int i = 0; i < 2; ++i) if (g_prefs.arec_gain_db[i] != 0.0f) f << "arec_gain" << i << " " << g_prefs.arec_gain_db[i] << "\n";
        f << "arec_offset " << g_prefs.arec_offset_ms << "\n";
        if (!g_prefs.midi_device.empty()) f << "midi_device " << g_prefs.midi_device << "\n";
        if (!g_prefs.midi_device2.empty()) f << "midi_device2 " << g_prefs.midi_device2 << "\n";
        for (size_t i = 0; i < g_prefs.midi_bind.size(); ++i) if (g_prefs.midi_bind[i] != -2) f << "midi_map " << i << " " << g_prefs.midi_bind[i] << "\n";
        for (const Prefs::PlugBind& b : g_prefs.plug_bind) {
            auto hex = [](const std::string& s) { if (s.empty()) return std::string("-");  static const char* D = "0123456789abcdef";  std::string o;  for (unsigned char ch : s) { o += D[ch >> 4];  o += D[ch & 15]; }  return o; };
            f << "plugmidi " << b.source << " " << b.param << " " << hex(b.plugin) << " " << hex(b.label) << "\n";
        }
        f << "ui_scale "   << g_prefs.ui_scale << "\n";
        f << "win_w "      << g_prefs.win_w << "\n";
        f << "win_h "      << g_prefs.win_h << "\n";
        f << "win_max "    << (g_prefs.win_max ? 1 : 0) << "\n";
        f << "pads_on "    << (s.pads.enabled ? 1 : 0) << "\n";
        f << "pad_bank "   << s.pads.bank << "\n";
        f << "pad_channel " << s.pads.channel << "\n";
        padsio::write(f, s.pads);
        f << "frame_v 1\n";
        f << "native_frame " << (g_prefs.native_frame ? 1 : 0) << "\n";
        f << "smooth_text " << (g_prefs.smooth_text ? 1 : 0) << "\n";
        f << "follow_pos " << g_prefs.follow_pos << "\n";
        f << "pencil "     << (g_prefs.pencil ? 1 : 0) << "\n";
        f << "mid_font "   << (g_prefs.copy_font ? 1 : 0) << "\n";
        f << "fps_mode " << g_prefs.fps_mode << "\n";
        f << "vsync " << (g_prefs.vsync ? 1 : 0) << "\n";
        f << "power_save " << (g_prefs.power_save ? 1 : 0) << "\n";
        f << "sf_lowmem " << (g_prefs.sf_lowmem ? 1 : 0) << "\n";
        f << "compact_samples " << (g_prefs.compact_samples ? 1 : 0) << "\n";
        f << "keep_awake " << (g_prefs.keep_awake ? 1 : 0) << "\n";
        f << "keep_awake_cores " << g_prefs.keep_awake_cores << "\n";
        f << "keep_awake_duty " << g_prefs.keep_awake_duty << "\n";
        f << "smp_copy " << (g_prefs.smp_copy ? 1 : 0) << "\n";
        f << "eq_curve " << g_prefs.eq_curve << "\n";
        f << "bm_type " << g_prefs.bm_type << "\n";
        f << "mid_format " << g_prefs.mid_format << "\n";
        f << "pkg_font "   << (g_prefs.pkg_font ? 1 : 0) << "\n";
        f << "proj_font "  << (g_prefs.project_font ? 1 : 0) << "\n";
        if (!f) return;
    }
    fs::rename(tmp, path, ec);
}
