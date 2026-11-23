#include "project.h"
#include "midi_import.h"
#include "notenames.h"

#include "audio.h"

#include <fstream>
#include <iterator>
#include <mutex>

// Adds a parsed file to the song: tempo, time signature, loop and the settings of channels that already have notes stay as they are.
static bool import_midi_add(Synth& s, const fs::path& path, MidiImport& in, const MidiImportOpts& opt, std::string& msg) {
    const int64_t shift = opt.at_play_from ? std::max<int64_t>(0, s.play_from) : 0;
    const int64_t kMaxNotes = 300000;
    // where each file channel goes
    int dest[Synth::NUM_CHANNELS];
    int sources = 0, last_src = -1;
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        dest[c] = opt.channel >= 0 ? std::clamp(opt.channel, 0, Synth::NUM_CHANNELS - 1) : c;
        if (!in.ch[c].notes.empty()) { ++sources; last_src = c; }
    }
    if (sources == 0) { msg = "There are no notes in " + path.filename().string(); return false; }
    int64_t total[Synth::NUM_CHANNELS] = {};
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) total[dest[c]] += (int64_t)in.ch[c].notes.size();
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c)
        if (total[c] > 0 && (int64_t)s.tracks[c].notes.size() + total[c] > kMaxNotes) { msg = "Too many notes on channel " + std::to_string(c + 1); return false; }

    s.all_notes_off();
    size_t markers_added = 0;
    for (const SongMarker& m : in.markers) {
        const size_t before = s.markers.size();
        s.set_marker(m.tick + shift, m.name);
        if (s.markers.size() > before) ++markers_added;
    }
    bool key_taken = false;
    if (in.key_root >= 0 && s.key_root < 0) { s.key_root = in.key_root;  s.key_minor = in.key_minor;  key_taken = true; }
    int added = 0, skipped_ctl = 0, kept_settings = 0, to_channels = 0;
    std::vector<bool> touched(Synth::NUM_CHANNELS, false), existing(Synth::NUM_CHANNELS, false);
    for (int d = 0; d < Synth::NUM_CHANNELS; ++d) existing[d] = !s.tracks[d].notes.empty();
    const bool one_target = opt.channel >= 0;
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        MidiImport::Chan& ic = in.ch[c];
        if (ic.notes.empty()) continue;
        const int d = dest[c];
        const bool had_notes = !s.tracks[d].notes.empty() || touched[d];
        if (!touched[d]) { s.push_undo(d);  touched[d] = true; ++to_channels; }
        for (NoteEvent n : ic.notes) {
            n.start += shift;  n.selected = false;  n.pasted = false;
            s.tracks[d].notes.push_back(n);
            ++added;
        }
        // a channel with no notes yet takes the file's instrument and knobs; one that has notes keeps its own
        if (!had_notes) {
            const int count = std::max(1, s.preset_count);
            if (ic.preset >= 0) s.ch[d].preset = std::min(ic.preset, count - 1);
            s.ch[d].want_bank = ic.want_bank;  s.ch[d].want_prog = ic.want_prog;
            if (!ic.name.empty() && s.ch[d].name.empty() && !one_target) s.ch[d].name = ic.name;
            g_ch_send[d][FX_REVERB] = ic.send_rev;  g_ch_send[d][FX_CHORUS] = ic.send_cho;
            s.ch[d].tune = ic.tune;  s.ch[d].transpose = ic.transpose;
            s.ch[d].volume = std::clamp(ic.volume, 0.0f, 1.0f);
            s.ch[d].expression = std::clamp(ic.expression, 0.0f, 1.0f);
            s.ch[d].pan = std::clamp(ic.pan, -1.0f, 1.0f);
            s.ch[d].bend_range = ic.bend_range;
        } else if (existing[d]) ++kept_settings;
        // controller data only fills lanes that are empty (two lanes would mix into nonsense)
        bool any_ctl = false;
        for (int t = 0; t < CTL_COUNT; ++t) if (!ic.ctl[t].empty()) any_ctl = true;
        if (any_ctl) {
            if (one_target && sources > 1 && c != last_src) { ++skipped_ctl; }          // many channels onto one: the last one's controllers would fight; keep none of them
            else {
                bool pushed = false;
                for (int t = 0; t < CTL_COUNT; ++t) {
                    if (ic.ctl[t].empty()) continue;
                    int dt = t;                                                          // the lane it goes to (a custom lane goes to the one with its CC number, or a free one)
                    if (t >= CTL_CUSTOM0 && t < CTL_CUSTOM0 + NUM_CUSTOM) {
                        const int cc = ic.custom_cc[t - CTL_CUSTOM0];
                        int slot = s.custom_lane_of_cc(d, cc);
                        for (int i = 0; i < NUM_CUSTOM && slot < 0; ++i) if (s.ch[d].custom_cc[i] < 0 && s.tracks[d].ctl[CTL_CUSTOM0 + i].empty()) slot = i;
                        if (slot < 0) { ++skipped_ctl; continue; }
                        if (s.ch[d].custom_cc[slot] != cc && s.tracks[d].ctl[CTL_CUSTOM0 + slot].empty()) s.set_custom_assign(d, slot, cc, s.ch[d].custom_target[slot]);
                        else if (s.ch[d].custom_cc[slot] != cc) { ++skipped_ctl; continue; }
                        dt = CTL_CUSTOM0 + slot;
                    }
                    if (!s.tracks[d].ctl[dt].empty()) { ++skipped_ctl; continue; }
                    if (!pushed) { s.push_ctl_undo(d);  pushed = true; }
                    const bool src_wide = t >= CTL_CUSTOM0 && t < CTL_CUSTOM0 + NUM_CUSTOM && ic.custom_wide[t - CTL_CUSTOM0];
                    if (dt >= CTL_CUSTOM0 && dt < CTL_CUSTOM0 + NUM_CUSTOM && src_wide && s.ch[d].custom_wide[dt - CTL_CUSTOM0] == false) s.set_custom_wide(d, dt - CTL_CUSTOM0, true);   // (the lane is empty here: it can become 14 bit)
                    const bool dst_wide = dt >= CTL_CUSTOM0 && dt < CTL_CUSTOM0 + NUM_CUSTOM && s.ch[d].custom_wide[dt - CTL_CUSTOM0];
                    for (CtlEvent e : ic.ctl[t]) {
                        e.tick += shift;
                        if (src_wide && !dst_wide) e.value = custom_to_narrow(e.value);        // (a lane that could not become 14 bit: 7 bit values)
                        else if (!src_wide && dst_wide) e.value = custom_to_wide(e.value);
                        s.tracks[d].ctl[dt].push_back(e);
                    }
                }
            }
        }
    }
    for (int d = 0; d < Synth::NUM_CHANNELS; ++d) {
        if (!touched[d]) continue;
        std::vector<NoteEvent>& v = s.tracks[d].notes;
        std::stable_sort(v.begin(), v.end(), [](const NoteEvent& a, const NoteEvent& b) { return a.start < b.start; });
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        s.apply_channels_locked();
    }
    int first = -1;
    for (int d = 0; d < Synth::NUM_CHANNELS && first < 0; ++d) if (touched[d]) first = d;
    if (first >= 0) s.select_channel(first);
    s.refresh_preset_name();
    s.scan_missing_instruments();
    s.dirty = true;

    msg = "Added " + std::to_string(added) + " notes from " + path.filename().string() + " to " + std::to_string(to_channels) + " channel" + (to_channels > 1 ? "s" : "") +
          (shift > 0 ? " at the play position" : "") + (markers_added ? ", " + std::to_string(markers_added) + " marker" + (markers_added > 1 ? "s" : "") : std::string()) +
          (key_taken ? std::string(", key ") + key_root_name(s.key_root) + (s.key_minor ? " minor" : " major") : std::string()) + (kept_settings ? " (channels that had notes kept their instrument)" : "") +
          (skipped_ctl ? ", " + std::to_string(skipped_ctl) + " controller lane" + (skipped_ctl > 1 ? "s" : "") + " skipped" : "") + in.warnings +
          " (Undo takes it back one channel at a time)";
    return true;
}

// Replaces the song with the contents of a Standard MIDI File (like Open does with a project).
bool import_midi(Synth& s, const fs::path& path, std::string& msg, const MidiImportOpts& opt) {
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
            int idx = sf_get_presetindex(g_sf[0], 128, program);
            if (idx < 0) idx = sf_get_presetindex(g_sf[0], 128, 0);
            for (int p = 0; p < 128 && idx < 0; ++p) idx = sf_get_presetindex(g_sf[0], 128, p);   // any kit the font has
            return idx;
        }
        int idx = sf_get_presetindex(g_sf[0], bank, program);
        if (idx < 0 && bank != 0) idx = sf_get_presetindex(g_sf[0], 0, program);                  // a bank the font doesn't have: plain General MIDI
        return idx;
    };

    MidiImport in;
    std::string err;
    if (!midi_import_build(data, find_preset, in, err)) { msg = err; return false; }

    if (opt.add) return import_midi_add(s, path, in, opt, msg);

    // Apply: the same steps as New, then fill in the song
    s.all_notes_off();
    int def = sf_get_presetindex(g_sf[0], 0, 0);                                  // GM piano for the channels the file doesn't use
    if (def < 0) def = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        tempo_reset(in.tempo[0].bpm);
        for (size_t i = 1; i < in.tempo.size(); ++i) tempo_set(in.tempo[i].tick, in.tempo[i].bpm);
        audio_set_time_sig_map(in.tsmap);
    }
    s.loop_start = s.loop_end = 0;  s.loop_on = false;  s.sync_loop();
    if (in.loop_start >= 0 && in.loop_end > in.loop_start) s.set_loop(in.loop_start, in.loop_end, false);   // the file's loop markers: the region is marked, the loop stays off
    s.markers = in.markers;  s.key_root = in.key_root;  s.key_minor = in.key_minor;          // the file's ruler markers and key
    g_export_delay_start = 0.0f;  g_export_delay_end = 0.0f;                                // like New: the delays belong to a song
    notenames::g_proj.clear();  notenames::touch();                                         // ... and so do the custom note names
    const int count = std::max(1, s.preset_count);
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        MidiImport::Chan& ic = in.ch[c];
        const Synth::SampleCfg keep_smp = s.ch[c].smp;                              // the channel's own sounds (Sampler tab) stay for later; the song's instrument plays instead
        s.ch[c] = Synth::ChannelCfg{};
        s.ch[c].smp = keep_smp;  s.ch[c].smp.on = false;
        s.ch[c].preset = ic.preset >= 0 ? std::min(ic.preset, count - 1) : def;
        s.ch[c].want_bank = ic.want_bank;  s.ch[c].want_prog = ic.want_prog;       // what the file asked for, also when the font lacks it
        s.ch[c].name = ic.name;                                                     // the file's track name, when one track holds just this channel
        g_ch_mono[c] = false;
        g_ch_send[c][FX_REVERB] = ic.send_rev;  g_ch_send[c][FX_CHORUS] = ic.send_cho;      // a song starts from its own sends (the effect settings stay as they are)
        if (!ic.notes.empty()) {
            s.ch[c].tune = ic.tune;  s.ch[c].transpose = ic.transpose;
            s.ch[c].volume = std::clamp(ic.volume, 0.0f, 1.0f);
            s.ch[c].expression = std::clamp(ic.expression, 0.0f, 1.0f);
            s.ch[c].pan = std::clamp(ic.pan, -1.0f, 1.0f);
            s.ch[c].bend_range = ic.bend_range;
        }
        s.tracks[c].notes = std::move(ic.notes);
        for (int t = 0; t < CTL_COUNT; ++t) s.tracks[c].ctl[t] = std::move(ic.ctl[t]);
        for (int i = 0; i < NUM_CUSTOM; ++i) { s.ch[c].custom_cc[i] = ic.custom_cc[i];  s.ch[c].custom_target[i] = 0;  g_ch_custom_target[c][i] = 0;  s.ch[c].custom_wide[i] = ic.custom_wide[i] && custom_wide_ok(ic.custom_cc[i]);  g_ch_custom_wide[c][i] = s.ch[c].custom_wide[i]; }      // (a song's custom lanes start as plain data)
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        s.apply_channels_locked();
    }
    s.apply_samples();                                                              // tell the audio the sampler is off (the sounds are kept, switch back in the channel's instrument menu)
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
          std::to_string(in.ts_num) + "/" + std::to_string(in.ts_den) + (in.tsmap.size() > 1 ? " and " + std::to_string(in.tsmap.size() - 1) + " signature change" + (in.tsmap.size() > 2 ? "s" : "") : std::string()) + ", " + std::to_string(in.tempo.size() > 1 ? in.tempo.size() - 1 : 0) +
          " tempo changes" + (in.markers.empty() ? std::string() : ", " + std::to_string(in.markers.size()) + " marker" + (in.markers.size() > 1 ? "s" : "")) +
          (in.key_root >= 0 ? std::string(", ") + key_root_name(in.key_root) + (in.key_minor ? " minor" : " major") : std::string()) + ")" + in.warnings +
          (s.font_missing.empty() ? std::string() : ", " + std::to_string(s.font_missing.size()) + " instrument" + (s.font_missing.size() > 1 ? "s" : "") + " not in the soundfont") +
          " - save it to keep it";
    return true;
}
