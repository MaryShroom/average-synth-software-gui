#include "synth.h"
#include "tempo_detect.h"
#include "prefs.h"
#include "audiorec.h"
#include "samplefolder.h"
#include "sf2write.h"
#include "sf2read.h"

#include "audio.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>

// ---------------------------------------------------------------- channel settings

// Caller must hold g_mutex.
void Synth::apply_pan_locked(int c) {
    g_ch_pan[c] = ch[c].pan;
    audio_apply_pan(c);
}

static int64_t record_pos_frames();                       // defined with the notes below

std::string Synth::sample_path(const std::string& file) {
    if (file.empty()) return file;
    if (file.find('/') != std::string::npos || file.find('\\') != std::string::npos) return file;
    return (smpdir::dir() / file).string();
}
std::string Synth::sample_label(int c) const {
    const auto& z = ch[c].smp.zones;
    if (z.empty()) return "";
    const std::string& f = z[0].file;
    size_t a = f.find_last_of("/\\");  a = a == std::string::npos ? 0 : a + 1;
    size_t b = f.find_last_of('.');  if (b == std::string::npos || b <= a) b = f.size();
    return f.substr(a, b - a) + (z.size() > 1 ? " +" + std::to_string(z.size() - 1) : "");
}
void Synth::apply_sample(int c) {
    SampleCfg& k = ch[c].smp;
    if (!k.on || k.zones.empty()) { audio_set_channel_sample(c, nullptr);  return; }
    auto p = build_sample_patch(c);
    audio_set_channel_sample(c, p->ok() ? std::shared_ptr<const smp::Patch>(p) : nullptr);
}
std::shared_ptr<smp::Patch> Synth::build_sample_patch(int c) {
    SampleCfg& k = ch[c].smp;
    auto& rt = samp_rt[c];
    rt.resize(k.zones.size());
    auto p = std::make_shared<smp::Patch>();
    p->shift = k.shift;  p->formant = k.formant;
    p->attack = std::clamp(k.attack, 0.0f, 10.0f);  p->decay = std::clamp(k.decay, 0.001f, 20.0f);  p->sustain = std::clamp(k.sustain, 0.0f, 1.0f);  p->release = std::clamp(k.release, 0.001f, 20.0f);
    p->cutoff = std::clamp(k.cutoff, 20.0f, 20000.0f);  p->reso = std::clamp(k.reso, 0.0f, 1.0f);  p->fenv = std::clamp(k.fenv, -8.0f, 8.0f);  p->fdec = std::clamp(k.fdec, 0.005f, 20.0f);
    p->penv = std::clamp(k.penv, -48.0f, 48.0f);  p->pdec = std::clamp(k.pdec, 0.005f, 20.0f);
    p->name = sample_label(c);
    for (size_t i = 0; i < k.zones.size(); ++i) {
        const SampleZoneCfg& z = k.zones[i];
        SampleRt& r = rt[i];
        if (r.loaded != z.file || !r.data || r.rate != g_sample_rate) {
            std::string err;
            r.data = z.file.empty() ? nullptr : audio_sample_decode_file(sample_path(z.file), g_sample_rate, &err);
            r.loaded = z.file;  r.rate = g_sample_rate;  r.err = r.data ? "" : err;
        }
        smp::Zone q;                                                      // (a file that can't be read stays in the list, silent, for when it is back)
        if (r.data) {
            const double len = (double)r.data->frames();
            q.data = r.data;  q.data_rate = r.rate;
            q.root = std::clamp(z.root, 0, 127);  q.fine = std::clamp(z.fine, -100.0f, 100.0f);
            q.start = std::clamp((double)z.start * r.rate, 0.0, len - 4.0);
            q.end = z.end > z.start ? std::clamp((double)z.end * r.rate, q.start + 4.0, len) : len;
            q.loop = z.loop;
            q.loop_start = std::clamp((double)z.loop_start * r.rate, q.start, q.end - 4.0);
            q.loop_end = z.loop_end > z.loop_start ? std::clamp((double)z.loop_end * r.rate, q.loop_start + 2.0, q.end) : q.end;
            q.gain = std::clamp(z.gain, 0.0f, 4.0f);  q.scale = std::clamp(z.scale, 0.0f, 400.0f);
            q.lo = std::clamp(z.lo, 0, 127);  q.hi = std::clamp(z.hi, q.lo, 127);
            q.vlo = std::clamp(z.vlo, 1, 127);  q.vhi = std::clamp(z.vhi, q.vlo, 127);
        }
        p->zones.push_back(q);
    }
    return p;
}
std::string Synth::import_sf2(int c, const std::string& path, int index, int* kept, int* found) {
    std::error_code ec;
    const std::filesystem::path dir = smpdir::dir();
    if (dir.empty()) return "There is no samples folder (no home folder)";
    std::filesystem::create_directories(dir, ec);
    std::string stem = std::filesystem::path(path).stem().string();
    sf2r::Result r;  std::string err;
    {   // the preset name goes into the file names
        std::vector<sf2r::Preset> ps;
        if (!sf2r::list(path, ps, err)) return err;
        if (index >= 0 && index < (int)ps.size()) stem += " " + ps[(size_t)index].name;
    }
    if (!sf2r::extract(path, index, dir, stem, r, MAX_ZONES, err)) return err;
    SampleCfg& k = ch[c].smp;
    k.zones.clear();
    for (const sf2r::OutZone& o : r.zones) {
        SampleZoneCfg z;
        z.file = o.file;  z.root = o.root;  z.fine = o.fine;  z.gain = o.gain;  z.scale = o.scale;
        z.loop = o.loop;  z.loop_start = o.loop_start;  z.loop_end = o.loop_end;
        z.lo = o.lo;  z.hi = o.hi;  z.vlo = o.vlo;  z.vhi = o.vhi;
        k.zones.push_back(z);
    }
    k.attack = r.attack;  k.decay = r.decay;  k.sustain = r.sustain;  k.release = r.release;
    k.cutoff = r.cutoff;  k.reso = r.reso;  k.fenv = r.fenv;  k.fdec = r.fdec;  k.penv = r.penv;  k.pdec = r.pdec;
    k.on = true;
    k.shift = 0;  k.formant = false;                                        // (a soundfont plays its sounds at their own speed: plain Pitch)
    samp_rt[c].clear();
    {   std::ofstream rf(dir / (stem + " import.txt"));  if (rf) rf << "Imported from " << path << " (instrument " << index << ", " << r.name << ")\n" << r.report; }
    if (r.gaps) spread_sample_zones(c);                                     // (key ranges were left out: the sounds that are left share the keys again)
    apply_sample(c);
    if (kept) *kept = (int)r.zones.size();
    if (found) *found = r.found;
    return "";
}
std::string Synth::export_sample_sf2(int c, const std::string& path) {
    if (ch[c].smp.zones.empty()) return "This channel has no sampler sound";
    const std::shared_ptr<smp::Patch> p = build_sample_patch(c);
    if (!p->ok()) return "None of the sounds can be read";
    sf2w::Inst in;
    in.name = p->name;
    in.attack = p->attack;  in.decay = p->decay;  in.sustain = p->sustain;  in.release = p->release;
    in.cutoff = p->cutoff;  in.reso = p->reso;  in.fenv = p->fenv;  in.fdec = p->fdec;  in.penv = p->penv;  in.pdec = p->pdec;
    std::vector<std::vector<float>> tmp;                                    // float copies of the sounds that are stored compact (the writer takes interleaved float)
    tmp.reserve(p->zones.size());
    for (const smp::Zone& q : p->zones) {                                  // (a zone whose file can't be read is left out)
        if (!q.ok()) continue;
        sf2w::Zone z;
        if (q.data->mono || q.data->s16) { tmp.push_back(q.data->to_stereo_float());  z.pcm = tmp.back().data(); } else z.pcm = q.data->pcm.data();  z.frames = q.data->frames();  z.rate = q.data_rate;
        z.start = (size_t)q.start;  z.end = (size_t)q.end;
        z.root = q.root;  z.fine = q.fine;  z.gain = q.gain;  z.scale = q.scale;
        z.loop = q.loop;  z.loop_start = (size_t)q.loop_start;  z.loop_end = (size_t)q.loop_end;
        z.lo = q.lo;  z.hi = q.hi;  z.vlo = q.vlo;  z.vhi = q.vhi;
        in.zones.push_back(z);
    }
    std::string err;
    sf2w::write(in, path, err);
    return err;
}
void Synth::apply_samples() { for (int c = 0; c < NUM_CHANNELS; ++c) apply_sample(c); }
void Synth::reload_sample_data() {
    for (int c = 0; c < NUM_CHANNELS; ++c) for (SampleRt& r : samp_rt[c]) { r.data.reset();  r.loaded.clear(); }
    apply_samples();
}
void Synth::spread_sample_zones(int c) {
    auto& z = ch[c].smp.zones;
    std::vector<int> o(z.size());
    for (size_t i = 0; i < o.size(); ++i) o[i] = (int)i;
    std::stable_sort(o.begin(), o.end(), [&](int a, int b) { return z[(size_t)a].root < z[(size_t)b].root; });
    // recordings of the same root key are one group (velocity layers, below): the groups share the keyboard, each answering the keys nearest to its root
    std::vector<std::pair<size_t, size_t>> grp;                                         // [first, end) in the sorted order
    for (size_t k = 0; k < o.size();) { size_t e = k + 1;  while (e < o.size() && z[(size_t)o[e]].root == z[(size_t)o[k]].root) ++e;  grp.push_back({ k, e });  k = e; }
    for (size_t gi = 0; gi < grp.size(); ++gi) {
        const int lo = gi == 0 ? 0 : z[(size_t)o[grp[gi - 1].first]].hi + 1;
        int hi = gi + 1 == grp.size() ? 127 : (z[(size_t)o[grp[gi].first]].root + z[(size_t)o[grp[gi + 1].first]].root) / 2;
        hi = std::min(std::max(hi, lo), 127);
        for (size_t k = grp[gi].first; k < grp[gi].second; ++k) { z[(size_t)o[k]].lo = lo;  z[(size_t)o[k]].hi = hi; }
    }
    // two or more recordings of the same key (the same root) are velocity layers: they share the keys and take a slice of the velocities each, the first in the list the softest.
    // A group that already has its slices (nobody covers the whole 1..127) is left as the player set it.
    for (size_t k = 0; k < o.size();) {
        size_t e = k + 1;
        while (e < o.size() && z[(size_t)o[e]].root == z[(size_t)o[k]].root) ++e;
        const int n = (int)(e - k);
        if (n > 1) {
            std::vector<int> g(o.begin() + (long)k, o.begin() + (long)e);
            std::sort(g.begin(), g.end());                                              // (list order, not the sort above)
            bool fresh = false;
            for (int i : g) if (z[(size_t)i].vlo <= 1 && z[(size_t)i].vhi >= 127) fresh = true;
            const int lo = z[(size_t)g[0]].lo, hi = z[(size_t)g[0]].hi;
            for (int i : g) { z[(size_t)i].lo = lo;  z[(size_t)i].hi = hi; }           // the same keys for all of them
            if (fresh) for (int j = 0; j < n; ++j) { SampleZoneCfg& q = z[(size_t)g[(size_t)j]];  q.vlo = j * 127 / n + 1;  q.vhi = (j + 1) * 127 / n; }
        }
        k = e;
    }
}
std::string Synth::add_sample_zone(int c, const std::string& file, int* index, bool trim) {
    SampleCfg& k = ch[c].smp;
    if ((int)k.zones.size() >= MAX_ZONES) return "A channel can have 128 sounds";
    std::string err;
    auto d = audio_sample_decode_file(sample_path(file), g_sample_rate, &err);
    if (!d) return err.empty() ? "The file could not be read" : err;
    SampleZoneCfg z;
    z.file = file;
    const float pk = d->peak();
    z.gain = pk > 1e-4f ? std::clamp(0.9f / pk, 0.1f, 4.0f) : 1.0f;
    const int r = smp::detect_root(*d, g_sample_rate);
    if (r >= 0) z.root = r;
    z.loop_end = (float)d->frames() / (float)g_sample_rate;
    if (trim) {
        double a = 0.0, b = 0.0;
        if (smp::trim_silence(*d, g_sample_rate, a, b)) { z.start = (float)a;  z.end = b < (double)z.loop_end - 0.02 ? (float)b : 0.0f;  z.loop_start = z.start; }
    }
    k.on = true;
    k.zones.push_back(z);
    if (index) *index = (int)k.zones.size() - 1;
    samp_rt[c].resize(k.zones.size());
    SampleRt& rt = samp_rt[c].back();
    rt.data = d;  rt.loaded = file;  rt.rate = g_sample_rate;  rt.err.clear();
    spread_sample_zones(c);
    apply_sample(c);
    return "";
}
void Synth::copy_sampler(int from, int to, bool move) {
    if (from == to || from < 0 || to < 0 || from >= NUM_CHANNELS || to >= NUM_CHANNELS || ch[from].smp.zones.empty()) return;
    ch[to].smp = ch[from].smp;
    samp_rt[to] = samp_rt[from];
    if (move) { ch[from].smp = SampleCfg{};  samp_rt[from].clear(); }
    apply_sample(to);
    apply_sample(from);
}
void Synth::remove_sample_zone(int c, int i) {
    SampleCfg& k = ch[c].smp;
    if (i < 0 || i >= (int)k.zones.size()) return;
    k.zones.erase(k.zones.begin() + i);
    if ((int)samp_rt[c].size() > i) samp_rt[c].erase(samp_rt[c].begin() + i);
    if (k.zones.empty()) k.on = false;
    else spread_sample_zones(c);
    apply_sample(c);
}

void Synth::apply_channels_locked() {
    for (int c = 0; c < NUM_CHANNELS; ++c) {
        sf_channel_set_presetindex(g_sf[c], c, ch[c].preset);
        sf_channel_set_oneshot(g_sf[c], c, ch[c].oneshot);
        g_ch_vol[c] = ch[c].volume;
        g_ch_expr[c] = ch[c].expression;  g_ch_breath[c] = ch[c].breath;  g_ch_porta[c] = ch[c].porta;  g_ch_porta_legato[c] = ch[c].portalegato;  g_ch_portatime[c] = ch[c].portatime;
        for (int i = 0; i < NUM_CUSTOM; ++i) { g_ch_custom_target[c][i] = ch[c].custom_target[i];  g_ch_custom_wide[c][i] = ch[c].custom_wide[i]; }
        for (int k = 0; k < 4; ++k) { g_ch_send_mul[c][k] = 1.0f;  g_ch_send_lvl[c][k] = -1.0f; }
        g_ch_gain[c] = gain_from_db(ch[c].gain_db);
        audio_apply_volume(c);
        apply_pan_locked(c);
        sf_channel_set_tuning(g_sf[c], c, ch[c].tune / 100.0f);       // TSF counts tuning in semitones
        sf_channel_set_pitchrange(g_sf[c], c, (float)ch[c].bend_range);
        g_ch_mod[c]  = ch[c].mod;
        for (int k = 0; k < 4; ++k) g_ch_snd[c][k] = ch[c].snd[k];
        g_ch_snd[c][SND_PRESSURE] = 0.0f;
        g_ch_sfsend[c] = ch[c].sfsend;
        g_ch_muted[c] = ch[c].muted;
        g_ch_solo[c]  = ch[c].solo;
        g_play_sustain[c] = false;                                     // the song's own sustain starts again from its first event
        apply_sustain_locked(c);
        g_ch_bend[c] = 0.0f;                                           // load, new project and panic all let the pitch wheel go
        update_transpose(c);
    }
}

// Drum kits have a sound on every key: moving the keys would play other drums, so they never transpose.
void Synth::update_transpose(int c) {
    g_ch_transpose[c] = is_drum_channel(c) ? 0 : std::clamp(ch[c].transpose, -24, 24);
    g_ch_pitchfx[c]   = !is_drum_channel(c);                       // same for pitch bend and modulation
}

int Synth::sound_key(int c, int note) const {
    const int k = note + g_ch_transpose[c].load();
    return (k >= 0 && k <= 127) ? k : -1;
}

void Synth::set_channel_bend(float b) { set_bend(channel, b); }
void Synth::set_bend(int channel, float b) {
    if (channel < 0 || channel >= NUM_CHANNELS) return;
    g_ch_bend[channel] = std::clamp(b, -1.0f, 1.0f);
    if (!recording) return;
    // MIDI pitch wheel value, rounded to steps of 32 (512 steps each way): a pad drag makes a few dozen events, not hundreds
    int v = BEND_CENTER + (int)std::lround(g_ch_bend[channel].load() * 8192.0f);
    v = std::clamp(((v + 16) / 32) * 32, 0, BEND_MAX);
    if (rec_ctl_last[channel][CTL_BEND] == v) return;               // unchanged: no lock needed, only the GUI thread uses this
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_ch_pitchfx[channel].load()) record_ctl_locked(channel, CTL_BEND, v);
}

void Synth::set_channel_mod(float m) { set_mod(channel, m); }
void Synth::set_mod(int channel, float m) {
    if (channel < 0 || channel >= NUM_CHANNELS) return;
    ch[channel].mod = std::clamp(m, 0.0f, 1.0f);
    g_ch_mod[channel] = ch[channel].mod;
    if (!recording) return;
    const int v = (int)std::lround(ch[channel].mod * 127.0f);
    if (rec_ctl_last[channel][CTL_MOD] == v) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_ch_pitchfx[channel].load()) record_ctl_locked(channel, CTL_MOD, v);
}

void Synth::set_sfsend(int c, float x) {
    if (c < 0 || c >= NUM_CHANNELS) return;
    ch[c].sfsend = std::clamp(x, -1.0f, 1.0f);
    g_ch_sfsend[c] = ch[c].sfsend;
}

void Synth::set_snd(int c, int k, float x) {
    if (c < 0 || c >= NUM_CHANNELS || k < 0 || k >= SND_COUNT) return;
    x = k == SND_PRESSURE ? std::clamp(x, 0.0f, 1.0f) : std::clamp(x, -1.0f, 1.0f);
    if (k != SND_PRESSURE) ch[c].snd[k] = x;                      // pressure springs back with the key, it is not a setting of the channel
    g_ch_snd[c][k] = x;
    if (!recording) return;
    const int v = snd_to_value(k, x);
    if (rec_ctl_last[c][CTL_BRIGHT + k] == v) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    record_ctl_locked(c, CTL_BRIGHT + k, v);
}

// While recording, a change of a controller is stored at the current position (with the same latency correction as notes).
void Synth::record_ctl_locked(int c, int type, int value) {
    if (!recording || rec_ctl_last[c][type] == value) return;
    const int64_t tick = frames_to_ticks(record_pos_frames());
    std::vector<CtlEvent>& v = rec_ctl[c][type];
    if (!v.empty() && v.back().tick == tick) v.back().value = value;      // two changes in the same tick: the later one wins
    else v.push_back({ tick, value });
    rec_ctl_last[c][type] = value;
}

// Sustain: while on, a released key keeps ringing until sustain goes off (TSF holds the note-offs back).
void Synth::apply_sustain_locked(int c) {
    g_live_sustain[c] = sustain_active(c);                  // the song's own sustain (g_play_sustain) is combined with it in audio.cpp
    audio_apply_sustain(c);
}

void Synth::pedal(bool down) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (down == pedal_down) return;
    if (down) pedal_ch = channel;
    pedal_down = down;
    apply_sustain_locked(pedal_ch);                // a channel change while it is held does not move the pedal
    record_ctl_locked(pedal_ch, CTL_SUSTAIN, sustain_active(pedal_ch) ? 127 : 0);
}

void Synth::set_channel_sustain(bool on) { set_sustain(channel, on); }
void Synth::set_sustain(int channel, bool on) {
    if (channel < 0 || channel >= NUM_CHANNELS) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    ch[channel].sustain = on;
    apply_sustain_locked(channel);
    record_ctl_locked(channel, CTL_SUSTAIN, sustain_active(channel) ? 127 : 0);
    status = "Channel " + std::to_string(channel + 1) + (on ? ": sustain on" : ": sustain off");
}

void Synth::set_channel_muted(bool m) {
    set_muted(channel, m);
}

void Synth::set_muted(int c, bool m) {
    if (c < 0 || c >= NUM_CHANNELS) return;
    ch[c].muted = m;
    g_ch_muted[c] = m;
    status = "Channel " + std::to_string(c + 1) + (m ? ": muted" : ": unmuted");
}

void Synth::clear_mutes() {
    int n = 0;
    for (int c = 0; c < NUM_CHANNELS; ++c) { if (ch[c].muted) ++n;  ch[c].muted = false;  g_ch_muted[c] = false; }
    status = n ? "All channels unmuted" : "No channel is muted";
}

void Synth::clear_solos() {
    int n = 0;
    for (int c = 0; c < NUM_CHANNELS; ++c) { if (ch[c].solo) ++n;  ch[c].solo = false;  g_ch_solo[c] = false; }
    for (int a = 0; a < arec::CHANNELS; ++a) { if (arec::g_chan[a].solo) ++n;  arec::set_solo(a, false); }
    if (g_pad_solo.load()) { ++n;  g_pad_solo = false; }
    status = n ? "All solos off" : "No channel is soloed";
}

void Synth::set_solo(int c, bool on) {
    if (c < 0 || c >= NUM_CHANNELS) return;
    ch[c].solo = on;
    g_ch_solo[c] = on;
    status = "Channel " + std::to_string(c + 1) + (on ? ": solo" : ": solo off");
}

void Synth::set_channel_bend_range(int semitones) { set_bend_range(channel, semitones); }
void Synth::set_bend_range(int channel, int semitones) {
    if (channel < 0 || channel >= NUM_CHANNELS) return;
    ch[channel].bend_range = std::clamp(semitones, 1, 12);
    std::lock_guard<std::mutex> lock(g_mutex);
    sf_channel_set_pitchrange(g_sf[channel], channel, (float)ch[channel].bend_range);
}

void Synth::set_channel_tune(int cents) { set_tune(channel, cents); }
void Synth::set_tune(int channel, int cents) {
    if (channel < 0 || channel >= NUM_CHANNELS) return;
    ch[channel].tune = std::clamp(cents, -100, 100);
    std::lock_guard<std::mutex> lock(g_mutex);
    sf_channel_set_tuning(g_sf[channel], channel, ch[channel].tune / 100.0f);
}

void Synth::set_channel_transpose(int semitones) { set_transpose(channel, semitones); }
void Synth::set_transpose(int channel, int semitones) {
    if (channel < 0 || channel >= NUM_CHANNELS) return;
    ch[channel].transpose = std::clamp(semitones, -24, 24);
    update_transpose(channel);                    // notes already sounding keep their pitch; new ones use the new value
}

void Synth::set_channel_volume(float v) { set_volume(channel, v); }
void Synth::set_channel_pan(float p)    { set_pan(channel, p); }

void Synth::set_volume(int c, float v) {
    if (c < 0 || c >= NUM_CHANNELS) return;
    ch[c].volume = std::clamp(v, 0.0f, 1.0f);
    std::lock_guard<std::mutex> lock(g_mutex);
    g_ch_vol[c] = ch[c].volume;
    audio_apply_volume(c);
    record_ctl_locked(c, CTL_VOLUME, vol_to_value(ch[c].volume));
}

void Synth::set_gain_db(int c, float db) {
    if (c < 0 || c >= NUM_CHANNELS) return;
    ch[c].gain_db = std::clamp(db, GAIN_DB_MIN, GAIN_DB_MAX);
    std::lock_guard<std::mutex> lock(g_mutex);
    g_ch_gain[c] = gain_from_db(ch[c].gain_db);
    audio_apply_volume(c);
}

void Synth::set_expression(int c, float e) {
    if (c < 0 || c >= NUM_CHANNELS) return;
    ch[c].expression = std::clamp(e, 0.0f, 1.0f);
    std::lock_guard<std::mutex> lock(g_mutex);
    g_ch_expr[c] = ch[c].expression;
    audio_apply_volume(c);
    record_ctl_locked(c, CTL_EXPRESSION, vol_to_value(ch[c].expression));      // recorded like the volume
}

void Synth::set_oneshot(int c, bool on) {
    if (c < 0 || c >= NUM_CHANNELS) return;
    ch[c].oneshot = on;
    std::lock_guard<std::mutex> lock(g_mutex);
    sf_channel_set_oneshot(g_sf[c], c, on);
}
void Synth::set_breath_bright(int c, float a) {
    if (c < 0 || c >= NUM_CHANNELS) return;
    ch[c].breath_bright = std::clamp(a, 0.0f, 1.0f);
    g_ch_breath_bright[c] = ch[c].breath_bright;
}

void Synth::set_breath(int c, float b) {
    if (c < 0 || c >= NUM_CHANNELS) return;
    ch[c].breath = std::clamp(b, 0.0f, 1.0f);
    std::lock_guard<std::mutex> lock(g_mutex);
    g_ch_breath[c] = ch[c].breath;
    audio_apply_volume(c);
    record_ctl_locked(c, CTL_BREATH, vol_to_value(ch[c].breath));
}

void Synth::set_porta(int c, bool on) {
    if (c < 0 || c >= NUM_CHANNELS) return;
    ch[c].porta = on;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_ch_porta[c] = on;
    record_ctl_locked(c, CTL_PORTA, on ? 127 : 0);
}

void Synth::set_portalegato(int c, bool on) {
    if (c < 0 || c >= NUM_CHANNELS) return;
    ch[c].portalegato = on;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_ch_porta_legato[c] = on;
    record_ctl_locked(c, CTL_LEGATO, on ? 127 : 0);                         // recorded like the Porta switch
}
// A target of a custom lane goes back to what the channel's own knob says (the lane let go, or the song stopped / jumped).
void Synth::restore_custom_target_locked(int c, int t) {
    if (custom_is_send(t)) g_ch_send_mul[c][t - CT_SEND1] = 1.0f;
    else if (custom_is_lvl(t)) g_ch_send_lvl[c][t - CT_LVL1] = -1.0f;
    else if (custom_is_ret(t)) g_ret_trim[t - CT_RET1] = 1.0f;
    else if (t == CT_PADS) g_pad_trim = 1.0f;
    else if (t == CT_MASTER) g_master_trim = 1.0f;
    else if (t >= CT_SND0 && t < CT_SFSEND) g_ch_snd[c][t - CT_SND0] = ch[c].snd[t - CT_SND0];
    else if (t == CT_SFSEND) g_ch_sfsend[c] = ch[c].sfsend;
    else if (t == CT_GAIN)  { g_ch_gain[c] = gain_from_db(ch[c].gain_db);  audio_apply_volume(c); }
    else if (t == CT_TUNE)  sf_channel_set_tuning(g_sf[c], c, ch[c].tune / 100.0f);
}
void Synth::set_custom_assign(int c, int i, int cc, int target) {
    if (c < 0 || c >= NUM_CHANNELS || i < 0 || i >= NUM_CUSTOM) return;
    cc = std::clamp(cc, -1, 127);  target = std::clamp(target, 0, (int)CT_COUNT - 1);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (target != ch[c].custom_target[i] && ch[c].custom_target[i] != CT_NONE) restore_custom_target_locked(c, ch[c].custom_target[i]);   // the old target is as its knob says again
    ch[c].custom_cc[i] = cc;  ch[c].custom_target[i] = target;
    g_ch_custom_target[c][i] = target;
    if (ch[c].custom_wide[i] && !custom_wide_ok(cc)) { ch[c].custom_wide[i] = false;  g_ch_custom_wide[c][i] = false; }      // a lane whose CC has no LSB is not 14 bit any more
}
bool Synth::set_custom_wide(int c, int i, bool wide) {
    if (c < 0 || c >= NUM_CHANNELS || i < 0 || i >= NUM_CUSTOM) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (ch[c].custom_wide[i] == wide) return true;
    if (wide && !custom_wide_ok(ch[c].custom_cc[i])) return false;
    if (!tracks[c].ctl[CTL_CUSTOM0 + i].empty()) return false;      // the recorded values would change their meaning
    ch[c].custom_wide[i] = wide;  g_ch_custom_wide[c][i] = wide;
    return true;
}
void Synth::set_custom(int c, int i, int value) {
    if (c < 0 || c >= NUM_CHANNELS || i < 0 || i >= NUM_CUSTOM) return;
    value = std::clamp(value, 0, custom_vmax(ch[c].custom_wide[i]));
    std::lock_guard<std::mutex> lock(g_mutex);
    apply_controller_locked(c, CTL_CUSTOM0 + i, value);
    record_ctl_locked(c, CTL_CUSTOM0 + i, value);
}
int Synth::custom_lane_of_cc(int c, int cc) const {
    if (c < 0 || c >= NUM_CHANNELS) return -1;
    for (int i = 0; i < NUM_CUSTOM; ++i) if (ch[c].custom_cc[i] == cc && cc >= 0) return i;
    return -1;
}
void Synth::set_portatime(int c, int v) {
    if (c < 0 || c >= NUM_CHANNELS) return;
    ch[c].portatime = std::clamp(v, 0, 127);
    std::lock_guard<std::mutex> lock(g_mutex);
    g_ch_portatime[c] = ch[c].portatime;  g_ch_portafine[c] = 0;
    record_ctl_locked(c, CTL_PORTATIME, ch[c].portatime);
}

void Synth::set_pan(int c, float p) {
    if (c < 0 || c >= NUM_CHANNELS) return;
    ch[c].pan = std::clamp(p, -1.0f, 1.0f);
    std::lock_guard<std::mutex> lock(g_mutex);
    apply_pan_locked(c);
    record_ctl_locked(c, CTL_PAN, pan_to_value(ch[c].pan));
}

void Synth::set_mono(bool m) { set_mono(channel, m); }
void Synth::set_mono(int channel, bool m) {
    if (channel < 0 || channel >= NUM_CHANNELS) return;
    g_ch_mono[channel] = m;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        apply_pan_locked(channel);                          // mono forces the centre pan for this channel
    }
    status = "Channel " + std::to_string(channel + 1) + (m ? ": Mono" : ": Stereo");
}

void Synth::select_channel(int c) {
    if (c < 0 || c >= NUM_CHANNELS || c == channel) return;
    channel = c;                               // no all_notes_off(): held notes keep their own channel
    refresh_preset_name();
    status = "Channel " + std::to_string(c + 1) + ": " + preset_name;
}

// ---------------------------------------------------------------- instruments and soundfonts

// Call right after switch_soundfont() succeeded (also for the first load at startup).
// Every channel goes back to the new font's default instrument; volume, pan and velocity are kept.
// Caller holds g_mutex. Every channel's instrument in the new font: a wished one where the font has it, else the default (GM piano).
void Synth::font_swapped_locked() {
    int def = sf_get_presetindex(g_sf[0], 0, 0);       // GM piano, if the font has one
    if (def < 0) def = 0;
    preset_count = sf_get_presetcount(g_sf[0]);        // differs per font
    for (auto& c : ch) {                                // a channel with a wished instrument gets it where the new font has it
        const int idx = resolve_instrument(c.want_bank, c.want_prog);
        c.preset = idx >= 0 ? idx : def;
    }
    apply_channels_locked();
}

// presets_done: font_swapped_locked() already ran inside the swap (select_soundfont); the first load at startup does it here.
void Synth::on_font_loaded(bool presets_done) {
    if (!presets_done) {
        std::lock_guard<std::mutex> lock(g_mutex);
        font_swapped_locked();
    }
    scan_missing_instruments();
    key_cache.clear();
    refresh_preset_name();                           // both take the lock themselves
    rebuild_preset_names();
    for (int c = 0; c < NUM_CHANNELS; ++c) update_transpose(c);   // drum or not is known only now
}

// The preset of the loaded soundfont for a wanted (bank, program). A bank the font lacks falls back to the same program in bank 0 (plain General
// MIDI); a drum kit it lacks to kit 0, then any kit. `exact` tells whether (bank, program) itself was there. Needs no lock: the preset table only
// changes when a soundfont is loaded, and that happens on the GUI thread.
int Synth::resolve_instrument(int bank, int prog, bool* exact) const {
    if (exact) *exact = false;
    if (bank < 0 || prog < 0) return -1;
    int idx = sf_get_presetindex(g_sf[0], bank, prog);
    if (idx >= 0) { if (exact) *exact = true;  return idx; }
    if (bank == 128) {
        idx = sf_get_presetindex(g_sf[0], 128, 0);
        for (int p = 0; p < 128 && idx < 0; ++p) idx = sf_get_presetindex(g_sf[0], 128, p);
        return idx;
    }
    if (bank != 0) idx = sf_get_presetindex(g_sf[0], 0, prog);
    return idx;
}

void Synth::remember_instrument(int c) {
    const int p = ch[c].preset;
    if (p >= 0 && p < (int)preset_bank.size() && p < (int)preset_prog.size() && preset_prog[p] >= 0) {
        ch[c].want_bank = preset_bank[p];
        ch[c].want_prog = preset_prog[p];
    } else {
        ch[c].want_bank = ch[c].want_prog = -1;
    }
}

void Synth::scan_missing_instruments() {
    font_missing.clear();
    for (int c = 0; c < NUM_CHANNELS; ++c) {
        if (ch[c].want_bank < 0 || ch[c].want_prog < 0) continue;
        bool exact = false;
        const int idx = resolve_instrument(ch[c].want_bank, ch[c].want_prog, &exact);
        if (!exact) font_missing.push_back({ c, ch[c].want_bank, ch[c].want_prog, idx >= 0 });
    }
}

// Cached so the UI never calls into TSF every frame.
void Synth::rebuild_preset_names() {
    // The bank of every preset, from one scan of the bank/program table (the list itself is in plain file order).
    // Drum kits live in bank 128 and have ordinary names (Standard, Room, Power ...), so they get a tag to be found by.
    std::vector<int> bank(std::max(preset_count, 0), 0);
    std::vector<int> prog(bank.size(), -1);
    {
        std::vector<char> seen(bank.size(), 0);
        int left = (int)bank.size();
        for (int b = 0; b <= 128 && left > 0; ++b)
            for (int p = 0; p < 128 && left > 0; ++p) {
                const int i = sf_get_presetindex(g_sf[0], b, p);
                if (i >= 0 && i < (int)bank.size() && !seen[i]) { seen[i] = 1;  bank[i] = b;  prog[i] = p;  --left; }
            }
    }
    preset_bank = bank;
    preset_prog = prog;
    std::lock_guard<std::mutex> lock(g_mutex);
    preset_names.clear();
    for (int i = 0; i < preset_count; ++i) {
        const char* n = sf_get_presetname(g_sf[0], i);
        char buf[200];
        if      (bank[i] == 128) std::snprintf(buf, sizeof(buf), "%03d  [Drum kit] %s", i, n ? n : "?");
        else if (bank[i] > 0)    std::snprintf(buf, sizeof(buf), "%03d  %s  (bank %d)", i, n ? n : "?", bank[i]);
        else                     std::snprintf(buf, sizeof(buf), "%03d  %s", i, n ? n : "?");
        preset_names.push_back(buf);
    }
}

// General MIDI percussion names for keys 35..81 (short forms, to fit a narrow column)
static const char* gm_drum_name(int n) {
    static const char* NAMES[] = {
        "Kick 2", "Kick", "Side Stick", "Snare", "Clap", "Snare 2", "Floor Tom L", "Hat Closed", "Floor Tom H", "Hat Pedal",
        "Tom Low", "Hat Open", "Tom Low-Mid", "Tom Hi-Mid", "Crash 1", "Tom High", "Ride 1", "China", "Ride Bell", "Tambourine",
        "Splash", "Cowbell", "Crash 2", "Vibraslap", "Ride 2", "Bongo Hi", "Bongo Lo", "Conga Mute", "Conga Hi", "Conga Lo",
        "Timbale Hi", "Timbale Lo", "Agogo Hi", "Agogo Lo", "Cabasa", "Maracas", "Whistle Short", "Whistle Long", "Guiro Short",
        "Guiro Long", "Claves", "Wood Block Hi", "Wood Block Lo", "Cuica Mute", "Cuica Open", "Triangle Mute", "Triangle Open" };
    return (n >= 35 && n <= 81) ? NAMES[n - 35] : nullptr;
}

const Synth::KeyInfo& Synth::key_info(int preset) {
    auto it = key_cache.find(preset);
    if (it != key_cache.end()) return it->second;
    PresetKeys pk;
    preset_keys(preset, pk);
    KeyInfo ki;
    int unnamed = 0;
    for (int k = 0; k < 128; ++k) {
        if (!pk.avail[k]) continue;
        ki.any = true;  ki.avail[k] = true;  ++ki.count;
        ki.lo = std::min(ki.lo, k);  ki.hi = std::max(ki.hi, k);
        const bool junk = pk.name[k][0] == 0;                             // no name in the file
        const char* gm = gm_drum_name(k);
        if (!junk)      ki.label[k] = pk.name[k];
        else if (gm)    ki.label[k] = gm;
        else            ki.label[k] = "Note " + std::to_string(++unnamed);
    }
    return key_cache.emplace(preset, std::move(ki)).first->second;
}

void Synth::refresh_preset_name() {
    std::lock_guard<std::mutex> lock(g_mutex);
    const char* n = sf_get_presetname(g_sf[0], cur().preset);
    preset_name = n ? n : "?";
}

void Synth::select_preset(int index) {
    if (index < 0 || index >= preset_count || index == cur().preset) return;
    channel_notes_off(channel);
    cur().preset = index;
    remember_instrument(channel);                    // the player chose it: that is the instrument this channel is meant to have
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        sf_channel_set_presetindex(g_sf[channel], channel, index);
    }
    scan_missing_instruments();
    update_transpose(channel);
    refresh_preset_name();
    status = "Instrument " + std::to_string(index) + ": " + preset_name;
}

void Synth::change_preset(int delta) {
    select_preset((cur().preset + delta + preset_count) % preset_count);
}

void Synth::change_soundfont(int delta) {
    int n = (int)fonts.size();
    if (font_index < 0 ? n < 1 : n < 2) return;

    int next = (font_index < 0) ? (delta > 0 ? 0 : n - 1)
                                : (font_index + delta + n) % n;
    request_soundfont(next);
}

// ---- the preset list of a .sf2 file: RIFF "sfbk" > LIST "pdta" > "phdr" (38 bytes per preset: name[20], program, bank, ...; the last record is a terminator)
bool sf2_preset_table(const fs::path& file, std::vector<Sf2Preset>& out) {
    out.clear();
    std::ifstream f(file, std::ios::binary);
    if (!f) return false;
    auto u32 = [&](uint32_t& v) { unsigned char b[4]; f.read((char*)b, 4); if (!f) return false; v = b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t)b[3] << 24); return true; };
    char id[4];  uint32_t size = 0;
    if (!f.read(id, 4) || std::memcmp(id, "RIFF", 4) || !u32(size) || !f.read(id, 4) || std::memcmp(id, "sfbk", 4)) return false;
    while (f.read(id, 4) && u32(size)) {
        if (std::memcmp(id, "LIST", 4) != 0 || size < 4) { f.seekg((std::streamoff)size + (size & 1), std::ios::cur);  continue; }
        char type[4];
        if (!f.read(type, 4)) return false;
        if (std::memcmp(type, "pdta", 4) != 0) { f.seekg((std::streamoff)(size - 4) + (size & 1), std::ios::cur);  continue; }
        uint32_t left = size - 4;
        while (left >= 8) {
            char cid[4];  uint32_t csz = 0;
            if (!f.read(cid, 4) || !u32(csz)) return false;
            left -= 8;
            if (std::memcmp(cid, "phdr", 4) == 0) {
                const uint32_t n = csz / 38;
                for (uint32_t i = 0; i < n; ++i) {
                    unsigned char rec[38];
                    if (!f.read((char*)rec, 38)) return false;
                    if (i + 1 == n) break;                                      // the terminator record
                    Sf2Preset p;
                    p.name.assign((const char*)rec, strnlen((const char*)rec, 20));
                    p.prog = rec[20] | (rec[21] << 8);
                    p.bank = rec[22] | (rec[23] << 8);
                    out.push_back(std::move(p));
                }
                return !out.empty();
            }
            const uint32_t skip = csz + (csz & 1);
            if (skip > left) return false;
            f.seekg((std::streamoff)skip, std::ios::cur);
            left -= skip;
        }
        return false;
    }
    return false;
}

std::vector<Synth::InstrMiss> Synth::missing_in_font(const fs::path& file) {
    std::vector<InstrMiss> miss;
    std::vector<Sf2Preset> tab;
    if (!sf2_preset_table(file, tab)) return miss;                              // not readable here: load it and see
    auto find = [&](int bank, int prog) -> const Sf2Preset* {
        for (const Sf2Preset& p : tab) if (p.bank == bank && p.prog == prog) return &p;
        return nullptr;
    };
    for (int c = 0; c < NUM_CHANNELS; ++c) {
        const int b = ch[c].want_bank, pr = ch[c].want_prog;
        if (b < 0 || pr < 0 || find(b, pr)) continue;
        InstrMiss m{ c, b, pr, false };
        const Sf2Preset* to = nullptr;
        if (b == 128) {                                                         // the same rule as resolve_instrument(): kit 0, else any kit
            to = find(128, 0);
            for (size_t i = 0; i < tab.size() && !to; ++i) if (tab[i].bank == 128) to = &tab[i];
        } else if (b != 0) {
            to = find(0, pr);
        }
        if (to) { m.substituted = true;  m.to_bank = to->bank;  m.to_prog = to->prog;  m.to_name = to->name; }
        else if (const Sf2Preset* d = find(0, 0)) { m.to_bank = 0;  m.to_prog = 0;  m.to_name = d->name; }
        else if (!tab.empty())                    { m.to_bank = tab[0].bank;  m.to_prog = tab[0].prog;  m.to_name = tab[0].name; }
        bool exact = false;                                                     // its name, from the font that has it now
        const int idx = resolve_instrument(b, pr, &exact);
        if (exact) { const char* n = sf_get_presetname(g_sf[0], idx);  if (n) m.want_name = n; }
        miss.push_back(std::move(m));
    }
    return miss;
}

void Synth::request_soundfont(int next, bool confirmed) {
    if (next < 0 || next >= (int)fonts.size() || next == font_index) return;
    if (font_ask >= 0) return;                                                  // the box is open: answer it first
    if (!confirmed) {
        std::vector<InstrMiss> miss = missing_in_font(fonts[next]);
        if (!miss.empty()) { font_ask = next;  font_ask_list = std::move(miss);  return; }
    }
    pending_font = next;
    pending_font_shown = false;
    pending_project.clear();
}

// Load fonts[next] (used by Up/Down and the GUI dropdown)
void Synth::select_soundfont(int next) {
    if (next < 0 || next >= (int)fonts.size() || next == font_index) return;

    all_notes_off();
    if (switch_soundfont(fonts[next].string(), [this] { font_swapped_locked(); })) {   // the instruments are set inside the swap
        font_index = next;
        on_font_loaded(true);
        status = "Loaded " + fonts[next].filename().string();
        if (!font_missing.empty())
            status += " - " + std::to_string(font_missing.size()) + " channel" + (font_missing.size() > 1 ? "s have" : " has") +
                      " an instrument this soundfont lacks (the nearest or the default sounds; the wish is kept)";
    } else {
        status = "Failed to load " + fonts[next].filename().string() + ", keeping current soundfont";
    }
}

// ---------------------------------------------------------------- notes

// Caller holds g_mutex. Where a key press belongs on the timeline: the clock now, minus the output latency.
// What you hear (and so what you play along to) is that much later than the clock.
static int64_t record_pos_frames() {
    int64_t now = song_pos_now_locked();
    const int64_t lat = (int64_t)g_latency_ms.load() * g_sample_rate / 1000;
    if (g_loop_on.load() && g_transport_running.load()) {              // inside a loop the clock wraps: keep the position inside it
        const int64_t S = g_loop_start_f.load(), E = g_loop_end_f.load();
        if (E > S) {
            if (now >= E && g_song_pos.load() < E) now = E - 1;       // the audio thread has not jumped yet
            if (now >= S && now < E && now - lat < S) return std::max<int64_t>(0, now - lat + (E - S));   // just after a jump: it belongs to the end of the loop
        }
    }
    return std::max<int64_t>(0, now - lat);
}

// Start MIDI note `note` (0-127), remembered under `id` so the matching release stops the same note
void Synth::start_note(int id, int note, int vel, int ch_to) {
    if (note < 0 || note > 127) return;
    const int channel = ch_to >= 0 && ch_to < NUM_CHANNELS ? ch_to : this->channel;   // -1: the selected channel
    int v = std::clamp(vel > 0 ? vel : ch[channel].velocity, 1, 127);          // -1 means "use the slider"
    if (soft_down) v = std::max(1, (int)std::lround(v * 0.75f));               // the soft pedal (CC 67)
    std::lock_guard<std::mutex> lock(g_mutex);

    auto old = held.find(id);                                     // same id still holding a note? release it first
    if (old != held.end()) {
        if (old->second.key >= 0) sf_channel_note_off(g_sf[old->second.channel], old->second.channel, old->second.key);
        close_note(old->second);
    }

    int rec_index = -1;
    if (recording) {
        tracks[channel].notes.push_back(NoteEvent{ frames_to_ticks(record_pos_frames()), -1, note, v });
        rec_index = (int)tracks[channel].notes.size() - 1;
    }
    const int key = sound_key(channel, note);                     // what you hear: the played note plus the channel's transpose
    held[id] = Held{note, channel, rec_index, key};

    last_velocity = v;
    tempo_detect::note_played();                                        // live tempo: stopped, playing and recording (only the notes played by hand count)
    if (key >= 0) sf_channel_note_on(g_sf[channel], channel, key, v);
}

// Computer keyboard: semitone 0-16 above the current octave's C
void Synth::note_on(int scancode, int semitone, int vel) {
    start_note(scancode, base_note + octave_shift * 12 + semitone, vel);
}

void Synth::note_off(int scancode) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto h = held.find(scancode);
    if (h == held.end()) return;               // release the same note we started
    const std::pair<int, int> ck(h->second.channel, h->second.key);
    const bool kept = sostenuto_down && std::find(sost_keys.begin(), sost_keys.end(), ck) != sost_keys.end();      // the sostenuto pedal keeps this key sounding
    if (h->second.key >= 0 && !kept) sf_channel_note_off(g_sf[h->second.channel], h->second.channel, h->second.key);
    close_note(h->second);
    held.erase(h);
}
// Sostenuto (CC 66): when it goes down, the keys held at that moment on the selected channel are remembered; their release is held back until it goes up.
void Synth::set_sostenuto(bool down) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (down == sostenuto_down) return;
    if (down) {
        sost_keys.clear();
        for (const auto& kv : held) if (kv.second.channel == channel && kv.second.key >= 0) sost_keys.emplace_back(kv.second.channel, kv.second.key);
    } else {
        for (const auto& k : sost_keys) {
            bool still = false;                                                    // a key still pressed keeps its note: its own release ends it
            for (const auto& kv : held) if (kv.second.channel == k.first && kv.second.key == k.second) { still = true; break; }
            if (!still) sf_channel_note_off(g_sf[k.first], k.first, k.second);
        }
        sost_keys.clear();
    }
    sostenuto_down = down;
}

// The window lost the keyboard focus, so the key-up events will never arrive for the keys that are down. Let go of every
// note the player is holding (computer keyboard, mouse piano, piano-roll preview) and close the notes being recorded.
// Notes that the transport plays (playback, the metronome) have their own end and keep going.
void Synth::release_held_notes() {
    for (bool& d : pad_down) d = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (auto& kv : held) {
            if (kv.second.key >= 0) sf_channel_note_off(g_sf[kv.second.channel], kv.second.channel, kv.second.key);
            close_note(kv.second);
        }
        held.clear();
    }
    audition_off();                                  // takes the lock itself
    pedal(false);                                    // so does this: the key-up of Space will never arrive either
}

void Synth::all_notes_off() {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (int c = 0; c < NUM_CHANNELS; ++c) sf_note_off_all(g_sf[c]);
    for (auto& kv : held) close_note(kv.second);
    held.clear();
    clear_play_marks();
}

void Synth::channel_notes_off(int c) {
    std::lock_guard<std::mutex> lock(g_mutex);
    sf_channel_note_off_all(g_sf[c], c);
    for (auto it = held.begin(); it != held.end(); ) {
        if (it->second.channel == c) { close_note(it->second); it = held.erase(it); }
        else ++it;
    }
}

// Hard stop: unlike all_notes_off(), long release tails don't keep ringing
void Synth::panic() {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (int c = 0; c < NUM_CHANNELS; ++c) sf_channel_sounds_off_all(g_sf[c], c);   // every voice ends at once (10 ms fade), the channels stay
        pedal_down = false;                    // the Space pedal lets go too (the button's latch stays, you can see it)
        apply_channels_locked();               // puts every channel's settings back (pedal, bend and modulation let go)
        for (auto& kv : held) close_note(kv.second);
        held.clear();
        clear_play_marks();
    }
    audio_sample_stop_all();
    status = "Panic: all sound stopped";
}


// ---------------------------------------------------------------- performance pads

int Synth::pad_channel_now() const {
    if (pads.channel >= 0 && pads.channel < NUM_CHANNELS) return pads.channel;
    if (pads.channel == -2) return channel;
    for (int c = 0; c < NUM_CHANNELS; ++c) if (is_drum_channel(c)) return c;
    return 9;                                                                         // General MIDI channel 10
}

void Synth::pad_press(int idx, bool down) {
    if (idx < 0 || idx >= PAD_COUNT) return;
    const int id = PAD_ID_BASE + idx;
    if (!down) {
        pad_down[idx] = false;
        note_off(id);                                                                 // does nothing when no note is held under this id
        if (pad_sample_slot[idx] >= 0) {
            const int slot = pad_sample_slot[idx];
            const Pad& rp = pads.pad[slot / PAD_COUNT][slot % PAD_COUNT];
            audio_sample_release(slot);  pad_sample_slot[idx] = -1;                   // a Hold sample stops
            if (recording && rp.type == PAD_SAMPLE && rp.mode == PSM_HOLD) record_pad_hit(slot, false, rp.mode, rp.gain, g_song_pos.load());
        }
        return;
    }
    const Pad p = pads.pad[pads.bank][idx];
    pad_down[idx] = true;
    if (p.type == PAD_NOTE) {
        const int c = pad_channel_now();
        start_note(id, p.value, ch[c].velocity, c);
    } else if (p.type == PAD_ACTION) {
        run_action(p.value);
    } else if (p.type == PAD_SAMPLE) {
        const int slot = pads.bank * PAD_COUNT + idx;
        audio_sample_ensure(slot, p.path);                                            // (does nothing when it is loaded already)
        audio_sample_set_sends(slot, p.send_rev, p.send_cho, p.send_x[0], p.send_x[1]);
        bool started = false;
        const int64_t at = audio_sample_press(slot, p.mode, p.sync, p.gain, &started);
        pad_sample_slot[idx] = slot;
        if (recording && at >= 0) {                                                   // the Pads channel: a loop pressed again is a stop
            if (p.mode == PSM_LOOP) record_pad_hit(slot, started, p.mode, p.gain, at);
            else                    record_pad_hit(slot, true, p.mode, p.gain, at);
        }
    }
}

void Synth::pad_next_bank() {
    pads.bank = (pads.bank + 1) % PAD_BANKS;
    status = std::string("Pad bank ") + (char)('A' + pads.bank);
}

void Synth::run_action(int action) {
    const bool running = g_transport_running.load();
    switch (action) {
        case PA_PLAY:      toggle_play();                       break;
        case PA_STOP:      stop_button();                       break;
        case PA_RECORD:    if (recording) stop_transport(); else start_recording();   break;
        case PA_METRONOME: g_metronome = !g_metronome.load();  status = g_metronome.load() ? "Metronome on" : "Metronome off";  break;
        case PA_MARK_LOOP: mark_loop();                         break;
        case PA_LOOP_ON:   set_loop_on(!loop_on);               break;
        case PA_UNDO:      if (!running && !undo_stack.empty()) undo();  break;      // like the Undo button: only while stopped
        case PA_MUTE:      toggle_mute();                       break;
        case PA_PANIC:     panic();                             break;
        default: break;
    }
}

// Mark loop: the first press marks the start at the nearest snap step of the playhead (the Ruler snap: a beat gives 4.1.400 -> 4.1), the second marks the end and
// starts the loop, a third press (or a right-click on the ruler) clears it.
void Synth::mark_loop() {
    auto nearest = [&]() { return g_tsmap.snap_round(frames_to_ticks(g_song_pos.load()), ruler_snap_ticks()); };   // the Ruler snap (Channels tab)
    auto name = [&](int64_t t) { return ts_pos_name(t); };
    if (has_loop()) {
        loop_start = loop_end = 0;  loop_on = false;  loop_follow = false;  loop_mark_start = -1;  sync_loop();
        status = "Loop cleared";
    } else if (loop_mark_start < 0) {
        loop_mark_start = nearest();
        status = "Loop start marked at " + name(loop_mark_start) + ": mark the end at the end of the loop";
    } else {
        const int64_t e = nearest();
        if (e == loop_mark_start) { status = "Move the playhead to the end of the loop first"; return; }
        set_loop(std::min(loop_mark_start, e), std::max(loop_mark_start, e), true);       // also resets the pending mark
    }
}

// ---------------------------------------------------------------- global

void Synth::change_octave(int delta) {
    int next = std::clamp(octave_shift + delta, -5, 5);
    if (next == octave_shift) return;
    octave_shift = next;
    piano_recenter = 3;
    status = "Octave " + std::to_string(octave_shift);
}

void Synth::apply_volume() {
    master_db = std::clamp(master_db, MASTER_DB_MIN, MASTER_DB_MAX);
    const float gain = master_db <= MASTER_DB_MIN ? 0.0f : std::pow(10.0f, master_db / 20.0f);   // the bottom of the slider is silence
    audio_set_master_volume(muted ? 0.0f : gain);
}

void Synth::change_master_db(int steps) {
    master_db = std::round(master_db) + (float)steps;
    apply_volume();
    status = master_db <= MASTER_DB_MIN ? std::string("Master volume -inf dB")
                                        : "Master volume " + std::to_string((int)std::lround(master_db)) + " dB";
}

void Synth::toggle_mute() {
    muted = !muted;
    apply_volume();
    status = muted ? "Muted" : "Unmuted";
}

// ---------------------------------------------------------------- record/playback
// Caller must hold g_mutex. Called whenever a held note ends, so a recorded note gets its length.
void Synth::close_note(const Held& h) {
    if (h.rec_index < 0) return;
    NoteEvent& n = tracks[h.channel].notes[h.rec_index];
    int64_t end_tick = frames_to_ticks(record_pos_frames());
    if (end_tick < n.start && g_loop_on.load() && g_loop_end_f.load() > g_loop_start_f.load())
        end_tick = loop_end;                                           // released after a loop jump: the note ends at the loop end
    n.length = std::max<int64_t>(1, end_tick - n.start);
    if (is_drum_preset(ch[h.channel].preset)) n.length = std::min<int64_t>(n.length, PPQ / 4);   // a drum hit is one short step, however long the key was held
}

void Synth::start_recording() {
    if (recording) return;
    paused_tick = -1;
    const bool fresh = !g_transport_running.load();        // starting from stopped: playback events for the overdub
    pad_hits_before = pad_hits;                            // for undo; kept only if hits were added
    std::vector<PlayEvent> ev;
    if (fresh) ev = build_events();                        // before the lock, like start_playback
    for (int c = 0; c < NUM_CHANNELS; ++c) {
        rec_before[c] = tracks[c].notes;                   // for undo; kept only if the channel changes
        for (int t = 0; t < CTL_COUNT; ++t) {              // the same for the controller data
            rec_ctl_before[c].lane[t] = tracks[c].ctl[t];
            rec_ctl[c][t].clear();
            rec_ctl_last[c][t] = -1;
        }
    }
    sync_loop();
    const int64_t start_frame = ticks_to_frames(play_from);
    std::string audio_msg;                                  // the armed audio channels (Rec 1 / Rec 2) start their files together with this recording
    if (arec::any_armed()) audio_msg = arec::begin(fresh ? start_frame : g_song_pos.load(), loop_on);
    std::lock_guard<std::mutex> lock(g_mutex);
    g_late_blocks = 0;  g_stalls = 0;  g_cb_stats_clear = true;
    if (fresh) {
        g_song_pos = start_frame;
        g_events.swap(ev);
        g_next_event = std::lower_bound(g_events.begin(), g_events.end(), start_frame,
                                        [](const PlayEvent& e, int64_t f) { return e.frame < f; }) - g_events.begin();
                                        g_playback_finished = false;
        chase_locked(g_events, g_next_event);              // bend, modulation and sustain as the song has them at this position
    }
    g_transport_running = true;
    recording = true;
    for (int c = 0; c < NUM_CHANNELS; ++c)                 // sustain already down when recording starts: the recording begins with it on
        if (sustain_active(c)) record_ctl_locked(c, CTL_SUSTAIN, 127);
    status = audio_msg.empty() ? "Recording..." : "Recording... (" + audio_msg + ")";
}

void Synth::stop_transport() {
    if (arec::recording()) arec::stop_files();             // the audio files are finished first (a few milliseconds); the takes load in the background
    std::lock_guard<std::mutex> lock(g_mutex);
    const bool was_recording = recording;
    const int64_t stop_tick = frames_to_ticks(record_pos_frames());               // before the clock stops
    for (auto& kv : held) { close_note(kv.second); kv.second.rec_index = -1; }   // keys still down: end their notes now
    if (!g_events.empty()) {                              // playback was active: release what it started
        for (int c = 0; c < NUM_CHANNELS; ++c) sf_note_off_all(g_sf[c]);
        g_events.clear();
        g_next_event = 0;
        held.clear();
    }
    if (was_recording) { merge_ctl_recording(stop_tick);  pad_hits_recording_done(stop_tick); }
    if (!pad_hits.empty()) audio_sample_stop_all_locked();   // what the Pads channel started stops with the transport
    recording = false;
    g_transport_running = false;
    paused_tick = -1;
    clear_play_marks();
    restore_controllers_locked();                         // the song let go of the pitch wheel and the pedal
    g_song_pos = ticks_to_frames(play_from);              // back to the start position
    if (was_recording) {                                  // one undo step per channel that got new notes
        for (int c = 0; c < NUM_CHANNELS; ++c) {
            if (tracks[c].notes.size() != rec_before[c].size()) {
                undo_stack.push_back({ c, std::move(rec_before[c]) });
                redo_stack.clear();
            }
            rec_before[c].clear();
            rec_before[c].shrink_to_fit();
        }
        trim_history();
    }

    size_t total = 0;
    for (auto& t : tracks) {                              // overdubs append out of order, so sort (no open notes left)
        std::sort(t.notes.begin(), t.notes.end(),
                  [](const NoteEvent& a, const NoteEvent& b) { return a.start < b.start; });
        total += t.notes.size();
    }

    status = was_recording ? "Stopped (" + std::to_string(total) + " notes recorded in total)" : "Stopped";
}

// Snapshot of all finished notes as on/off events for the audio thread. It only reads GUI-thread data (the tracks and
// the tempo map), so it needs no lock: for a huge song this takes tens of milliseconds, and the audio thread must not wait.
std::vector<PlayEvent> Synth::build_events() {
    refresh_pad_samples();
    size_t count = 0;
    count += pad_hits.size();
    for (const Track& t : tracks) { count += 2 * t.notes.size(); for (const auto& l : t.ctl) count += l.size(); }
    std::vector<PlayEvent> ev;
    ev.reserve(count);
    for (int c = 0; c < NUM_CHANNELS; ++c)
        for (const NoteEvent& n : tracks[c].notes) {
            if (n.length < 0) continue;
            ev.push_back({ ticks_to_frames(n.start),            c, n.note, n.velocity, true  });
            ev.push_back({ ticks_to_frames(n.start + n.length), c, n.note, n.velocity, false });
        }
    for (int c = 0; c < NUM_CHANNELS; ++c)                 // controller changes: on = false, so at the same frame they come before note-ons
        for (int t = 0; t < CTL_COUNT; ++t)
            for (const CtlEvent& e : tracks[c].ctl[t])
                ev.push_back({ ticks_to_frames(e.tick), c, e.value, 0, false, t });

    for (const PadHit& h : pad_hits)                       // the Pads channel (the samples were loaded by refresh_pad_samples)
        ev.push_back({ ticks_to_frames(h.tick), h.slot, h.mode, (int)std::lround(std::clamp(h.gain, 0.0f, 2.0f) * 1000.0f), h.on, PLAY_PAD });

    if (const int64_t take_end = arec::end_frame(); take_end > 0)       // the song lasts until the last audio take has played
        ev.push_back({ take_end, 0, 0, 0, false, PLAY_END_MARK });

    std::stable_sort(ev.begin(), ev.end(), [](const PlayEvent& a, const PlayEvent& b) {
        return a.frame != b.frame ? a.frame < b.frame : a.on < b.on;      // offs first, so repeated notes retrigger
    });
    return ev;
}

// ---- the Pads channel ----
void Synth::record_pad_hit(int slot, bool on, int mode, float gain, int64_t frame) {
    if (slot < 0 || slot >= smp::SLOTS) return;
    PadHit h;
    h.tick = std::max<int64_t>(0, frames_to_ticks(frame));  h.slot = slot;  h.on = on;  h.mode = mode;  h.gain = gain;
    pad_hits.push_back(h);
}

void Synth::pad_hits_recording_done(int64_t stop_tick) {
    for (int i = 0; i < PAD_COUNT; ++i) {                          // a Hold pad still down: it lets go where the recording ends
        const int slot = pad_sample_slot[i];
        if (slot < 0) continue;
        const Pad& p = pads.pad[slot / PAD_COUNT][slot % PAD_COUNT];
        if (p.type == PAD_SAMPLE && p.mode == PSM_HOLD) { PadHit h;  h.tick = std::max<int64_t>(0, stop_tick);  h.slot = slot;  h.on = false;  h.mode = p.mode;  h.gain = p.gain;  pad_hits.push_back(h); }
    }
    std::stable_sort(pad_hits.begin(), pad_hits.end(), [](const PadHit& a, const PadHit& b) { return a.tick != b.tick ? a.tick < b.tick : a.on < b.on; });
    if (pad_hits.size() != pad_hits_before.size()) {
        pad_undo_stack.push_back(std::move(pad_hits_before));
        pad_redo_stack.clear();
        while (pad_undo_stack.size() > 100) pad_undo_stack.pop_front();
    }
    pad_hits_before.clear();
    pad_hits_before.shrink_to_fit();
}

int Synth::pad_hit_index(int slot, bool on, int64_t tick) const {
    for (size_t i = 0; i < pad_hits.size(); ++i) if (pad_hits[i].slot == slot && pad_hits[i].on == on && pad_hits[i].tick == tick) return (int)i;
    return -1;
}

int64_t Synth::pad_note_end(int slot, int64_t on_tick) const {
    int64_t best = -1;
    for (const PadHit& h : pad_hits) if (h.slot == slot && !h.on && h.tick >= on_tick && (best < 0 || h.tick < best)) best = h.tick;
    return best;
}

void Synth::pad_hits_checkpoint() {
    pad_undo_stack.push_back(pad_hits);  pad_redo_stack.clear();
    while (pad_undo_stack.size() > 100) pad_undo_stack.pop_front();
}

void Synth::pad_note_set(int slot, int64_t on_tick, int64_t off_tick, int64_t new_on, int64_t new_off) {
    if (g_transport_running.load()) return;
    const int i = pad_hit_index(slot, true, on_tick);
    if (i < 0) return;
    const int j = off_tick >= 0 ? pad_hit_index(slot, false, off_tick) : -1;
    new_on = std::max<int64_t>(0, new_on);
    pad_hits[i].tick = new_on;
    if (j >= 0) { if (new_off >= 0) pad_hits[j].tick = std::max(new_off, new_on);  }
    else if (new_off >= 0) { PadHit h = pad_hits[i];  h.on = false;  h.tick = std::max(new_off, new_on);  pad_hits.push_back(h); }
    std::stable_sort(pad_hits.begin(), pad_hits.end(), [](const PadHit& a, const PadHit& b) { return a.tick != b.tick ? a.tick < b.tick : a.on < b.on; });
}

void Synth::delete_pad_note(int slot, int64_t on_tick) {
    if (g_transport_running.load()) return;
    const int i = pad_hit_index(slot, true, on_tick);
    if (i < 0) return;
    const int64_t e = pad_hits[i].mode != PSM_ONE_SHOT ? pad_note_end(slot, on_tick) : -1;
    pad_hits_checkpoint();
    const int i2 = pad_hit_index(slot, true, on_tick);
    pad_hits.erase(pad_hits.begin() + i2);
    if (e >= 0) { const int j = pad_hit_index(slot, false, e);  if (j >= 0) pad_hits.erase(pad_hits.begin() + j); }
    status = "Pad hit deleted";
}

void Synth::clear_pad_hits() {
    if (pad_hits.empty() || g_transport_running.load()) return;
    pad_undo_stack.push_back(pad_hits);  pad_redo_stack.clear();
    while (pad_undo_stack.size() > 100) pad_undo_stack.pop_front();
    pad_hits.clear();
    status = "Pad hits cleared";
}

void Synth::undo_pad_hits() {
    if (pad_undo_stack.empty() || g_transport_running.load()) return;
    pad_redo_stack.push_back(std::move(pad_hits));
    pad_hits = std::move(pad_undo_stack.back());  pad_undo_stack.pop_back();
    status = "Undo: pad hits";
}

void Synth::redo_pad_hits() {
    if (pad_redo_stack.empty() || g_transport_running.load()) return;
    pad_undo_stack.push_back(std::move(pad_hits));
    pad_hits = std::move(pad_redo_stack.back());  pad_redo_stack.pop_back();
    status = "Redo: pad hits";
}

// Loads the samples the hits use (does nothing for the ones that are loaded) and sets their sends, so the audio thread only has to start them.
void Synth::refresh_pad_samples() {
    bool used[smp::SLOTS] = {};
    for (const PadHit& h : pad_hits) if (h.slot >= 0 && h.slot < smp::SLOTS) used[h.slot] = true;
    for (int slot = 0; slot < smp::SLOTS; ++slot) {
        if (!used[slot]) continue;
        const Pad& p = pads.pad[slot / PAD_COUNT][slot % PAD_COUNT];
        if (p.type != PAD_SAMPLE) continue;
        audio_sample_ensure(slot, p.path);
        audio_sample_set_sends(slot, p.send_rev, p.send_cho, p.send_x[0], p.send_x[1]);
    }
}

void Synth::toggle_play() {
    if (recording) status = "Recording: use the Record pad or button to stop";
    else if (g_transport_running.load()) pause_transport();
    else start_playback();
}

void Synth::stop_button() {
    if (g_transport_running.load() || recording) stop_transport();
    else if (paused()) {                                   // paused: Stop goes back to the start position
        std::lock_guard<std::mutex> lock(g_mutex);
        paused_tick = -1;
        g_song_pos = ticks_to_frames(play_from);
        status = "Stopped";
    }
}

// Pause: the same as Stop (sound off, held controllers restored, the clock stopped), but the position is kept and the start position is not touched.
void Synth::pause_transport() {
    if (recording || !g_transport_running.load()) return;
    const int64_t at = frames_to_ticks(g_song_pos.load());
    stop_transport();
    std::lock_guard<std::mutex> lock(g_mutex);
    paused_tick = at;
    g_song_pos = ticks_to_frames(at);
    status = "Paused";
}

void Synth::start_playback() {
    if (g_transport_running.load()) return;
    std::vector<PlayEvent> ev = build_events();            // before the lock; declared first so the old list is freed after it
    if (ev.empty()) { status = "Nothing recorded yet"; return; }
    sync_loop();                                           // the tempo map may have changed since the loop was marked
    const int64_t start_frame = ticks_to_frames(paused() ? paused_tick : play_from);
    const size_t first = std::lower_bound(ev.begin(), ev.end(), start_frame,
                                          [](const PlayEvent& e, int64_t f) { return e.frame < f; }) - ev.begin();
    if (first >= ev.size()) { status = "Nothing to play after the start position"; return; }
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_transport_running.load()) return;
    g_events.swap(ev);                                     // O(1): the audio thread only waits for this
    g_next_event = first;                                  // notes that began before the start position are skipped
    chase_locked(g_events, g_next_event);                  // ... but bend, modulation and sustain are set as the song has them there
    g_playback_finished = false;
    g_song_pos = start_frame;
    paused_tick = -1;
    g_late_blocks = 0;  g_stalls = 0;  g_cb_stats_clear = true;
    g_transport_running = true;
    status = "Playing...";
}

void Synth::poll_transport() {
    if (g_transport_running.load() && !recording && g_playback_finished.load()) {
        stop_transport();
        status = "Finished playing";
        return;
    }
    if (g_loop_wraps.load() != loop_wraps_seen) {
        loop_wraps_seen = g_loop_wraps.load();
        if (recording) { handle_loop_wrap();  refresh_playback_events(); }
    }
}

// ---------------------------------------------------------------- loop region
void Synth::sync_loop() {
    const bool on = loop_on && has_loop();
    const int64_t s = ticks_to_frames(loop_start);
    g_loop_start_f = s;
    g_loop_end_f   = std::max<int64_t>(ticks_to_frames(loop_end), s + LOOP_MIN_FRAMES);
    g_loop_on      = on;
}

void Synth::set_loop(int64_t start, int64_t end, bool on) {
    start = std::max<int64_t>(0, start);
    loop_mark_start = -1;
    if (end - start < g_tsmap.beat_ticks_at(start)) end = start + g_tsmap.beat_ticks_at(start);   // at least one beat
    loop_start = start;  loop_end = end;  loop_on = on;  loop_follow = false;          // a region marked by hand has the end where it was marked
    sync_loop();
    status = std::string("Loop ") + (on ? "on" : "off") + ": " + ts_pos_name(start) + " to " + ts_pos_name(end);
}

// Practice speed. Stopped: only the mapping changes (and the start position's frame). Playing: the events are built with the new speed on
// this thread first, then under the lock the song tick now is found with the old speed and the audio thread carries on from it.
void Synth::set_play_speed(double sp) {
    sp = std::clamp(sp, PLAY_SPEED_MIN, PLAY_SPEED_MAX);
    if (recording || sp == audio_play_speed()) return;
    if (!g_transport_running.load()) {
        std::lock_guard<std::mutex> lock(g_mutex);
        audio_set_play_speed(sp);
        g_song_pos = ticks_to_frames(paused() ? paused_tick : play_from);
        sync_loop();
        return;
    }
    std::vector<PlayEvent> ev;
    { SpeedScope with_new(sp);  ev = build_events(); }
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_transport_running.load()) { audio_set_play_speed(sp); g_song_pos = ticks_to_frames(play_from); sync_loop(); return; }
    const double tick_now = tempo_ticks_d((double)g_song_pos.load());       // old speed still in force
    audio_set_play_speed(sp);
    const int64_t pos = (int64_t)std::llround(tempo_frames_d(tick_now));
    g_events.swap(ev);
    g_next_event = std::lower_bound(g_events.begin(), g_events.end(), pos,
                                    [](const PlayEvent& e, int64_t f) { return e.frame < f; }) - g_events.begin();
    chase_locked(g_events, g_next_event);
    g_song_pos = pos;
    sync_loop();
}

int64_t Synth::song_end_tick() const {
    int64_t e = 0;
    for (const Track& t : tracks) {
        for (const NoteEvent& n : t.notes) e = std::max(e, n.start + std::max<int64_t>(n.length, 0));
        for (const auto& l : t.ctl) if (!l.empty()) e = std::max(e, l.back().tick);
    }
    return std::max(e, frames_to_ticks(arec::end_frame()));                           // ... or the end of the last audio take
}

void Synth::follow_loop_end() {
    if (!loop_follow || !has_loop() || recording) return;
    const int64_t e = song_end_tick();
    if (e == loop_end || e < loop_start + g_tsmap.beat_ticks_at(loop_start)) return;       // (a song that got shorter than a beat past the start: leave it)
    if (g_transport_running.load() && g_loop_on.load() && frames_to_ticks(g_song_pos.load()) > e) return;   // the playhead is past the new end: not while it plays there
    loop_end = e;
    sync_loop();
}

void Synth::set_loop_follow(bool on) {
    if (!on) { loop_follow = false;  status = "The loop end stays where it is";  return; }
    if (!has_loop()) { set_loop_on(true);  loop_follow = true;  return; }
    const int64_t e = song_end_tick();
    if (e >= loop_start + g_tsmap.beat_ticks_at(loop_start)) { loop_end = e;  sync_loop(); }
    loop_follow = true;
    status = "The loop end follows the song end";
}

void Synth::set_loop_on(bool on) {
    if (on && !has_loop()) {                                                         // nothing marked yet: from the start position's bar to the song end
        const int64_t s = g_tsmap.bar_start(play_from), e = song_end_tick();
        if (e >= s + 4 * g_tsmap.beat_ticks_at(s)) { set_loop(s, e, true);  loop_follow = true;  status += " (the song end, it follows the song)";  return; }
        set_loop(s, g_tsmap.bar_to_tick(g_tsmap.pos(s).bar + 4), true);              // the song ends sooner (or there is none): 4 bars
        return;
    }
    loop_on = on;
    sync_loop();
    status = on ? "Loop on" : "Loop off";
}

static Synth* g_loop_synth = nullptr;
static void loop_chase_cb(size_t upto) { if (g_loop_synth) g_loop_synth->chase_locked(g_events, upto); }
void Synth::install_audio_hooks() { g_loop_synth = this;  g_loop_chase_hook = loop_chase_cb; }

// Loop overdub: the playback list was built when the transport started, so notes recorded since are not in it. After a loop jump the list
// is built again from the tracks (finished notes only: a key still held is being played live) and the audio thread carries on from the
// position it is at. Built before the lock, like start_playback, so the audio thread only waits for the swap.
void Synth::refresh_playback_events() {
    std::vector<PlayEvent> ev = build_events();
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!recording || !g_transport_running.load()) return;
    const int64_t pos = g_song_pos.load();
    g_events.swap(ev);
    g_next_event = std::lower_bound(g_events.begin(), g_events.end(), pos,
                                    [](const PlayEvent& e, int64_t f) { return e.frame < f; }) - g_events.begin();
    chase_locked(g_events, g_next_event);                  // the controllers of the new takes at this position
}

// Recording across a loop jump (GUI thread). Notes still held end at the loop end and go on from the loop start; the pad, pedal and
// knob changes of the pass are folded into the lanes (a later pass replaces what an earlier one wrote in the same stretch).
void Synth::handle_loop_wrap() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!recording) return;
    for (auto& kv : held) {
        Held& h = kv.second;
        if (h.rec_index < 0) continue;
        NoteEvent& n = tracks[h.channel].notes[h.rec_index];
        n.length = std::max<int64_t>(1, loop_end - n.start);
        if (is_drum_preset(ch[h.channel].preset)) n.length = std::min<int64_t>(n.length, PPQ / 4);
        tracks[h.channel].notes.push_back(NoteEvent{ loop_start, -1, n.note, n.velocity });
        h.rec_index = (int)tracks[h.channel].notes.size() - 1;
    }
    merge_ctl_recording(loop_end, false);
    for (int c = 0; c < NUM_CHANNELS; ++c) {
        for (int t = 0; t < CTL_COUNT; ++t) rec_ctl_last[c][t] = -1;
        if (sustain_active(c)) record_ctl_locked(c, CTL_SUSTAIN, 127);               // a pedal still down starts the next pass down
    }
}

// Tempo edits: only while stopped (the events for playback are built when it starts), and under g_mutex because the
// audio thread reads the tempo map for the metronome while running.
static std::string bpm_text(double bpm) {
    char b[24];
    std::snprintf(b, sizeof b, "%.1f", bpm);
    return b;
}

void Synth::set_bpm(double bpm) {                         // the starting tempo (tick 0)
    set_tempo_at(0, bpm);
}

void Synth::set_tempo_at(int64_t tick, double bpm) {      // tick 0 = starting tempo; anything else adds or edits a change
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_transport_running.load()) return;
    tempo_set(tick, bpm);
    status = "Tempo " + bpm_text(tempo_at(tick)) + " BPM";
}

void Synth::set_tempo_live(double bpm) {
    if (recording) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_transport_running.load()) return;
    const int64_t pos = g_song_pos.load();
    const int64_t at = ts_ceil_beat((int64_t)std::ceil(tempo_ticks_d((double)pos)));      // never behind the playhead: what has sounded keeps its time, the position does not jump
    if (at <= 0) return;
    tempo_set(at, bpm);                                                                   // (the tempo map is only changed under g_mutex)
    std::vector<PlayEvent> ev = build_events();                                           // the events from `at` on moved; the ones before are the same
    g_events.swap(ev);
    g_next_event = std::lower_bound(g_events.begin(), g_events.end(), pos,
                                    [](const PlayEvent& e, int64_t f) { return e.frame < f; }) - g_events.begin();
    sync_loop();
    status = "Tempo " + bpm_text(tempo_at(at)) + " BPM from the next beat";
}

void Synth::push_tempo_undo() {
    tempo_undo_stack.push_back(g_tempo);
    tempo_redo_stack.clear();
    while (tempo_undo_stack.size() > 100) tempo_undo_stack.pop_front();
}

void Synth::tempo_apply(const std::vector<TempoPoint>& pts) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_transport_running.load()) return;
    tempo_assign(pts);
}

void Synth::tempo_undo() {
    if (tempo_undo_stack.empty() || g_transport_running.load()) return;
    std::vector<TempoPoint> prev = std::move(tempo_undo_stack.back());
    tempo_undo_stack.pop_back();
    tempo_redo_stack.push_back(g_tempo);
    tempo_apply(prev);
    status = "Undo (tempo)";
}

void Synth::tempo_redo() {
    if (tempo_redo_stack.empty() || g_transport_running.load()) return;
    std::vector<TempoPoint> next = std::move(tempo_redo_stack.back());
    tempo_redo_stack.pop_back();
    tempo_undo_stack.push_back(g_tempo);
    tempo_apply(next);
    status = "Redo (tempo)";
}

static bool same_sigs(const std::vector<tsig::Point>& a, const std::vector<tsig::Point>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) if (a[i].tick != b[i].tick || a[i].num != b[i].num || a[i].den != b[i].den) return false;
    return true;
}

void Synth::sig_edited(const std::vector<tsig::Point>& before) {
    if (same_sigs(before, g_tsmap.points())) return;
    sig_undo_stack.push_back(before);
    sig_redo_stack.clear();
    while (sig_undo_stack.size() > 100) sig_undo_stack.pop_front();
}

void Synth::sig_undo() {
    if (sig_undo_stack.empty() || g_transport_running.load()) return;
    tsig::Map m;  m.assign(sig_undo_stack.back());
    sig_undo_stack.pop_back();
    sig_redo_stack.push_back(g_tsmap.points());
    audio_set_time_sig_map(m);
    status = "Undo (time signature)";
}

void Synth::sig_redo() {
    if (sig_redo_stack.empty() || g_transport_running.load()) return;
    tsig::Map m;  m.assign(sig_redo_stack.back());
    sig_redo_stack.pop_back();
    sig_undo_stack.push_back(g_tsmap.points());
    audio_set_time_sig_map(m);
    status = "Redo (time signature)";
}

void Synth::remove_tempo_at(int64_t tick) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_transport_running.load()) return;
    if (tempo_remove(tick)) status = "Tempo change removed";
}

// ---------------------------------------------------------------- editing: history, selection, clipboard, seek

// Only GUI-thread data is touched below (the tracks, the stacks), so no lock is needed. Editing is locked while the
// transport runs, which is also why held notes can't be pointing into a track that is being changed.

static constexpr size_t MAX_UNDO_STEPS = 100;
static constexpr size_t MAX_UNDO_NOTES = 1500000;          // total notes kept in snapshots (about 48 MB)

void Synth::trim_history() {
    size_t total = 0;
    for (const Snapshot& e : undo_stack) total += e.notes.size();
    while (!undo_stack.empty() && (undo_stack.size() > MAX_UNDO_STEPS || total > MAX_UNDO_NOTES)) {
        total -= undo_stack.front().notes.size();
        undo_stack.pop_front();
    }
}

void Synth::set_marker(int64_t tick, const std::string& name) {
    tick = std::max<int64_t>(0, tick);
    const std::string n = clean_marker_name(name);
    for (SongMarker& m : markers) if (m.tick == tick) { m.name = n;  return; }
    if ((int)markers.size() >= MAX_MARKERS) return;
    markers.push_back({ tick, n });
    std::stable_sort(markers.begin(), markers.end(), [](const SongMarker& a, const SongMarker& b) { return a.tick < b.tick; });
}

void Synth::push_undo(int c) {
    undo_stack.push_back({ c, tracks[c].notes });
    redo_stack.clear();                                    // a new edit ends the redo chain
    trim_history();
}

void Synth::clear_history() {
    undo_stack.clear();
    redo_stack.clear();
    ctl_undo_stack.clear();
    ctl_redo_stack.clear();
    tempo_undo_stack.clear();
    tempo_redo_stack.clear();
    sig_undo_stack.clear();
    sig_redo_stack.clear();
    pad_undo_stack.clear();
    pad_redo_stack.clear();
}

// ---- controller data: recording, playback state, undo ----
// Called when recording ends. The new data replaces the old only where it was played: from the first change to the
// last one (plus the closing event). Everything outside that range stays as it was.
void Synth::merge_ctl_recording(int64_t stop_tick, bool final) {
    for (int c = 0; c < NUM_CHANNELS; ++c) {
        bool changed = false;
        for (int t = 0; t < CTL_COUNT; ++t) {
            std::vector<CtlEvent>& rec = rec_ctl[c][t];
            if (rec.empty()) continue;
            // A bend still bent or a pedal still down when recording stops would hang on for the rest of the song: close it.
            // (Modulation stays where it was left, like the control itself.)
            const bool open = (t == CTL_BEND && rec.back().value != BEND_CENTER) || (t == CTL_SUSTAIN && rec.back().value >= 64) || (t == CTL_PRESSURE && rec.back().value != 0);
            if (open) {
                const int closing = (t == CTL_BEND) ? BEND_CENTER : 0;
                if (rec.back().tick >= stop_tick) rec.back().value = closing;
                else rec.push_back({ stop_tick, closing });
            }
            const int64_t lo = rec.front().tick, hi = rec.back().tick;
            std::vector<CtlEvent>& lane = tracks[c].ctl[t];
            lane.erase(std::remove_if(lane.begin(), lane.end(), [&](const CtlEvent& e) { return e.tick >= lo && e.tick <= hi; }), lane.end());
            lane.insert(lane.end(), rec.begin(), rec.end());
            std::stable_sort(lane.begin(), lane.end(), [](const CtlEvent& a, const CtlEvent& b) { return a.tick < b.tick; });
            rec.clear();
            changed = true;
        }
        if (changed && !rec_ctl_pushed[c]) {               // one undo step per channel that got new controller data (also across loop passes)
            ctl_undo_stack.push_back(std::move(rec_ctl_before[c]));
            ctl_undo_stack.back().channel = c;
            ctl_redo_stack.clear();
            rec_ctl_pushed[c] = true;
        }
        if (final) {
            for (auto& l : rec_ctl_before[c].lane) { l.clear(); l.shrink_to_fit(); }
            rec_ctl_pushed[c] = false;
        }
    }
    while (ctl_undo_stack.size() > MAX_UNDO_STEPS) ctl_undo_stack.pop_front();
}

// The song stops (or jumps): the pitch wheel, modulation and sustain go back to what the channel itself has.
void Synth::restore_controllers_locked() {
    for (int c = 0; c < NUM_CHANNELS; ++c) {
        g_ch_bend[c] = 0.0f;
        g_ch_mod[c]  = ch[c].mod;
        for (int k = 0; k < 4; ++k) g_ch_snd[c][k] = ch[c].snd[k];
        g_ch_snd[c][SND_PRESSURE] = 0.0f;
        g_play_sustain[c] = false;
        apply_sustain_locked(c);
        g_ch_vol[c] = ch[c].volume;  g_ch_expr[c] = ch[c].expression;  g_ch_breath[c] = ch[c].breath;  g_ch_porta[c] = ch[c].porta;  g_ch_porta_legato[c] = ch[c].portalegato;  g_ch_portatime[c] = ch[c].portatime;  audio_apply_volume(c);
        for (int k = 0; k < 4; ++k) { g_ch_send_mul[c][k] = 1.0f;  g_ch_send_lvl[c][k] = -1.0f;  g_ret_trim[k] = 1.0f; }                // the custom lanes let go of the sends and the returns ...
        g_pad_trim = 1.0f;  g_master_trim = 1.0f;                                                                 // ... the Pads level and the master
        g_ch_sfsend[c] = ch[c].sfsend;  g_ch_gain[c] = gain_from_db(ch[c].gain_db);  audio_apply_volume(c);          // ... and of the SF send, the gain
        sf_channel_set_tuning(g_sf[c], c, ch[c].tune / 100.0f);                                                     // ... and the tune
        apply_pan_locked(c);
    }
}

// The state of every controller at a position in the song: the channel's own values, then the last recorded change of
// each lane before `upto` (the index of the first event still to come).
void Synth::chase_locked(const std::vector<PlayEvent>& ev, size_t upto) {
    restore_controllers_locked();
    int last[AUDIO_CHANNELS][CTL_COUNT];
    for (auto& row : last) for (int& v : row) v = -1;
    for (size_t i = 0; i < upto && i < ev.size(); ++i)
        if (ev[i].ctl >= 0) last[ev[i].channel][ev[i].ctl] = ev[i].note;
    for (int c = 0; c < AUDIO_CHANNELS; ++c)
        for (int t = 0; t < CTL_COUNT; ++t)
            if (last[c][t] >= 0) apply_controller_locked(c, t, last[c][t]);
}

void Synth::push_ctl_undo(int c) {
    CtlSnapshot s;
    s.channel = c;
    for (int t = 0; t < CTL_COUNT; ++t) s.lane[t] = tracks[c].ctl[t];
    ctl_undo_stack.push_back(std::move(s));
    ctl_redo_stack.clear();
    while (ctl_undo_stack.size() > MAX_UNDO_STEPS) ctl_undo_stack.pop_front();
}

// Swaps the top of `from` with the channel's current lanes and pushes the current lanes onto `to`.
static void swap_ctl_step(Synth& s, std::deque<Synth::CtlSnapshot>& from, std::deque<Synth::CtlSnapshot>& to) {
    Synth::CtlSnapshot e = std::move(from.back());
    from.pop_back();
    Synth::CtlSnapshot now;
    now.channel = e.channel;
    for (int t = 0; t < CTL_COUNT; ++t) { now.lane[t] = std::move(s.tracks[e.channel].ctl[t]);  s.tracks[e.channel].ctl[t] = std::move(e.lane[t]); }
    to.push_back(std::move(now));
    s.select_channel(e.channel);
}

void Synth::ctl_undo() {
    if (ctl_undo_stack.empty() || g_transport_running.load()) return;
    swap_ctl_step(*this, ctl_undo_stack, ctl_redo_stack);
    status = "Undo (controllers)";
}

void Synth::ctl_redo() {
    if (ctl_redo_stack.empty() || g_transport_running.load()) return;
    swap_ctl_step(*this, ctl_redo_stack, ctl_undo_stack);
    status = "Redo (controllers)";
}

// Swaps the top of `from` with the channel's current notes and pushes the current notes onto `to`.
static void swap_step(Synth& s, std::deque<Synth::Snapshot>& from, std::deque<Synth::Snapshot>& to) {
    Synth::Snapshot e = std::move(from.back());
    from.pop_back();
    to.push_back({ e.channel, std::move(s.tracks[e.channel].notes) });
    s.tracks[e.channel].notes = std::move(e.notes);
    s.select_channel(e.channel);                           // show the channel that changed
}

void Synth::undo() {
    if (undo_stack.empty() || g_transport_running.load()) return;
    swap_step(*this, undo_stack, redo_stack);
    status = "Undo";
}

void Synth::redo() {
    if (redo_stack.empty() || g_transport_running.load()) return;
    swap_step(*this, redo_stack, undo_stack);
    status = "Redo";
}

void Synth::select_all() {
    for (NoteEvent& n : tracks[channel].notes) { n.selected = true;  n.pasted = false; }
}

void Synth::select_none() {
    for (NoteEvent& n : tracks[channel].notes) { n.selected = false;  n.pasted = false; }
}

void Synth::copy_selection(bool cut) {
    if (cut && g_transport_running.load()) return;
    std::vector<NoteEvent> got;
    for (const NoteEvent& n : tracks[channel].notes) if (n.selected && n.length > 0) got.push_back(n);
    if (got.empty()) return;
    int64_t first = got[0].start;
    int64_t last = 0;
    for (const NoteEvent& n : got) { first = std::min(first, n.start);  last = std::max(last, n.start + n.length); }
    for (NoteEvent& n : got) { n.start -= first; n.selected = false; n.pasted = false; }
    clip_origin = first;                                   // remembered so paste can go back to the original place
    clip_span   = last - first;
    clip_lo = 127;  clip_hi = 0;
    for (const NoteEvent& n : got) { clip_lo = std::min(clip_lo, n.note);  clip_hi = std::max(clip_hi, n.note); }
    clipboard = std::move(got);
    status = (cut ? "Cut " : "Copied ") + std::to_string(clipboard.size()) + " notes";
    if (cut) delete_selected();
}

void Synth::paste(int64_t at, int shift) {
    if (clipboard.empty() || g_transport_running.load()) return;
    push_undo(channel);
    std::vector<NoteEvent>& v = tracks[channel].notes;
    for (NoteEvent& n : v) { n.selected = false;  n.pasted = false; }   // an earlier paste turns back to normal
    for (const NoteEvent& c : clipboard) {
        NoteEvent e = c;
        e.start += std::max<int64_t>(0, at);
        e.note   = std::clamp(e.note + shift, 0, 127);     // moved into view if the original rows are scrolled out of sight
        e.selected = true;                                 // so the pasted notes can be dragged straight away
        e.pasted   = true;                                 // and drawn green, to tell them from the originals
        v.push_back(e);
    }
    std::stable_sort(v.begin(), v.end(), [](const NoteEvent& a, const NoteEvent& b) { return a.start < b.start; });
    status = "Pasted " + std::to_string(clipboard.size()) + " notes";
}

void Synth::repeat_selection(int times, int unit) {
    if (g_transport_running.load()) return;
    times = std::clamp(times, 1, 64);
    std::vector<NoteEvent>& v = tracks[channel].notes;
    std::vector<NoteEvent> got;
    for (const NoteEvent& n : v) if (n.selected && n.length > 0) got.push_back(n);
    if (got.empty()) return;
    int64_t first = got[0].start, last = 0;
    for (const NoteEvent& n : got) { first = std::min(first, n.start);  last = std::max(last, n.start + n.length); }
    const int64_t span = last - first;
    const int64_t unit_ticks = unit == 0 ? g_tsmap.bar_ticks_at(first) : unit == 1 ? g_tsmap.beat_ticks_at(first) : 1;
    const int64_t period = std::max<int64_t>(1, (span + unit_ticks - 1) / unit_ticks * unit_ticks);
    if ((int64_t)v.size() + (int64_t)got.size() * times > 300000) { status = "Too many notes: repeat fewer times"; return; }
    if (first + period * times > 1'000'000'000'000) { status = "That is too far into the song"; return; }
    push_undo(channel);
    for (NoteEvent& n : v) { n.selected = false;  n.pasted = false; }   // an earlier paste or repeat turns back to normal
    for (int k = 1; k <= times; ++k)
        for (const NoteEvent& c : got) {
            NoteEvent e = c;
            e.start += period * k;
            e.selected = true;                                          // the copies are selected and green, like a paste
            e.pasted   = true;
            v.push_back(e);
        }
    std::stable_sort(v.begin(), v.end(), [](const NoteEvent& a, const NoteEvent& b) { return a.start < b.start; });
    status = "Repeated " + std::to_string(got.size()) + " notes " + std::to_string(times) + " times";
}

void Synth::delete_selected() {
    if (g_transport_running.load()) return;
    std::vector<NoteEvent>& v = tracks[channel].notes;
    const auto is_sel = [](const NoteEvent& n) { return n.selected; };
    if (std::none_of(v.begin(), v.end(), is_sel)) return;
    push_undo(channel);
    const size_t before = v.size();
    v.erase(std::remove_if(v.begin(), v.end(), is_sel), v.end());
    status = "Deleted " + std::to_string(before - v.size()) + " notes";
}

// The start position: Play and Rec begin here, Stop comes back here. While playing it is also a jump.
void Synth::seek(int64_t tick) {
    if (recording) return;
    paused_tick = -1;                                      // a new position ends the pause
    play_from = std::max<int64_t>(0, tick);
    const int64_t f = ticks_to_frames(play_from);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_transport_running.load()) { g_song_pos = f; return; }

    for (int n = 0; n < 128; ++n) {                        // playing: let go of what sounds now, then continue from f
        const uint16_t m = g_playing[n].load();
        if (!m) continue;
        for (int c = 0; c < NUM_CHANNELS; ++c)
            if (m & (1u << c)) sf_channel_note_off(g_sf[c], c, n);
    }
    clear_play_marks();
    g_song_pos = f;
    g_next_event = std::lower_bound(g_events.begin(), g_events.end(), f,
                                    [](const PlayEvent& e, int64_t fr) { return e.frame < fr; }) - g_events.begin();
    chase_locked(g_events, g_next_event);
    if (g_next_event >= g_events.size()) g_playback_finished = true;      // jumped past the end
}

// Piano roll: hear a note while it is being added or moved. Plays on the selected channel until audition_off().
void Synth::audition_on(int note, int vel) {
    if (note < 0 || note > 127) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_transport_running.load()) return;
    if (aud_note >= 0 && aud_key >= 0) sf_channel_note_off(g_sf[aud_ch], aud_ch, aud_key);
    aud_note = note;
    aud_ch   = channel;
    aud_key  = sound_key(channel, note);
    if (aud_key >= 0) sf_channel_note_on(g_sf[channel], channel, aud_key, vel);
}

void Synth::audition_off() {
    if (aud_note < 0) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (aud_key >= 0) sf_channel_note_off(g_sf[aud_ch], aud_ch, aud_key);
    aud_note = -1;
    aud_key  = -1;
}
