#include "project.h"
#include "midi_import.h"

#include "audio.h"
#include "tsf.h"

#include <fstream>
#include <iterator>
#include <mutex>

// Replaces the song with the contents of a Standard MIDI File (like Open does with a project).
bool import_midi(Synth& s, const fs::path& path, std::string& msg) {
    if (g_transport_running.load()) { msg = "Stop playing or recording first"; return false; }
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) { msg = "Couldn't open " + path.string(); return false; }
    if (size > (32u << 20)) { msg = "The MIDI file is too large"; return false; }
    std::ifstream f(path, std::ios::binary);
    if (!f) { msg = "Couldn't open " + path.string(); return false; }
    const std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());

    // Which instrument of the loaded soundfont a (bank, program) is; drums look for a kit in bank 128.
    auto find_preset = [](bool drum, int bank, int program) {
        if (drum) {
            int idx = tsf_get_presetindex(g_sf[0], 128, program);
            if (idx < 0) idx = tsf_get_presetindex(g_sf[0], 128, 0);
            for (int p = 0; p < 128 && idx < 0; ++p) idx = tsf_get_presetindex(g_sf[0], 128, p);   // any kit the font has
            return idx;
        }
        int idx = tsf_get_presetindex(g_sf[0], bank, program);
        if (idx < 0 && bank != 0) idx = tsf_get_presetindex(g_sf[0], 0, program);                  // a bank the font doesn't have: plain General MIDI
        return idx;
    };

    MidiImport in;
    std::string err;
    if (!midi_import_build(data, find_preset, in, err)) { msg = err; return false; }

    // Apply: the same steps as New, then fill in the song
    s.all_notes_off();
    int def = tsf_get_presetindex(g_sf[0], 0, 0);                                  // GM piano for the channels the file doesn't use
    if (def < 0) def = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        tempo_reset(in.tempo[0].bpm);
        for (size_t i = 1; i < in.tempo.size(); ++i) tempo_set(in.tempo[i].tick, in.tempo[i].bpm);
        audio_set_time_sig(in.ts_num, in.ts_den);
    }
    s.loop_start = s.loop_end = 0;  s.loop_on = false;  s.sync_loop();
    if (in.loop_start >= 0 && in.loop_end > in.loop_start) s.set_loop(in.loop_start, in.loop_end, false);   // the file's loop markers: the region is marked, the loop stays off
    g_export_delay_start = 0.0f;  g_export_delay_end = 0.0f;                                // like New: the delays belong to a song
    const int count = std::max(1, s.preset_count);
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        MidiImport::Chan& ic = in.ch[c];
        s.ch[c] = Synth::ChannelCfg{};
        s.ch[c].preset = ic.preset >= 0 ? std::min(ic.preset, count - 1) : def;
        s.ch[c].want_bank = ic.want_bank;  s.ch[c].want_prog = ic.want_prog;       // what the file asked for, also when the font lacks it
        s.ch[c].name = ic.name;                                                     // the file's track name, when one track holds just this channel
        g_ch_mono[c] = false;
        g_ch_send[c][FX_REVERB] = ic.send_rev;  g_ch_send[c][FX_CHORUS] = ic.send_cho;      // a song starts from its own sends (the effect settings stay as they are)
        if (!ic.notes.empty()) {
            s.ch[c].tune = ic.tune;  s.ch[c].transpose = ic.transpose;
            s.ch[c].volume = std::clamp(ic.volume, 0.0f, 1.0f);
            s.ch[c].pan = std::clamp(ic.pan, -1.0f, 1.0f);
            s.ch[c].bend_range = ic.bend_range;
        }
        s.tracks[c].notes = std::move(ic.notes);
        for (int t = 0; t < CTL_COUNT; ++t) s.tracks[c].ctl[t] = std::move(ic.ctl[t]);
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        s.apply_channels_locked();
    }
    int first = 0;
    while (first < Synth::NUM_CHANNELS - 1 && s.tracks[first].notes.empty()) ++first;
    s.select_channel(first);
    s.refresh_preset_name();
    s.scan_missing_instruments();
    s.clear_history();
    s.play_from = 0;
    s.project_path.clear();
    s.lost_font.clear();
    project_mark_clean(s);
    project_autosave_discard();
    s.saved_fp = 0;  s.dirty = true;                                               // imported, not saved: closing asks first

    msg = "Imported " + path.filename().string() + " (" + std::to_string(in.notes) + " notes on " + std::to_string(in.channels_used) + " channels, " +
          std::to_string(in.ts_num) + "/" + std::to_string(in.ts_den) + ", " + std::to_string(in.tempo.size() > 1 ? in.tempo.size() - 1 : 0) +
          " tempo changes)" + in.warnings +
          (s.font_missing.empty() ? std::string() : ", " + std::to_string(s.font_missing.size()) + " instrument" + (s.font_missing.size() > 1 ? "s" : "") + " not in the soundfont") +
          " - save it to keep it";
    return true;
}
