#include "audio.h"
#include "clap_host.h"
#include "samplefolder.h"
#include "limiter.h"
#include "pdc.h"
#include "sidechain.h"
#include "underrun.h"
#include <time.h>
#include "loudness.h"
#include "audiotrack.h"
#include "audiorec.h"
#include "waste.h"

#include <chrono>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstring>

// stb_vorbis declarations (SF3 sample names); its implementation is built as its own library
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

SfInst* g_sf[AUDIO_CHANNELS] = {};
std::atomic<float> g_level[AUDIO_CHANNELS][2];
std::atomic<float> g_master_level[2];
std::atomic<float> g_limiter_gr{0.0f};
std::atomic<bool>  g_limiter_on{true};

// ---------------------------------------------------------------- sample pads
static smp::Sampler g_sampler;                          // guarded by g_mutex (the audio thread renders it)
static atrk::Player g_atrk;                             // the recorded audio takes (Rec 1, Rec 2); guarded by g_mutex too
std::atomic<bool>  g_rec_solo[2];
std::atomic<float> g_pad_level{1.0f};
std::atomic<float> g_ret_trim[NUM_AUX], g_pad_trim{1.0f}, g_master_trim{1.0f};
static const bool g_ret_trim_init = [] { for (auto& v : g_ret_trim) v = 1.0f;  return true; }();
std::atomic<bool>  g_pad_mute{false}, g_pad_solo{false};
float audio_pad_peak(int side) { return g_sampler.peak(side); }
std::atomic<float> g_audio_level[2][2];                 // their meters (loudest sample of the last block, falling)

void audio_takes_set(int ch, const std::vector<AudioTake>& takes) {
    if (ch < 0 || ch >= atrk::CHANNELS) return;
    std::vector<atrk::TakeView> v;
    for (const AudioTake& t : takes) { atrk::TakeView tv;  tv.start = t.start;  tv.data = t.data;  tv.offset = t.offset;  tv.len = t.frames;  v.push_back(std::move(tv)); }
    std::lock_guard<std::mutex> lock(g_mutex);
    g_atrk.set_takes(ch, std::move(v));
}
void audio_chan_mix(int ch, float level, float balance, bool mute) {
    if (ch < 0 || ch >= atrk::CHANNELS) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_atrk.set_mix(ch, level, balance, mute);
}
constexpr int SAMPLE_PEAKS = 192;                       // the waveform overview of a sample: this many loudness values
struct SampleSlotInfo { std::string path; int status = 0; std::string msg; double seconds = 0.0; std::vector<float> peaks; };
static SampleSlotInfo g_sinfo[smp::SLOTS];              // GUI thread only
constexpr int SAMPLE_MAX_SECONDS = 120;                 // longer files are cut here (a minute of stereo float audio is about 21 MB)

static bool decode_sample(const std::string& given, std::shared_ptr<smp::Data>& out, std::string& err, double& seconds, int rate = 0) {
    if (rate <= 0) rate = g_sample_rate;
    const std::string path = (given.find('/') != std::string::npos || given.find('\\') != std::string::npos) ? given : (smpdir::dir() / given).string();   // a bare name is a file in the samples folder (projects keep it that way)
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 2, rate);          // any format and rate comes out as stereo float at ours
    ma_decoder dec;
    if (ma_decoder_init_file(path.c_str(), &cfg, &dec) != MA_SUCCESS) { err = "Could not open this file (WAV, FLAC and MP3 work)"; return false; }
    auto d = std::make_shared<smp::Data>();
    const ma_uint64 cap = (ma_uint64)rate * SAMPLE_MAX_SECONDS;
    std::vector<float> chunk(2 * 8192);
    ma_uint64 total = 0;
    bool cut = false;
    for (;;) {
        ma_uint64 got = 0;
        const ma_result r = ma_decoder_read_pcm_frames(&dec, chunk.data(), 8192, &got);
        if (got > 0) {
            if (total + got > cap) { got = cap - total;  cut = true; }
            d->pcm.insert(d->pcm.end(), chunk.begin(), chunk.begin() + 2 * (size_t)got);
            total += got;
        }
        if (cut || got == 0 || r != MA_SUCCESS) break;
    }
    ma_decoder_uninit(&dec);
    if (total == 0) { err = "This file has no audio in it";  return false; }
    seconds = (double)total / rate;
    err = cut ? "Only the first 120 seconds were loaded" : "";
    out = d;
    return true;
}

std::shared_ptr<const smp::Data> audio_sample_decode(const std::string& path, int rate) {        // for the export: the sample at the export engine's rate
    std::shared_ptr<smp::Data> d;  std::string err;  double sec = 0.0;
    if (path.empty() || !decode_sample(path, d, err, sec, rate)) return nullptr;
    d->compact();                                                                            // (only the pads use this: one side if both are equal, 16 bit)
    return d;
}

std::atomic<bool> g_compact_samples{true};
std::shared_ptr<const smp::Data> audio_sample_decode_file(const std::string& path, int rate, std::string* err, double* seconds) {
    std::shared_ptr<smp::Data> d;  std::string e;  double sec = 0.0;
    if (path.empty() || !decode_sample(path, d, e, sec, rate)) { if (err) *err = e.empty() ? "no file" : e;  return nullptr; }
    if (seconds) *seconds = sec;
    if (g_compact_samples.load()) d->compact();                                              // the Sampler's sounds: 16 bit, one side when both are equal
    return d;
}

static std::shared_ptr<const smp::Patch> g_ch_patch[AUDIO_CHANNELS];            // guarded by g_mutex
void audio_set_porta_from(int ch, int key) {
    if (ch < 0 || ch >= AUDIO_CHANNELS || key < 0 || key > 127) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_sf[ch]) sf_channel_set_porta_from(g_sf[ch], ch, key, porta_seconds_f((float)g_ch_portatime[ch].load() + (float)g_ch_portafine[ch].load() / 128.0f));
}
void audio_set_channel_sample(int ch, std::shared_ptr<const smp::Patch> p) {
    if (ch < 0 || ch >= AUDIO_CHANNELS) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_ch_patch[ch] = p;
    if (g_sf[ch]) sf_set_sample(g_sf[ch], p);
}

int audio_sample_ensure(int slot, const std::string& path, std::string* msg, double* seconds) {
    if (slot < 0 || slot >= smp::SLOTS) return 0;
    SampleSlotInfo& si = g_sinfo[slot];
    if (si.path != path) {
        std::shared_ptr<smp::Data> d;
        si.path = path;  si.status = 0;  si.msg.clear();  si.seconds = 0.0;  si.peaks.clear();
        if (!path.empty()) {
            std::string err;
            if (decode_sample(path, d, err, si.seconds)) {                                   // (the message may be a warning)
                si.status = 1;  si.msg = err;
                const size_t n = d->frames();
                si.peaks.assign(SAMPLE_PEAKS, 0.0f);                                          // the biggest sample of each slice, for the pad's waveform
                for (size_t i = 0; i < n; ++i) {
                    const size_t k = std::min((size_t)SAMPLE_PEAKS - 1, i * SAMPLE_PEAKS / n);
                    si.peaks[k] = std::max(si.peaks[k], std::max(std::fabs(d->pcm[2 * i]), std::fabs(d->pcm[2 * i + 1])));
                }
                d->compact();                                                                 // one side when both are equal, and 16 bit: a quarter of the memory for a mono sound, half for a stereo one
            }
            else { si.status = 2;  si.msg = err; }
        }
        std::lock_guard<std::mutex> lock(g_mutex);
        g_sampler.set_data(slot, d);                         // null when empty or failed: stops whatever played
    }
    if (msg) *msg = si.msg;
    if (seconds) *seconds = si.seconds;
    return si.status;
}

int audio_sample_info(int slot, std::string* msg, double* seconds) {
    if (slot < 0 || slot >= smp::SLOTS) return 0;
    if (msg) *msg = g_sinfo[slot].msg;
    if (seconds) *seconds = g_sinfo[slot].seconds;
    return g_sinfo[slot].status;
}

const std::vector<float>& audio_sample_peaks(int slot) {
    static const std::vector<float> none;
    return slot >= 0 && slot < smp::SLOTS ? g_sinfo[slot].peaks : none;
}

void audio_sample_reload(int slot) {                         // forget what is cached, so the next ensure reads the file again
    if (slot >= 0 && slot < smp::SLOTS) g_sinfo[slot].path = "\x01";
}

int64_t audio_sample_press(int slot, int mode, int sync, float gain, bool* started) {
    if (started) *started = false;
    if (slot < 0 || slot >= smp::SLOTS) return -1;
    std::lock_guard<std::mutex> lock(g_mutex);
    int64_t start = -1;
    const bool stopping_loop = mode == smp::LOOP && g_sampler.state(slot) != smp::IDLE;
    if (sync > 0 && g_transport_running.load() && !stopping_loop) {              // wait for the next beat / bar of the song
        const double now_t = tempo_ticks_d((double)song_pos_now_locked());
        const int64_t t = (int64_t)std::ceil(now_t - 1.0e-4);                        // the next beat / bar line of the song (it follows the time-signature map)
        start = ticks_to_frames(sync == 2 ? g_tsmap.ceil_bar(t) : g_tsmap.ceil_beat(t));
    }
    const bool ok = g_sampler.press(slot, mode, gain, start);
    if (started) *started = ok && !stopping_loop;
    if (!ok) return -1;
    return start >= 0 ? start : song_pos_now_locked();
}

void audio_sample_set_sends(int slot, float a1, float a2, float a3, float a4) {
    if (slot < 0 || slot >= smp::SLOTS) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_sampler.set_sends(slot, a1, a2, a3, a4);
}

void audio_sample_release(int slot) {
    if (slot < 0 || slot >= smp::SLOTS) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_sampler.release(slot);
}

void audio_sample_stop_all_locked() { g_sampler.stop_all(); }

void audio_sample_stop_all() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_sampler.stop_all();
}

bool  audio_sample_any_active() { for (int i = 0; i < smp::SLOTS; ++i) if (g_sampler.state(i) != smp::IDLE) return true;  return false; }
int   audio_sample_state(int slot)    { return slot >= 0 && slot < smp::SLOTS ? g_sampler.state(slot) : 0; }
float audio_sample_progress(int slot) { return slot >= 0 && slot < smp::SLOTS ? g_sampler.progress(slot) : 0.0f; }

// ---------------------------------------------------------------- sound effects
std::atomic<float> g_ch_send[AUDIO_CHANNELS][NUM_AUX];
std::atomic<int>   g_ch_custom_target[AUDIO_CHANNELS][NUM_CUSTOM];
std::atomic<bool>  g_ch_custom_wide[AUDIO_CHANNELS][NUM_CUSTOM];
std::atomic<float> g_ch_send_lvl[AUDIO_CHANNELS][4];
std::atomic<float> g_ch_send_mul[AUDIO_CHANNELS][4];
static const bool g_send_mul_init = [] { for (auto& r : g_ch_send_lvl) for (auto& v : r) v = -1.0f;  for (auto& r : g_ch_send_mul) for (auto& v : r) v = 1.0f;  return true; }();
std::atomic<bool>  g_ch_send_pre[AUDIO_CHANNELS][NUM_AUX];
std::atomic<float> g_rec_send[2][NUM_AUX];
std::atomic<bool>  g_rec_send_pre[2][NUM_AUX];
std::atomic<bool>  g_rec_mon[2];
static std::mutex g_fx_mutex;                           // the GUI writes g_fx_cfg under it; the audio thread only try_locks it
static FxSettings g_fx_cfg;
static std::atomic<uint32_t> g_fx_ver{1};
static fx::Reverb g_aux_rev[NUM_AUX];                  // each aux bus has one instance of every effect; the one of its type runs
static fx::Chorus g_aux_cho[NUM_AUX];
static fx::Delay  g_aux_dly[NUM_AUX];
static fx::GenFx  g_aux_gen[NUM_AUX];
static fx::GenFx  g_voc_gen;                              // the vocoder: its own unit (not one of the aux buses)
const fx::GenFx* audio_vocoder() { return &g_voc_gen; }
static std::vector<float> g_mod_buf[atrk::CHANNELS];       // each Rec channel's sound after its equalizer, before its level: the voice of a vocoder                      // the effects of fx_more.h
static fx::Eq     g_eq;
static fx::Eq     g_ch_eq[AUDIO_CHANNELS];                 // the channel equalizers
static fx::Eq     g_ch_eq_wr[AUDIO_CHANNELS], g_ch_eq_wc[AUDIO_CHANNELS];   // the same equalizer for the soundfont's own reverb / chorus sends of the channel (a filter holds its own sound, so each signal needs its own)
static fx::Eq     g_aux_eq[NUM_AUX];                       // the equalizers of the aux returns (slots 18..21): on the effect's own sound, before the return's mute and balance
static fx::Eq     g_rec_eq[2];                             // the equalizers of Rec 1 / Rec 2 (slots 16 and 17 of FxSettings::ch_eq)
static bool       g_rec_eq_dirty[2] = {};
static bool       g_ch_eq_dirty[AUDIO_CHANNELS] = {};      // its filters hold sound (cleared when the channel goes idle, so an old note does not leak into the next)

void fx_get(FxSettings& out) { std::lock_guard<std::mutex> l(g_fx_mutex); out = g_fx_cfg; }
void fx_set(const FxSettings& in) {
    { std::lock_guard<std::mutex> l(g_fx_mutex); g_fx_cfg = in; }
    g_fx_ver.fetch_add(1);
}
void fx_reset() {
    fx_set(FxSettings{});
    for (auto& s : g_ch_send) for (auto& v : s) v = 0.0f;
    for (auto& s : g_ch_send_pre) for (auto& v : s) v = false;
    for (auto& s : g_rec_send) for (auto& v : s) v = 0.0f;
    for (auto& s : g_rec_send_pre) for (auto& v : s) v = false;
}

static bool is_tap_src(int s) { return (s >= 0 && s < AUDIO_CHANNELS) || (s >= TAKE_SRC0 && s < TAKE_SRC0 + atrk::CHANNELS); }
constexpr int SPEC_RING = 16384;                        // a power of two, larger than fx::SPECTRUM_N
static std::atomic<float>    g_spec_ring[SPEC_RING];
static std::atomic<uint32_t> g_spec_w{0};
static std::atomic<int>      g_spec_idle{1 << 20};        // callbacks since the GUI last asked (it records only while somebody looks)
static std::atomic<float>    g_cspec_ring[SPEC_RING];     // one channel's sound (after its equalizer, before mute / pan / sends / master), mono
static std::atomic<float>    g_cst_l[SPEC_RING], g_cst_r[SPEC_RING];   // the same, left and right apart (the phase and loudness views)
static std::atomic<uint32_t> g_cspec_w{0};
static std::atomic<int>      g_st_src{-1}, g_loud_src{-1};              // what the phase / loudness view measures: -1 = the final output, else a channel
static std::atomic<int>      g_cspec_src{-1};
static std::atomic<int>      g_cspec_idle{1 << 20};
void spectrum_get(float* out, int source) {
    if (is_tap_src(source)) {
        g_cspec_src.store(source, std::memory_order_relaxed);
        g_cspec_idle.store(0, std::memory_order_relaxed);
        const uint32_t w = g_cspec_w.load(std::memory_order_acquire);
        for (int i = 0; i < fx::SPECTRUM_N; ++i)
            out[i] = g_cspec_ring[(w - (uint32_t)fx::SPECTRUM_N + (uint32_t)i) & (SPEC_RING - 1)].load(std::memory_order_relaxed);
        return;
    }
    g_spec_idle.store(0, std::memory_order_relaxed);
    const uint32_t w = g_spec_w.load(std::memory_order_acquire);
    for (int i = 0; i < fx::SPECTRUM_N; ++i)
        out[i] = g_spec_ring[(w - (uint32_t)fx::SPECTRUM_N + (uint32_t)i) & (SPEC_RING - 1)].load(std::memory_order_relaxed);
}
// ---- the stereo scope ring (see audio.h) ----
constexpr uint32_t ST_RING = 16384;
static std::atomic<float>    g_st_l[ST_RING], g_st_r[ST_RING];
static std::atomic<uint32_t> g_st_w{0};
static std::atomic<int>      g_st_idle{1 << 20};
void stereo_get(float* left, float* right, int n, int source) {
    n = std::clamp(n, 1, 8192);
    if (is_tap_src(source)) {
        g_st_src.store(source, std::memory_order_relaxed);
        g_cspec_src.store(source, std::memory_order_relaxed);
        g_cspec_idle.store(0, std::memory_order_relaxed);
        const uint32_t w = g_cspec_w.load(std::memory_order_acquire);
        for (int i = 0; i < n; ++i) {
            const uint32_t k = (w - (uint32_t)n + (uint32_t)i) & (SPEC_RING - 1);
            left[i] = g_cst_l[k].load(std::memory_order_relaxed);  right[i] = g_cst_r[k].load(std::memory_order_relaxed);
        }
        return;
    }
    g_st_src.store(-1, std::memory_order_relaxed);
    g_st_idle.store(0, std::memory_order_relaxed);
    const uint32_t w = g_st_w.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i) {
        const uint32_t k = (w - (uint32_t)n + (uint32_t)i) & (ST_RING - 1);
        left[i] = g_st_l[k].load(std::memory_order_relaxed);  right[i] = g_st_r[k].load(std::memory_order_relaxed);
    }
}
// ---- loudness blocks (see audio.h) ----
constexpr uint32_t LOUD_RING = 8192;                                 // 100 ms each: 13.6 minutes
static std::atomic<float>    g_loud_l[LOUD_RING], g_loud_r[LOUD_RING], g_loud_pk[LOUD_RING], g_loud_tp[LOUD_RING];
static std::atomic<uint32_t> g_loud_w{0};
static std::atomic<int>      g_loud_idle{1 << 20};                   // callbacks since the GUI last asked
void loudness_poll(uint32_t& cursor, std::vector<LoudBlock>& out, int source) {
    g_loud_idle.store(0, std::memory_order_relaxed);
    if (is_tap_src(source)) {                       // one channel: the audio thread taps it (the same tap the spectrum uses)
        g_loud_src.store(source, std::memory_order_relaxed);
        g_cspec_src.store(source, std::memory_order_relaxed);
        g_cspec_idle.store(0, std::memory_order_relaxed);
    } else g_loud_src.store(-1, std::memory_order_relaxed);
    const uint32_t w = g_loud_w.load(std::memory_order_acquire);
    if (cursor == 0xFFFFFFFFu || (uint32_t)(w - cursor) > LOUD_RING - 64) cursor = w;      // first poll, or too far behind
    for (; cursor != w; ++cursor) {
        const uint32_t i = cursor & (LOUD_RING - 1);
        out.push_back({ g_loud_l[i].load(std::memory_order_relaxed), g_loud_r[i].load(std::memory_order_relaxed), g_loud_pk[i].load(std::memory_order_relaxed), g_loud_tp[i].load(std::memory_order_relaxed) });
    }
}
std::atomic<int>   g_vel_curve{1};
std::atomic<int>   g_voices{0};
std::atomic<int>   g_max_voices{MAX_VOICES_DEFAULT};
std::mutex g_mutex;
std::atomic<int64_t> g_song_pos{0};
std::atomic<bool>    g_transport_running{false};
std::atomic<bool>    g_metronome{false};
std::atomic<int>     g_ts_num{4};
std::atomic<int>     g_ts_den{4};
std::atomic<float>   g_export_delay_start{0.0f};
std::atomic<float>   g_export_delay_end{0.0f};

tsig::Map            g_tsmap;
static void sync_ts_start() { g_ts_num = g_tsmap.at(0).num;  g_ts_den = g_tsmap.at(0).den; }
void audio_set_time_sig(int num, int den) {
    g_tsmap.set_at(0, num, den);
    sync_ts_start();
}
void audio_set_time_sig_at_bar(int64_t bar, int num, int den) {
    g_tsmap.set_at_bar(bar, num, den);
    sync_ts_start();
}
void audio_remove_time_sig(int64_t tick) {
    g_tsmap.remove_at(tick);
    sync_ts_start();
}
void audio_set_time_sig_map(const tsig::Map& m) {
    g_tsmap = m;
    sync_ts_start();
}
void audio_reset_time_sig(int num, int den) {
    g_tsmap.reset(num, den);
    sync_ts_start();
}
std::atomic<float>   g_metro_vol{0.8f};
std::atomic<int>     g_metro_sound{0};
static std::atomic<void (*)(const float*, int, bool)> g_out_sink{nullptr};
void audio_set_output_sink(void (*fn)(const float*, int, bool)) { g_out_sink.store(fn); }
static std::atomic<float> g_master{0.63f};           // master gain, applied in the callback (see audio_set_master_volume)

// ---------------------------------------------------------------- tempo map
std::vector<TempoPoint> g_tempo = { { 0, 120.0 } };
static std::vector<double> g_tempo_frames = { 0.0 };   // frame at which each point starts (cumulative)

static double frames_per_tick(double bpm) { return 60.0 * g_sample_rate / (bpm * PPQ); }

static void tempo_rebuild();
void audio_set_sample_rate(int rate) { g_sample_rate = rate == 48000 ? 48000 : 44100;  tempo_rebuild(); }

static void tempo_rebuild() {
    g_tempo_frames.assign(g_tempo.size(), 0.0);
    for (size_t i = 1; i < g_tempo.size(); ++i)
        g_tempo_frames[i] = g_tempo_frames[i - 1] + (double)(g_tempo[i].tick - g_tempo[i - 1].tick) * frames_per_tick(g_tempo[i - 1].bpm);
}

void tempo_reset(double bpm) {
    g_tempo.assign(1, TempoPoint{ 0, std::clamp(bpm, BPM_MIN, BPM_MAX) });
    tempo_rebuild();
}

void tempo_set(int64_t tick, double bpm) {
    bpm = std::clamp(bpm, BPM_MIN, BPM_MAX);
    tick = std::max<int64_t>(0, tick);
    auto it = std::lower_bound(g_tempo.begin(), g_tempo.end(), tick,
                               [](const TempoPoint& p, int64_t t) { return p.tick < t; });
    if (it != g_tempo.end() && it->tick == tick) it->bpm = bpm;
    else g_tempo.insert(it, TempoPoint{ tick, bpm });
    tempo_rebuild();
}

void tempo_assign(const std::vector<TempoPoint>& pts) {
    std::vector<TempoPoint> v = pts;
    std::stable_sort(v.begin(), v.end(), [](const TempoPoint& a, const TempoPoint& b) { return a.tick < b.tick; });
    std::vector<TempoPoint> out;
    for (TempoPoint p : v) {
        p.tick = std::max<int64_t>(0, p.tick);
        p.bpm  = std::clamp(p.bpm, BPM_MIN, BPM_MAX);
        if (!out.empty() && out.back().tick == p.tick) out.back() = p;                  // the later one at a tick wins
        else out.push_back(p);
    }
    if (out.empty()) out.push_back(TempoPoint{ 0, 120.0 });
    else if (out[0].tick != 0) out.insert(out.begin(), TempoPoint{ 0, out[0].bpm });   // the starting tempo is always there
    g_tempo = std::move(out);
    tempo_rebuild();
}

bool tempo_remove(int64_t tick) {
    if (tick <= 0) return false;
    auto it = std::lower_bound(g_tempo.begin(), g_tempo.end(), tick,
                               [](const TempoPoint& p, int64_t t) { return p.tick < t; });
    if (it == g_tempo.end() || it->tick != tick) return false;
    g_tempo.erase(it);
    tempo_rebuild();
    return true;
}

// Index of the last point that starts at or before the tick.
static size_t tempo_index_ticks(double ticks) {
    size_t lo = 0, hi = g_tempo.size();                    // first point that starts after `ticks`, minus one
    while (hi - lo > 1) {
        const size_t mid = (lo + hi) / 2;
        if ((double)g_tempo[mid].tick <= ticks) lo = mid; else hi = mid;
    }
    return lo;
}

double tempo_at(int64_t tick) { return g_tempo[tempo_index_ticks((double)tick)].bpm; }

static thread_local int t_rate_override = 0;                   // > 0: this thread (export) counts frames of this rate
static double rate_ratio() { return t_rate_override > 0 ? (double)t_rate_override / (double)g_sample_rate : 1.0; }
RateScope::RateScope(int rate) : prev_(t_rate_override) { t_rate_override = rate; }
RateScope::~RateScope() { t_rate_override = prev_; }

static std::atomic<double> g_play_speed{1.0};
static thread_local double t_speed_override = 0.0;            // > 0: this thread (export) ignores the global speed
static double speed_now() { return t_speed_override > 0.0 ? t_speed_override : g_play_speed.load(std::memory_order_relaxed); }
double audio_play_speed() { return g_play_speed.load(); }
void   audio_set_play_speed(double s) { g_play_speed = std::clamp(s, PLAY_SPEED_MIN, PLAY_SPEED_MAX); }
SpeedScope::SpeedScope(double s) : prev_(t_speed_override) { t_speed_override = std::clamp(s, PLAY_SPEED_MIN, PLAY_SPEED_MAX); }
SpeedScope::~SpeedScope() { t_speed_override = prev_; }

double tempo_frames_d(double ticks) {
    const size_t i = tempo_index_ticks(ticks);
    return (g_tempo_frames[i] + (ticks - (double)g_tempo[i].tick) * frames_per_tick(g_tempo[i].bpm)) * rate_ratio() / speed_now();
}

double tempo_ticks_d(double frames) {
    frames *= speed_now() / rate_ratio();
    size_t lo = 0, hi = g_tempo_frames.size();
    while (hi - lo > 1) {
        const size_t mid = (lo + hi) / 2;
        if (g_tempo_frames[mid] <= frames) lo = mid; else hi = mid;
    }
    return (double)g_tempo[lo].tick + (frames - g_tempo_frames[lo]) / frames_per_tick(g_tempo[lo].bpm);
}
std::vector<PlayEvent> g_events;
size_t g_next_event = 0;
std::atomic<bool>     g_loop_on{false};
std::atomic<int64_t>  g_loop_start_f{0}, g_loop_end_f{0};
std::atomic<uint32_t> g_loop_wraps{0};
void (*g_loop_chase_hook)(size_t) = nullptr;
std::atomic<bool>  g_playback_finished{false};
std::atomic<float> g_dsp_load{0.0f};
std::atomic<float> g_dsp_peak{0.0f};
std::atomic<float> g_dsp_cpu_peak{0.0f};
std::atomic<float> g_dsp_wait_peak{0.0f};
static double thread_cpu_seconds() { timespec ts;  return clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0 ? (double)ts.tv_sec + 1e-9 * (double)ts.tv_nsec : 0.0; }
std::atomic<int>   g_late_blocks{0};
std::atomic<int>   g_stalls{0};
std::atomic<int>   g_audio_buffer{256};
int g_sample_rate = 44100;                                // see audio.h
std::atomic<float> g_cb_burst_ms{0.0f}, g_cb_gap_ms{0.0f}, g_cb_stall_ms{0.0f};   // diagnostics: the longest burst of back-to-back callbacks / longest gap between callbacks since Play
std::atomic<bool>  g_cb_stats_clear{false};
static std::string g_device_info;
static std::atomic<double> g_device_buffer_ms{20.0};   // the whole device buffer (periods x period size), for the stalls counter
std::atomic<bool>  g_ch_mono[AUDIO_CHANNELS];
std::atomic<bool>  g_ch_muted[AUDIO_CHANNELS];
std::atomic<bool>  g_ch_solo[AUDIO_CHANNELS];
std::atomic<int>   g_ch_transpose[AUDIO_CHANNELS];
std::atomic<float> g_ch_bend[AUDIO_CHANNELS];
std::atomic<float> g_ch_mod[AUDIO_CHANNELS];
std::atomic<float> g_ch_snd[AUDIO_CHANNELS][SND_COUNT];
std::atomic<float> g_ch_sfsend[AUDIO_CHANNELS];
std::atomic<float> g_ch_breath[AUDIO_CHANNELS];
std::atomic<float> g_ch_breath_bright[AUDIO_CHANNELS];
static const bool g_breath_init = [] { for (auto& e : g_ch_breath) e = 1.0f; return true; }();      // breath starts open: a song without CC 2 is not touched
std::atomic<bool>  g_ch_porta[AUDIO_CHANNELS];
std::atomic<bool>  g_ch_porta_legato[AUDIO_CHANNELS];
std::atomic<int>   g_ch_portatime[AUDIO_CHANNELS];
std::atomic<int>   g_ch_portafine[AUDIO_CHANNELS];
static const bool g_porta_init = [] { for (auto& e : g_ch_portatime) e = 64; return true; }();
std::atomic<float> g_ch_expr[AUDIO_CHANNELS];
static const bool g_expr_init = [] { for (auto& e : g_ch_expr) e = 1.0f; return true; }();   // atomics start at 0: expression starts at full
std::atomic<float> g_ch_gain[AUDIO_CHANNELS];
static const bool g_gain_init = [] { for (auto& g : g_ch_gain) g = 1.0f; return true; }();
std::atomic<float> g_ch_vol[AUDIO_CHANNELS];
std::atomic<float> g_ch_pan[AUDIO_CHANNELS];

void audio_apply_volume(int c) {
    const float v = g_ch_vol[c].load() * g_ch_expr[c].load() * g_ch_breath[c].load();                                   // volume and expression multiply, like CC 7 and CC 11
    (void)v;                                                                                      // the fader (volume x expression, squared: a more natural curve) is applied by the mixer, after the engine: see data_callback
    if (g_sf[c]) sf_channel_set_volume(g_sf[c], c, g_ch_gain[c].load());                         // the engine only gets the gain trim
}

void audio_apply_pan(int c) {
    if (g_sf[c]) sf_channel_set_pan(g_sf[c], c, g_ch_mono[c].load() ? 0.5f : 0.5f + 0.5f * g_ch_pan[c].load());   // TSF: 0 = left .. 1 = right
}

std::atomic<bool>  g_play_sustain[AUDIO_CHANNELS];
std::atomic<bool>  g_live_sustain[AUDIO_CHANNELS];

void audio_apply_sustain(int c) {
    if (g_sf[c]) sf_channel_set_sustain(g_sf[c], c, (g_play_sustain[c].load() || g_live_sustain[c].load()) ? 1 : 0);
}

void apply_controller_locked(int c, int type, int value) {
    switch (type) {
        case CTL_BEND:    g_ch_bend[c] = std::clamp((float)(value - BEND_CENTER) / (float)BEND_CENTER, -1.0f, 1.0f);  break;
        case CTL_MOD:     g_ch_mod[c]  = (float)std::clamp(value, 0, 127) / 127.0f;                                   break;
        case CTL_SUSTAIN: g_play_sustain[c] = value >= 64;  audio_apply_sustain(c);                                   break;
        case CTL_VOLUME:  g_ch_vol[c] = vol_from_value(value);  audio_apply_volume(c);                                break;
        case CTL_PAN:     g_ch_pan[c] = pan_from_value(value);  audio_apply_pan(c);                                   break;
        case CTL_EXPRESSION: g_ch_expr[c] = vol_from_value(value);  audio_apply_volume(c);                           break;
        case CTL_BREATH:     g_ch_breath[c] = vol_from_value(value);  audio_apply_volume(c);                         break;
        case CTL_PORTA:      g_ch_porta[c] = value >= 64;                                                              break;
        case CTL_PORTATIME:  g_ch_portatime[c] = std::clamp(value, 0, 127);  g_ch_portafine[c] = 0;                                       break;
        case CTL_LEGATO:     g_ch_porta_legato[c] = value >= 64;                                                       break;
        case CTL_CUSTOM0: case CTL_CUSTOM1: case CTL_CUSTOM2: case CTL_CUSTOM3: case CTL_CUSTOM4: case CTL_CUSTOM5: case CTL_CUSTOM6: case CTL_CUSTOM7: {
            const int t = g_ch_custom_target[c][type - CTL_CUSTOM0].load();
            const float v = custom_norm(value, g_ch_custom_wide[c][type - CTL_CUSTOM0].load());      // 0..127 (a 14 bit lane: in between the steps)
            if (custom_is_send(t)) g_ch_send_mul[c][t - CT_SEND1] = v / 127.0f;
            else if (custom_is_lvl(t)) g_ch_send_lvl[c][t - CT_LVL1] = v / 127.0f;
            else if (custom_is_ret(t)) g_ret_trim[t - CT_RET1] = v / 127.0f;
            else if (t == CT_PADS) g_pad_trim = v / 127.0f;
            else if (t == CT_MASTER) g_master_trim = v / 127.0f;
            else if (t >= CT_SND0 && t < CT_SFSEND) g_ch_snd[c][t - CT_SND0] = snd_from_value(t - CT_SND0, v);        // (the same as the lane of that controller)
            else if (t == CT_SFSEND) g_ch_sfsend[c] = snd_from_value(SND_BRIGHT, v);
            else if (t == CT_GAIN)  { g_ch_gain[c] = gain_from_db(custom_gain_db(v));  audio_apply_volume(c); }
            else if (t == CT_TUNE)  { if (g_sf[c]) sf_channel_set_tuning(g_sf[c], c, custom_tune_centsf(v) / 100.0f); }
            break; }
        case CTL_BRIGHT: case CTL_RESONANCE: case CTL_RELEASE: case CTL_ATTACK: case CTL_PRESSURE:
            g_ch_snd[c][type - CTL_BRIGHT] = snd_from_value(type - CTL_BRIGHT, value);                                  break;
        default: break;
    }
}
std::atomic<bool>  g_ch_pitchfx[AUDIO_CHANNELS];
constexpr float    VIB_HZ    = 5.5f;      // modulation = vibrato at this speed ...
constexpr float    VIB_DEPTH = 0.5f;      // ... and this many semitones either way at full modulation
static int8_t      g_trans_applied[AUDIO_CHANNELS][128];   // audio thread only: the transpose a playing note started with, so its release matches

std::atomic<int> g_latency_ms{20};
std::atomic<bool> g_plugin_pdc{true};                    // Settings > Audio: hold the rest of the mix back by the latency of the plugins, so they line up
std::atomic<uint16_t> g_playing[128];
static std::chrono::steady_clock::time_point g_stamp = std::chrono::steady_clock::now();   // clock last advanced (g_mutex)
static int g_stamp_period = 256;                                                           // frames in that callback

void clear_play_marks() { for (auto& m : g_playing) m.store(0); }

static ma_device g_device;
static bool g_device_ready = false;

// Caller holds g_mutex. The song clock only moves once per audio buffer; add the wall-clock time since the last
// buffer so a key press can be stamped more finely than that (bounded, in case the callback stalls).
int64_t song_pos_now_locked() {
    const int64_t base = g_song_pos.load();
    if (!g_transport_running.load()) return base;
    const double since = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_stamp).count();
    return base + std::clamp<int64_t>((int64_t)(since * g_sample_rate), 0, 2 * g_stamp_period);
}

// ---- sample names: TinySoundFont drops them after loading, so read the sample headers (shdr) from the .sf2 ourselves ----
static std::vector<std::pair<uint32_t, std::string>> g_sample_names;   // (start offset, name), sorted by start; guarded by g_mutex

static uint32_t rd32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

static std::vector<std::pair<uint32_t, std::string>> read_sample_names(const std::string& path) {
    std::vector<std::pair<uint32_t, std::string>> out;
    std::vector<uint32_t> sf3_start, sf3_end, sf3_type;
    bool compressed = false;
    long smpl_pos = -1;  uint32_t smpl_size = 0;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return out;
    unsigned char h[12];
    if (std::fread(h, 1, 12, f) == 12 && !std::memcmp(h, "RIFF", 4) && !std::memcmp(h + 8, "sfbk", 4)) {
        unsigned char c[12];
        while (std::fread(c, 1, 8, f) == 8) {
            const uint32_t size = rd32(c + 4), padded = size + (size & 1);
            if (!std::memcmp(c, "LIST", 4) && size >= 4 && std::fread(c + 8, 1, 4, f) == 4 && !std::memcmp(c + 8, "pdta", 4)) {
                uint32_t left = size - 4;                               // walk the sub-chunks of pdta
                while (left >= 8 && std::fread(c, 1, 8, f) == 8) {
                    const uint32_t ssz = rd32(c + 4), spad = ssz + (ssz & 1);
                    left -= 8;
                    if (!std::memcmp(c, "shdr", 4)) {
                        std::vector<unsigned char> buf(ssz);
                        if (ssz && std::fread(buf.data(), 1, ssz, f) != ssz) break;
                        for (uint32_t o = 0; o + 46 <= ssz; o += 46) {   // 46 bytes per sample; the last one is the "EOS" terminator
                            char nm[21];  std::memcpy(nm, &buf[o], 20);  nm[20] = 0;
                            std::string name(nm);
                            while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) name.pop_back();
                            out.emplace_back(rd32(&buf[o + 20]), name);
                            const uint32_t type = buf[o + 44] | (buf[o + 45] << 8);
                            sf3_start.push_back(rd32(&buf[o + 20]));  sf3_end.push_back(rd32(&buf[o + 24]));  sf3_type.push_back(type);
                            if (type & 0x30) compressed = true;
                        }
                        break;
                    }
                    if (spad > left || std::fseek(f, (long)spad, SEEK_CUR) != 0) break;
                    left -= spad;
                }
                break;
            }
            const bool was_list = !std::memcmp(c, "LIST", 4) && size >= 4;
            long skip = (long)(padded - (was_list ? 4 : 0));
            if (was_list && !std::memcmp(c + 8, "sdta", 4) && skip >= 8) {         // the sample data: note where the "smpl" chunk is (SoundFont 3 needs it)
                unsigned char sh[8];
                if (std::fread(sh, 1, 8, f) == 8) {
                    skip -= 8;
                    if (!std::memcmp(sh, "smpl", 4)) { smpl_pos = std::ftell(f);  smpl_size = rd32(sh + 4); }
                }
            }
            if (std::fseek(f, skip, SEEK_CUR) != 0) break;
        }
        if (compressed && smpl_pos >= 0 && !out.empty()) {                // SoundFont 3: tsf decodes the Ogg Vorbis samples one after the other; the start of a sample is
            std::vector<unsigned char> smpl(smpl_size);                    // then its position in the decoded stream, so measure each one the same way
            if (std::fseek(f, smpl_pos, SEEK_SET) == 0 && std::fread(smpl.data(), 1, smpl_size, f) == smpl_size) {
                uint32_t pos = 0;
                for (size_t i = 0; i < out.size(); ++i) {
                    const uint32_t a = sf3_start[i], b = sf3_end[i];
                    out[i].first = pos;
                    if ((sf3_type[i] & 0x30) && a < b && b <= smpl_size) {
                        int err = 0;
                        stb_vorbis* v = stb_vorbis_open_memory(smpl.data() + a, (int)(b - a), &err, nullptr);
                        if (v) { pos += stb_vorbis_stream_length_in_samples(v);  stb_vorbis_close(v); }
                    } else if (b > a) pos += b - a;
                }
            } else out.clear();
        }
    }
    std::fclose(f);
    if (!out.empty() && out.back().second == "EOS") out.pop_back();
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    return out;
}

void preset_keys(int preset, PresetKeys& out) {
    std::memset(&out, 0, sizeof out);
    std::lock_guard<std::mutex> lock(g_mutex);
    SfInst* f = g_sf[0];
    if (!f || preset < 0) return;
    static SfRegionInfo regs[512];
    const int count = sf_preset_regions(f, preset, regs, 512);
    for (int i = 0; i < count; ++i) {
        const SfRegionInfo& r = regs[i];
        // the sample whose data starts at (or, with a start offset, just before) this region's offset
        const std::string* nm = nullptr;
        auto it = std::upper_bound(g_sample_names.begin(), g_sample_names.end(), (uint32_t)r.offset,
                                   [](uint32_t v, const auto& e) { return v < e.first; });
        if (it != g_sample_names.begin()) nm = &(--it)->second;
        for (int k = r.lokey; k <= r.hikey && k < 128; ++k) {
            if (out.avail[k]) continue;                                 // first layer that covers the key names it
            out.avail[k] = true;
            if (!nm) continue;
            int n = 0;
            for (char ch : *nm) if (ch >= 32 && ch < 127 && n < 23) out.name[k][n++] = ch;
            out.name[k][n] = 0;
        }
    }
}

// Limits one instance to n voices. A note that finds no free voice takes over the one furthest into its release;
// if every voice is still held, that layer of the note is not played (TinySoundFont has no other stealing).
// Pre-allocates, so no memory is allocated while notes start; a lower limit ends the voices above it at once.
static void limit_voices(SfInst* f, int n) { sf_set_max_voices(f, n); }

void audio_set_max_voices(int n) {
    n = std::clamp(n, MAX_VOICES_MIN, MAX_VOICES_MAX);
    g_max_voices = n;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (auto& f : g_sf) if (f) limit_voices(f, n);
}

// Swap soundfont at runtime
bool switch_soundfont(const std::string& path, const std::function<void()>& under_lock) {
    SfInst* base = sf_load(path.c_str());
    if (!base) return false;
    if (sf_get_presetcount(base) == 0) { sf_close(base); return false; }

    SfInst* fresh[AUDIO_CHANNELS];
    fresh[0] = base;
    for (int c = 1; c < AUDIO_CHANNELS; ++c) fresh[c] = sf_copy(base);   // shares the sample data
    for (int c = 0; c < AUDIO_CHANNELS; ++c) {
        sf_set_output(fresh[c], g_sample_rate);
        limit_voices(fresh[c], g_max_voices.load());
    }

    std::vector<std::pair<uint32_t, std::string>> names = read_sample_names(path);
    SfInst* old[AUDIO_CHANNELS];
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (int c = 0; c < AUDIO_CHANNELS; ++c) { old[c] = g_sf[c]; g_sf[c] = fresh[c];  if (g_ch_patch[c]) sf_set_sample(g_sf[c], g_ch_patch[c]); }
        g_sample_names.swap(names);
        if (under_lock) under_lock();
    }
    for (int c = 0; c < AUDIO_CHANNELS; ++c) if (old[c]) sf_close(old[c]);
    return true;
}

bool audio_soundfont_mapped() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_sf[0] && sf_is_mapped(g_sf[0]);
}

void unload_soundfont() {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (auto& f : g_sf) { if (f) sf_close(f); f = nullptr; }
}

bool meters_active() {
    for (auto& ch : g_level) for (auto& v : ch) if (v.load(std::memory_order_relaxed) > 0.0f) return true;
    for (auto& v : g_master_level) if (v.load(std::memory_order_relaxed) > 0.0f) return true;
    if (g_limiter_gr.load(std::memory_order_relaxed) > 0.0f) return true;
    return false;
}

// The length of a quarter note, in seconds, at the song's tempo at the given frame (the delay effect follows it).
static double quarter_seconds_at(int64_t frame) {
    const double tick = tempo_ticks_d((double)frame);
    return (tempo_frames_d(tick + (double)PPQ) - tempo_frames_d(tick)) / (double)g_sample_rate;
}

static void data_callback(ma_device*, void* pOutput, const void*, ma_uint32 frameCount) {
    auto t0 = std::chrono::steady_clock::now();
    const double cpu0 = thread_cpu_seconds();
    double lock_wait = 0.0;
    {   // A stall: the device ran dry because this callback came later than the audio already queued (see underrun.h). The thread was
        // not scheduled in time (another program starting, a CPU spike, a slow sound server). Counted only while the transport runs.
        static std::chrono::steady_clock::time_point last;
        static bool have_last = false;
        static UnderrunMeter meter;
        static double meter_cap = -1.0;
        const double cap = g_device_buffer_ms.load();
        if (cap != meter_cap) { meter.reset(cap);  meter_cap = cap;  have_last = false; }
        const bool running_now = g_transport_running.load();
        if (!have_last || !running_now) {
            meter.reset(cap);                                 // not counting (stopped): start again with a full queue
        } else {
            const double gap_ms = std::chrono::duration<double, std::milli>(t0 - last).count();
            if (g_cb_stats_clear.exchange(false)) meter.clear_stats();
            if (meter.tick(gap_ms, 1000.0 * frameCount / (double)g_sample_rate)) ++g_stalls;
            g_cb_burst_ms = (float)meter.burst_max_ms();  g_cb_gap_ms = (float)meter.gap_max_ms();  g_cb_stall_ms = (float)meter.last_stall_gap_ms();
        }
        last = t0;  have_last = true;
    }
    float* out = static_cast<float*>(pOutput);          // stereo interleaved: L R L R ...

    constexpr ma_uint32 MAX_CHUNK = 4096;
    static float scratch[2 * MAX_CHUNK];
    static float wet_r[2 * MAX_CHUNK], wet_c[2 * MAX_CHUNK];   // a soundfont's own reverb / chorus sends (WASTE), one channel at a time
    static std::vector<float> aux_bus[NUM_AUX];         // what the channels send to each aux bus (one buffer's worth, interleaved)
    static std::vector<float> aux_ret;                  // an effect's own sound, before the return's mute and balance
    static std::vector<float> pre_buf;                  // a channel before its fader, for the pre-fader sends
    for (int k = 0; k < NUM_AUX; ++k) if (aux_bus[k].size() < 2 * (size_t)frameCount) aux_bus[k].assign(2 * (size_t)frameCount, 0.0f);
    if (aux_ret.size() < 2 * (size_t)frameCount) aux_ret.assign(2 * (size_t)frameCount, 0.0f);
    if (pre_buf.size() < 2 * MAX_CHUNK) pre_buf.assign(2 * MAX_CHUNK, 0.0f);
    bool aux_fed[NUM_AUX] = {};
    static std::vector<float> voc_car;                  // the channels' sound for the vocoder's Channel carrier (one buffer's worth, interleaved)
    if (voc_car.size() < 2 * (size_t)frameCount) voc_car.assign(2 * (size_t)frameCount, 0.0f);
    bool voc_fed = false;
    bool voc_dry_ch[AUDIO_CHANNELS] = {}, voc_dry_rec[atrk::CHANNELS] = {};      // a vocoder with DRY SOUND = Mute: the voice and the channels its synth follows are not heard on their own
    static float dry_gain[AUDIO_CHANNELS] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, rdry_gain[atrk::CHANNELS] = { 1, 1 };
    float peak[AUDIO_CHANNELS][2] = {};                 // loudest sample per channel in this callback
    static float mute_gain[AUDIO_CHANNELS] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };   // 1 = heard, 0 = muted; fades between
    static float fader_gain[AUDIO_CHANNELS] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };  // the fader as of the last chunk: ramps to the new one (no click)
    static float rec_level_prev[2] = { -1.0f, -1.0f };
    bool any_solo = false;                              // a soloed channel silences all the others
    for (int c = 0; c < AUDIO_CHANNELS; ++c) any_solo = any_solo || g_ch_solo[c].load(std::memory_order_relaxed);
    for (int a = 0; a < 2; ++a) any_solo = any_solo || g_rec_solo[a].load(std::memory_order_relaxed);   // (Rec 1 / Rec 2 count too)
    any_solo = any_solo || g_pad_solo.load(std::memory_order_relaxed);                                  // (and the Pads strip)
    const float MUTE_STEP = 1.0f / (0.005f * (float)g_sample_rate);                              // per sample: a 5 ms fade
    bool running = false;
    int64_t base = 0;
    int64_t cur_pos = 0;                                // the song clock as the chunks below move it (a loop jump changes it)
    int     wrap_index = -1;                            // frame of this buffer where the loop jumped (-1 = it did not)
    int64_t wrap_to = 0;                                // ... and where the clock went
    {
        const auto tl0 = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> lock(g_mutex);
        lock_wait = std::chrono::duration<double>(std::chrono::steady_clock::now() - tl0).count();
        std::fill(out, out + 2 * (size_t)frameCount, 0.0f);

        // effect settings: pick up a change without ever waiting for the GUI thread (if it is writing right now, the next callback does it)
        static uint32_t fx_seen = 0;
        static FxSettings fxc;
        static int aux_tail[NUM_AUX] = {};               // frames the effect of each aux still has to ring out
        static int aux_type_seen[NUM_AUX] = {};
        static int voc_tail = 0;                         // frames the vocoder still has to sound after its last input
        static int aux_rev = -1, aux_cho = -1;           // the first active reverb / chorus aux: the soundfont's own reverb / chorus sends go there
        {
            const uint32_t v = g_fx_ver.load();
            if (v != fx_seen && g_fx_mutex.try_lock()) {
                fxc = g_fx_cfg;  g_fx_mutex.unlock();  fx_seen = v;
                aux_rev = aux_cho = -1;
                for (int k = 0; k < NUM_AUX; ++k) {
                    const AuxCfg& ac = fxc.aux[k];
                    g_aux_rev[k].set(ac.rev);  g_aux_cho[k].set(ac.cho);  g_aux_dly[k].set(ac.dly);
                    if (ac.type != aux_type_seen[k]) { g_aux_rev[k].clear();  g_aux_cho[k].clear();  g_aux_dly[k].clear();  g_aux_gen[k].clear();  g_aux_eq[k].clear();  aux_tail[k] = 0;  aux_type_seen[k] = ac.type; }
                    if (ac.active() && ac.type == AUXT_REVERB && aux_rev < 0) aux_rev = k;
                    if (ac.active() && ac.type == AUXT_CHORUS && aux_cho < 0) aux_cho = k;
                }
                g_eq.set(fxc.eq, (float)g_sample_rate);
                for (int c = 0; c < AUDIO_CHANNELS; ++c) { g_ch_eq[c].set(fxc.ch_eq[c], (float)g_sample_rate);  g_ch_eq_wr[c].set(fxc.ch_eq[c], (float)g_sample_rate);  g_ch_eq_wc[c].set(fxc.ch_eq[c], (float)g_sample_rate); }
                for (int a = 0; a < 2; ++a) g_rec_eq[a].set(fxc.ch_eq[AUDIO_CHANNELS + a], (float)g_sample_rate);
                for (int k = 0; k < NUM_AUX; ++k) g_aux_eq[k].set(fxc.ch_eq[AUDIO_CHANNELS + 2 + k], (float)g_sample_rate);
            }
        }
    const AuxCfg& voc = fxc.voc;                                                   // the vocoder unit (see FxSettings::voc)
    const float* vcp = voc.gen.v[fx::GEN_VOCODER];
    const bool voc_run = voc.active();
    const int voc_src = std::clamp((int)std::lround(vcp[0]), 0, atrk::CHANNELS - 1), voc_tap = vcp[1] >= 0.5f ? 1 : 0;      // the voice, and where it is taken (0 = before the fader, 1 = after)
    const int voc_carrier = std::clamp((int)std::lround(vcp[2]), 0, 3), voc_plays = std::clamp((int)std::lround(vcp[4]), 0, 16);
    const int voc_pitch = (voc_carrier == 1 || voc_carrier == 2) ? std::clamp((int)std::lround(vcp[3]), 0, 2) : 0;     // 0 = the carrier plays the keys, 1 / 2 = it follows the voice's pitch
    if (voc_run && !voc.mute && vcp[11] >= 0.5f) {                                 // DRY SOUND = Mute: the voice, and the channels the carrier uses, are not heard on their own
        voc_dry_rec[voc_src] = true;
        if (voc_carrier == 0 || (voc_carrier <= 2 && voc_pitch == 0)) for (int c = 0; c < AUDIO_CHANNELS; ++c) if (voc_plays == 0 || c == voc_plays - 1) voc_dry_ch[c] = true;     // (a carrier that follows the voice does not use the channels)
    }

        for (int k = 0; k < NUM_AUX; ++k) std::fill(aux_bus[k].begin(), aux_bus[k].begin() + 2 * (size_t)frameCount, 0.0f);
        // Side-chain: the sources that a plugin aux asks for are copied here while the mix is made (the others cost nothing)
        static std::vector<float> sc_buf[sc::AUX0];
        bool sc_want[sc::COUNT] = {};
        for (int k = 0; k < NUM_AUX; ++k) {
            const AuxCfg& sa = fxc.aux[k];
            if (sa.type == AUXT_PLUGIN && sa.active() && sa.sidechain > sc::NONE && sa.sidechain < sc::COUNT && sa.sidechain != sc::AUX0 + k) sc_want[sa.sidechain] = true;
        }
        for (int s = sc::CH0; s < sc::AUX0; ++s) if (sc_want[s]) {
            if (sc_buf[s].size() < 2 * (size_t)frameCount) sc_buf[s].assign(2 * (size_t)frameCount, 0.0f);
            std::fill(sc_buf[s].begin(), sc_buf[s].begin() + 2 * (size_t)frameCount, 0.0f);
        }
        std::fill(voc_car.begin(), voc_car.begin() + 2 * (size_t)frameCount, 0.0f);

        running = g_transport_running.load();
        base = g_song_pos.load();                       // position at the start of this callback
        cur_pos = base;
        const bool loop = g_loop_on.load() && g_loop_end_f.load() > g_loop_start_f.load();
        const int64_t loop_s = g_loop_start_f.load(), loop_e = g_loop_end_f.load();

        // Pitch bend and modulation: both end up as one pitch-wheel value per channel. Modulation is a slow sine added to
        // the wheel, refreshed once per callback (about 170 times a second), which is smooth enough for vibrato.
        static float vib_phase = 0.0f;
        vib_phase = std::fmod(vib_phase + 6.2831853f * VIB_HZ * (float)frameCount / (float)g_sample_rate, 6.2831853f);
        const float vib = std::sin(vib_phase);
        for (int c = 0; c < AUDIO_CHANNELS; ++c) {
            int wheel = 8192;                           // the middle: no bend
            if (g_ch_pitchfx[c].load(std::memory_order_relaxed)) {
                const float range = std::max(1.0f, sf_channel_get_pitchrange(g_sf[c], c));
                const float semis = g_ch_bend[c].load(std::memory_order_relaxed) * range
                                  + g_ch_mod[c].load(std::memory_order_relaxed) * VIB_DEPTH * vib;
                wheel = std::clamp(8192 + (int)std::lround(semis / range * 8192.0f), 0, 16383);
            }
            sf_channel_set_pitchwheel(g_sf[c], c, wheel);       // does nothing when the value did not change
            for (int k = 0; k < SND_COUNT; ++k) {   // WASTE only
                float v = g_ch_snd[c][k].load(std::memory_order_relaxed);
                if (k == SND_BRIGHT) v = breath_dark(v, g_ch_breath[c].load(std::memory_order_relaxed), g_ch_breath_bright[c].load(std::memory_order_relaxed));
                sf_channel_set_ctl(g_sf[c], c, k, v);
            }
            sf_channel_set_porta_legato(g_sf[c], c, g_ch_porta_legato[c].load(std::memory_order_relaxed));
            sf_channel_set_porta(g_sf[c], c, g_ch_porta[c].load(std::memory_order_relaxed) ? porta_seconds_f((float)g_ch_portatime[c].load(std::memory_order_relaxed) + (float)g_ch_portafine[c].load(std::memory_order_relaxed) / 128.0f) : 0.0f);   // the glide (WASTE and the Sampler)
        }

        for (ma_uint32 done = 0; done < frameCount; ) {
            ma_uint32 n = std::min<ma_uint32>(MAX_CHUNK, frameCount - done);

            if (running) {                              // fire due events, then render up to the next one
                int64_t pos = cur_pos;
                if (loop && wrap_index < 0 && pos == loop_e) {      // the end of the loop: let go of what sounds, jump back, before this frame's events
                    wrap_index = (int)done;  wrap_to = loop_s;
                    for (int k = 0; k < 128; ++k) {
                        const uint16_t m = g_playing[k].load();
                        if (!m) continue;
                        for (int c = 0; c < AUDIO_CHANNELS; ++c)
                            if (m & (1u << c)) {
                                const int key = k + g_trans_applied[c][k];
                                if (key >= 0 && key <= 127) sf_channel_note_off(g_sf[c], c, key);
                            }
                    }
                    clear_play_marks();
                    g_next_event = std::lower_bound(g_events.begin(), g_events.end(), loop_s,
                                                    [](const PlayEvent& e, int64_t fr) { return e.frame < fr; }) - g_events.begin();
                    if (g_loop_chase_hook) g_loop_chase_hook(g_next_event);
                    g_loop_wraps.fetch_add(1);
                    cur_pos = pos = loop_s;
                }
                while (g_next_event < g_events.size() && g_events[g_next_event].frame <= pos) {
                    const PlayEvent& e = g_events[g_next_event++];
                    if (e.ctl == PLAY_END_MARK) {
                        // nothing to fire: it only keeps the song going until the audio takes have played
                    } else if (e.ctl == PLAY_PAD) {                              // a recorded sample-pad hit
                        const int slot = e.channel, mode = e.note;
                        if (slot >= 0 && slot < smp::SLOTS) {
                            if (e.on) {
                                if (!(mode == smp::LOOP && g_sampler.state(slot) != smp::IDLE)) g_sampler.press(slot, mode, (float)e.velocity / 1000.0f, -1);
                            } else if (mode == smp::LOOP) {
                                if (g_sampler.state(slot) != smp::IDLE) g_sampler.press(slot, mode, (float)e.velocity / 1000.0f, -1);   // a second press stops a loop
                            } else {
                                g_sampler.release(slot);
                            }
                        }
                    } else if (e.ctl >= 0) {
                        apply_controller_locked(e.channel, e.ctl, e.note);       // `note` carries the value
                    } else if (e.on) {
                        const int tr  = g_ch_transpose[e.channel].load(std::memory_order_relaxed);
                        const int key = e.note + tr;
                        g_trans_applied[e.channel][e.note] = (int8_t)tr;
                        if (key >= 0 && key <= 127) sf_channel_note_on(g_sf[e.channel], e.channel, key, e.velocity);
                        g_playing[e.note].fetch_or((uint16_t)(1u << e.channel));
                    } else {
                        const int key = e.note + g_trans_applied[e.channel][e.note];    // the pitch this note really started on
                        if (key >= 0 && key <= 127) sf_channel_note_off(g_sf[e.channel], e.channel, key);
                        g_playing[e.note].fetch_and((uint16_t)~(1u << e.channel));
                    }
                    if (g_next_event == g_events.size() && !(loop && pos <= loop_e)) g_playback_finished = true;   // looping: the song never runs out
                }
                if (g_next_event < g_events.size())
                    n = (ma_uint32)std::min<int64_t>(n, g_events[g_next_event].frame - pos);   // always >= 1 here
                if (loop && pos < loop_e) n = (ma_uint32)std::min<int64_t>(n, loop_e - pos);     // a chunk ends exactly at the end of the loop
            }

            float* dst = out + 2 * (size_t)done;
            const int cwant = g_cspec_idle.load(std::memory_order_relaxed) < 400 ? g_cspec_src.load(std::memory_order_relaxed) : -1;
            const int cspec = cwant < AUDIO_CHANNELS ? cwant : -1;   // the channel the display wants (the takes' tap is written after they render)
            const uint32_t cspec_w = g_cspec_w.load(std::memory_order_relaxed);
            if (cspec >= 0) for (ma_uint32 i = 0; i < n; ++i) { const uint32_t k = (cspec_w + i) & (SPEC_RING - 1);  g_cspec_ring[k].store(0.0f, std::memory_order_relaxed);  g_cst_l[k].store(0.0f, std::memory_order_relaxed);  g_cst_r[k].store(0.0f, std::memory_order_relaxed); }   // silence unless it sounds
            for (int c = 0; c < AUDIO_CHANNELS; ++c) {
                const bool silent = g_ch_muted[c].load(std::memory_order_relaxed) || (any_solo && !g_ch_solo[c].load(std::memory_order_relaxed));
                const float mute_target = silent ? 0.0f : 1.0f;
                const float fv = g_ch_vol[c].load(std::memory_order_relaxed) * g_ch_expr[c].load(std::memory_order_relaxed) * g_ch_breath[c].load(std::memory_order_relaxed);
                const float fader_target = fv * fv;                      // the fader: volume x expression, squared (applied here, not in the engine, so a send can be taken before it)
                if (sf_active_voice_count(g_sf[c]) == 0) {              // idle channels cost almost nothing
                    mute_gain[c] = mute_target;                           // nothing to fade: a note that starts later is muted at once
                    fader_gain[c] = fader_target;
                    if (g_ch_eq_dirty[c]) { g_ch_eq[c].clear();  g_ch_eq_wr[c].clear();  g_ch_eq_wc[c].clear();  g_ch_eq_dirty[c] = false; }
                    continue;
                }
                const bool want_r = aux_rev >= 0, want_c = aux_cho >= 0;
                bool wet = false;
                if (g_sf_engine.load(std::memory_order_relaxed) == SF_ENGINE_OWN && (want_r || want_c) && g_waste_sendlvl.load(std::memory_order_relaxed) > 0) {
                    std::fill(wet_r, wet_r + 2 * (size_t)n, 0.0f);  std::fill(wet_c, wet_c + 2 * (size_t)n, 0.0f);
                    wet = sf_render_sends(g_sf[c], scratch, (int)n, want_r ? wet_r : nullptr, want_c ? wet_c : nullptr);
                } else sf_render_float(g_sf[c], scratch, (int)n, 0);
                if (g_ch_mono[c].load()) {                                  // per-channel downmix
                    for (ma_uint32 i = 0; i < n; ++i) {
                        const float m = 0.5f * (scratch[2 * i] + scratch[2 * i + 1]);
                        scratch[2 * i] = scratch[2 * i + 1] = m;
                    }
                    if (wet) for (ma_uint32 i = 0; i < n; ++i) {
                        float m = 0.5f * (wet_r[2 * i] + wet_r[2 * i + 1]);  wet_r[2 * i] = wet_r[2 * i + 1] = m;
                        m = 0.5f * (wet_c[2 * i] + wet_c[2 * i + 1]);  wet_c[2 * i] = wet_c[2 * i + 1] = m;
                    }
                }
                if (wet) {                                                  // the soundfont's own sends: the channel's trim, then its equalizer like the dry sound
                    const float tw = std::clamp(1.0f + g_ch_sfsend[c].load(std::memory_order_relaxed), 0.0f, 2.0f);
                    if (tw != 1.0f) for (ma_uint32 i = 0; i < 2 * n; ++i) { wet_r[i] *= tw;  wet_c[i] *= tw; }
                    if (g_ch_eq[c].active()) { g_ch_eq_wr[c].process(wet_r, (int)n);  g_ch_eq_wc[c].process(wet_c, (int)n);  g_ch_eq_dirty[c] = true; }
                }
                if (g_ch_eq[c].active()) { g_ch_eq[c].process(scratch, (int)n);  g_ch_eq_dirty[c] = true; }     // the channel's equalizer
                bool have_pre = false;                                      // a pre-fader send is on: keep the sound as it is before the fader
                for (int k = 0; k < NUM_AUX && !have_pre; ++k) have_pre = fxc.aux[k].active() && g_ch_send_pre[c][k].load(std::memory_order_relaxed) && send_eff(g_ch_send[c][k].load(std::memory_order_relaxed), g_ch_send_mul[c][k].load(std::memory_order_relaxed), g_ch_send_lvl[c][k].load(std::memory_order_relaxed)) > 0.0f;
                const bool vcar = voc_run && voc_carrier == 0 && (voc_plays == 0 || c == voc_plays - 1);     // this channel's sound is the vocoder's carrier
                if (vcar && voc_tap == 0) have_pre = true;
                if (have_pre) std::copy(scratch, scratch + 2 * (size_t)n, pre_buf.begin());
                if (fader_gain[c] != 1.0f || fader_target != 1.0f) {        // the fader, ramped over the chunk (the soundfont's own sends follow it: they are post-fader)
                    const float g0 = fader_gain[c], dg = (fader_target - g0) / (float)n;
                    for (ma_uint32 i = 0; i < n; ++i) {
                        const float g = g0 + dg * (float)(i + 1);
                        scratch[2 * i] *= g;  scratch[2 * i + 1] *= g;
                        if (wet) { wet_r[2 * i] *= g;  wet_r[2 * i + 1] *= g;  wet_c[2 * i] *= g;  wet_c[2 * i + 1] *= g; }
                    }
                }
                fader_gain[c] = fader_target;
                if (c == cspec)
                    for (ma_uint32 i = 0; i < n; ++i) {
                        const uint32_t k = (cspec_w + i) & (SPEC_RING - 1);
                        g_cspec_ring[k].store(0.5f * (scratch[2 * i] + scratch[2 * i + 1]), std::memory_order_relaxed);
                        g_cst_l[k].store(scratch[2 * i], std::memory_order_relaxed);  g_cst_r[k].store(scratch[2 * i + 1], std::memory_order_relaxed);
                    }

                // Mute: the channel keeps rendering (so its notes still end by themselves), but its sound is faded out over
                // about 5 ms instead of cut, which would click.
                if (mute_gain[c] == 1.0f && mute_target == 1.0f) {
                    // normal case: nothing to do
                } else if (mute_gain[c] == 0.0f && mute_target == 0.0f) {
                    continue;                                              // fully muted: nothing to mix, nothing for the meter
                } else {
                    float mg = mute_gain[c];
                    for (ma_uint32 i = 0; i < n; ++i) {
                        mute_gain[c] += std::clamp(mute_target - mute_gain[c], -MUTE_STEP, MUTE_STEP);
                        scratch[2 * i] *= mute_gain[c];  scratch[2 * i + 1] *= mute_gain[c];
                        if (have_pre) { pre_buf[2 * i] *= mute_gain[c];  pre_buf[2 * i + 1] *= mute_gain[c]; }
                        if (wet) {                                           // the soundfont's sends fade the same way
                            mg += std::clamp(mute_target - mg, -MUTE_STEP, MUTE_STEP);
                            wet_r[2 * i] *= mg;  wet_r[2 * i + 1] *= mg;  wet_c[2 * i] *= mg;  wet_c[2 * i + 1] *= mg;
                        }
                    }
                }
                if (wet) {                                                   // what the soundfont itself sends joins the channel's sends (mixer) in the effect buses
                    if (want_r) { aux_fed[aux_rev] = true;  float* br = aux_bus[aux_rev].data() + 2 * (size_t)done;  for (ma_uint32 i = 0; i < 2 * n; ++i) br[i] += wet_r[i]; }
                    if (want_c) { aux_fed[aux_cho] = true;  float* bc = aux_bus[aux_cho].data() + 2 * (size_t)done;  for (ma_uint32 i = 0; i < 2 * n; ++i) bc[i] += wet_c[i]; }
                }
                if (sc_want[sc::CH0 + c]) std::copy(scratch, scratch + 2 * (size_t)n, sc_buf[sc::CH0 + c].begin() + 2 * (size_t)done);      // (for a plugin's side-chain)
                for (int k = 0; k < NUM_AUX; ++k) {                          // the channel's own sends: after the fader, or before it (pre)
                    if (!fxc.aux[k].active()) continue;
                    const float s = send_eff(g_ch_send[c][k].load(std::memory_order_relaxed), g_ch_send_mul[c][k].load(std::memory_order_relaxed), g_ch_send_lvl[c][k].load(std::memory_order_relaxed));
                    if (s <= 0.0f) continue;
                    const float* src = (have_pre && g_ch_send_pre[c][k].load(std::memory_order_relaxed)) ? pre_buf.data() : scratch;
                    aux_fed[k] = true;
                    float* b = aux_bus[k].data() + 2 * (size_t)done;
                    for (ma_uint32 i = 0; i < 2 * n; ++i) b[i] += src[i] * s;
                }
                if (vcar) { const float* src = (voc_tap == 0 && have_pre) ? pre_buf.data() : scratch;  voc_fed = true;  float* b = voc_car.data() + 2 * (size_t)done;  for (ma_uint32 i = 0; i < 2 * n; ++i) b[i] += src[i]; }
                const float dry_t = voc_dry_ch[c] ? 0.0f : 1.0f;
                for (ma_uint32 i = 0; i < n; ++i) {
                    const float l0 = scratch[2 * i], r0 = scratch[2 * i + 1];
                    float dg = 1.0f;
                    if (dry_gain[c] != 1.0f || dry_t != 1.0f) { dry_gain[c] += std::clamp(dry_t - dry_gain[c], -MUTE_STEP, MUTE_STEP);  dg = dry_gain[c]; }
                    const float l = l0 * dg, r = r0 * dg;
                    peak[c][0] = std::max(peak[c][0], std::fabs(l));
                    peak[c][1] = std::max(peak[c][1], std::fabs(r));
                    dst[2 * i] += l;  dst[2 * i + 1] += r;
                }
            }
            if (cspec >= 0) g_cspec_w.store(cspec_w + n, std::memory_order_release);
            done += n;
            cur_pos += n;
        }
        if (g_cspec_idle.load(std::memory_order_relaxed) < 400) g_cspec_idle.fetch_add(1, std::memory_order_relaxed);

        {   // the pads' samples join the mix here: they get the master volume, the EQ and the limiter, and send to the aux buses (like a channel's post-fader send)
            float* pad_bus[NUM_AUX];
            for (int k = 0; k < NUM_AUX; ++k) pad_bus[k] = fxc.aux[k].active() ? aux_bus[k].data() : nullptr;
            const bool pad_silent = g_pad_mute.load(std::memory_order_relaxed) || (any_solo && !g_pad_solo.load(std::memory_order_relaxed));
            if (sc_want[sc::PADS]) std::copy(out, out + 2 * (size_t)frameCount, sc_buf[sc::PADS].begin());                     // (the pads add to the mix: what they add is the difference)
            g_sampler.render(out, (int)frameCount, base, running, pad_bus, aux_fed, pad_silent ? 0.0f : g_pad_level.load(std::memory_order_relaxed) * g_pad_trim.load(std::memory_order_relaxed));
            if (sc_want[sc::PADS]) for (ma_uint32 i = 0; i < 2 * frameCount; ++i) sc_buf[sc::PADS][i] = out[i] - sc_buf[sc::PADS][i];
        }

        {   // the recorded audio takes play with the song clock (they follow a loop jump), into the same mix
            float apk[atrk::CHANNELS][2] = {};
            for (int a = 0; a < atrk::CHANNELS; ++a) g_atrk.set_silent(a, any_solo && !g_rec_solo[a].load(std::memory_order_relaxed));
            const int twant = g_cspec_idle.load(std::memory_order_relaxed) < 400 ? g_cspec_src.load(std::memory_order_relaxed) : -1;
            static float tbuf[2 * 8192];
            const bool ttap = twant >= TAKE_SRC0 && twant < TAKE_SRC0 + atrk::CHANNELS && frameCount <= 8192;
            if (ttap) std::fill(tbuf, tbuf + 2 * (size_t)frameCount, 0.0f);
            static std::vector<float> rbuf[2];                  // each Rec channel's takes on their own: equalizer, then the sends, then into the mix
            float* chbuf[atrk::CHANNELS] = {};
            for (int a = 0; a < atrk::CHANNELS; ++a) {
                if (rbuf[a].size() < 2 * (size_t)frameCount) rbuf[a].assign(2 * (size_t)frameCount, 0.0f);
                std::fill(rbuf[a].begin(), rbuf[a].begin() + 2 * (size_t)frameCount, 0.0f);
                chbuf[a] = rbuf[a].data();
                if (g_mod_buf[a].size() < 2 * (size_t)frameCount) g_mod_buf[a].assign(2 * (size_t)frameCount, 0.0f);
                std::fill(g_mod_buf[a].begin(), g_mod_buf[a].begin() + 2 * (size_t)frameCount, 0.0f);
            }
            g_atrk.render(out, (int)frameCount, base, running, wrap_index, wrap_to, apk, -1, nullptr, chbuf);      // (the tap of a Rec channel is taken below, after its equalizer)
            for (int a = 0; a < atrk::CHANNELS; ++a) {
                float* b = chbuf[a];
                bool monitored = false;                                          // the live input, when the monitor is on (also while the transport stands still: to tune the equalizer before a recording)
                if (g_rec_mon[a].load(std::memory_order_relaxed) && frameCount <= 4096) {
                    static float mbuf[2 * 4096];
                    if (arec::monitor_read(a, mbuf, (uint32_t)frameCount)) {
                        float gl, gr;
                        if (g_atrk.monitor_gains(a, gl, gr)) { for (ma_uint32 i = 0; i < frameCount; ++i) { b[2 * i] += mbuf[2 * i] * gl;  b[2 * i + 1] += mbuf[2 * i + 1] * gr; }  monitored = true; }
                    }
                }
                if (!running && !monitored) { if (g_rec_eq_dirty[a]) { g_rec_eq[a].clear();  g_rec_eq_dirty[a] = false; }  rec_level_prev[a] = -1.0f;  continue; }
                if (g_rec_eq[a].active()) { g_rec_eq[a].process(b, (int)frameCount);  g_rec_eq_dirty[a] = true; }
                if (voc_tap == 0) std::copy(b, b + 2 * (size_t)frameCount, g_mod_buf[a].begin());     // the voice for the vocoder: after the equalizer, before the level (FADER = Pre)
                bool rec_pre = false;                                                                      // a pre-fader send: keep the sound before the level
                for (int k = 0; k < NUM_AUX && !rec_pre; ++k) rec_pre = fxc.aux[k].active() && g_rec_send_pre[a][k].load(std::memory_order_relaxed) && g_rec_send[a][k].load(std::memory_order_relaxed) > 0.0f;
                static std::vector<float> rec_pre_buf[2];
                if (rec_pre) { if (rec_pre_buf[a].size() < 2 * (size_t)frameCount) rec_pre_buf[a].assign(2 * (size_t)frameCount, 0.0f);  std::copy(b, b + 2 * (size_t)frameCount, rec_pre_buf[a].begin()); }
                {   // the channel's level (its fader, 0..2), after the equalizer, ramped over the callback
                    const float lt = g_atrk.level(a), l0 = rec_level_prev[a] < 0.0f ? lt : rec_level_prev[a];
                    if (l0 != 1.0f || lt != 1.0f) for (ma_uint32 i = 0; i < frameCount; ++i) { const float g = l0 + (lt - l0) * (float)(i + 1) / (float)frameCount;  b[2 * i] *= g;  b[2 * i + 1] *= g; }
                    rec_level_prev[a] = lt;
                    apk[a][0] *= lt;  apk[a][1] *= lt;                                                     // (the meter shows the sound after the level)
                }
                if (voc_tap == 1) std::copy(b, b + 2 * (size_t)frameCount, g_mod_buf[a].begin());     // FADER = Post: after the level
                if (ttap && twant - TAKE_SRC0 == a) std::copy(b, b + 2 * (size_t)frameCount, tbuf);       // what Visual / the Effects spectrum shows: this channel's takes and its monitor, after the equalizer
                if (sc_want[sc::REC0 + a]) std::copy(b, b + 2 * (size_t)frameCount, sc_buf[sc::REC0 + a].begin());
                for (int k = 0; k < NUM_AUX; ++k) {
                    if (!fxc.aux[k].active()) continue;
                    const float s = g_rec_send[a][k].load(std::memory_order_relaxed);
                    if (s <= 0.0f) continue;
                    const float* src = (rec_pre && g_rec_send_pre[a][k].load(std::memory_order_relaxed)) ? rec_pre_buf[a].data() : b;
                    aux_fed[k] = true;
                    for (ma_uint32 i = 0; i < 2 * frameCount; ++i) aux_bus[k][i] += src[i] * s;
                }
                {   // into the mix: a vocoder with DRY SOUND = Mute takes this channel's own sound out (its sends and the voice for the vocoder stay), faded over 5 ms
                    const float dt = voc_dry_rec[a] ? 0.0f : 1.0f;
                    if (rdry_gain[a] == 1.0f && dt == 1.0f) { for (ma_uint32 i = 0; i < 2 * frameCount; ++i) out[i] += b[i]; }
                    else for (ma_uint32 i = 0; i < frameCount; ++i) { rdry_gain[a] += std::clamp(dt - rdry_gain[a], -MUTE_STEP, MUTE_STEP);  out[2 * i] += b[2 * i] * rdry_gain[a];  out[2 * i + 1] += b[2 * i + 1] * rdry_gain[a]; }
                }
            }
            if (ttap) {
                const uint32_t w0 = g_cspec_w.load(std::memory_order_relaxed);
                for (ma_uint32 i = 0; i < frameCount; ++i) {
                    const uint32_t k = (w0 + i) & (SPEC_RING - 1);
                    g_cspec_ring[k].store(0.5f * (tbuf[2 * i] + tbuf[2 * i + 1]), std::memory_order_relaxed);
                    g_cst_l[k].store(tbuf[2 * i], std::memory_order_relaxed);  g_cst_r[k].store(tbuf[2 * i + 1], std::memory_order_relaxed);
                }
                g_cspec_w.store(w0 + frameCount, std::memory_order_release);
            }
            for (int c = 0; c < atrk::CHANNELS; ++c)
                for (int k = 0; k < 2; ++k) {
                    const float v = std::max(apk[c][k], g_audio_level[c][k].load() * 0.92f);
                    g_audio_level[c][k] = v < 0.0005f ? 0.0f : v;
                }
        }

        // Effects: the sends' wet sound is added, then the equalizer shapes the whole mix (the metronome is added later, so it stays dry).
        // A reverb keeps ringing after its input stops, so it keeps running for a while (its tail), then is emptied.
        if (sc_want[sc::MIX]) std::copy(out, out + 2 * (size_t)frameCount, sc_buf[sc::MIX].begin());                     // everything that plays, before any return is added
        // Plugin delay compensation: a plugin with look-ahead answers late. Its return is collected apart (pl_ret) and added after the loop; the dry mix (and
        // every other effect) is held back by the longest latency, a plugin with less latency by the difference.
        static pdc::Ring pdc_dry, pdc_ret[NUM_AUX];
        static std::vector<float> pl_ret[NUM_AUX];
        size_t pdc_lat[NUM_AUX] = {}, pdc_max = 0;
        if (pdc_dry.cap != (size_t)g_sample_rate) { pdc_dry.init((size_t)g_sample_rate);  for (int k = 0; k < NUM_AUX; ++k) pdc_ret[k].init((size_t)g_sample_rate); }
        if (g_plugin_pdc.load(std::memory_order_relaxed))
            for (int k = 0; k < NUM_AUX; ++k) if (fxc.aux[k].type == AUXT_PLUGIN && fxc.aux[k].active()) {
                pdc_lat[k] = std::min((size_t)std::lround(clap_slot_latency_ms(k) * 0.001 * g_sample_rate), pdc_dry.max_delay());
                pdc_max = std::max(pdc_max, pdc_lat[k]);
            }
        for (int k = 0; k < NUM_AUX; ++k) if (pdc_max > 0 && fxc.aux[k].type == AUXT_PLUGIN && fxc.aux[k].active()) {
            if (pl_ret[k].size() < 2 * (size_t)frameCount) pl_ret[k].assign(2 * (size_t)frameCount, 0.0f);
            std::fill(pl_ret[k].begin(), pl_ret[k].begin() + 2 * (size_t)frameCount, 0.0f);
        }
        for (int k = 0; k < NUM_AUX; ++k) {
            const AuxCfg& ac = fxc.aux[k];
            if (ac.type == AUXT_PLUGIN && (!ac.active() || (!aux_fed[k] && aux_tail[k] <= 0))) { const double qs_i = quarter_seconds_at(cur_pos);  clap_slot_flush(k, (int)frameCount, qs_i > 0.0 ? 60.0 / qs_i : 0.0); }   // not processed this block: the plugin still gets the changes made in the window
            if (!ac.active()) { if (aux_tail[k] > 0) { g_aux_rev[k].clear();  g_aux_cho[k].clear();  g_aux_dly[k].clear();  g_aux_gen[k].clear();  g_aux_eq[k].clear();  aux_tail[k] = 0; }  continue; }
            if (aux_gen(ac.type) == fx::GEN_VOCODER) continue;                    // (the vocoder is its own unit now, below; an old project's one is moved there when it loads)
            float dly_s = 0.0f;                                                   // a delay: the time of one repeat, at the song's tempo of the moment
            if (ac.type == AUXT_DELAY) {
                dly_s = ac.dly.sync ? (float)(fx::delay_div_quarters(ac.dly.div) * quarter_seconds_at(cur_pos)) : std::clamp(ac.dly.time_ms, 10.0f, 2000.0f) * 0.001f;
                g_aux_dly[k].set_time(dly_s * (float)g_sample_rate);
            }
            if (aux_fed[k]) aux_tail[k] = ac.type == AUXT_PLUGIN ? clap_slot_tail_frames(k) : ac.type == AUXT_REVERB ? 10 * g_sample_rate : ac.type == AUXT_CHORUS ? g_sample_rate / 4 : aux_gen(ac.type) >= 0 ? ((aux_gen(ac.type) == fx::GEN_PING || aux_gen(ac.type) == fx::GEN_REVSH) ? 8 * g_sample_rate : aux_gen(ac.type) == fx::GEN_GRAIN ? 4 * g_sample_rate : g_sample_rate) : (int)(fx::delay_tail_seconds(ac.dly, dly_s) * (float)g_sample_rate);
            if (aux_tail[k] <= 0) continue;
            float* ret = aux_ret.data();                                          // the effect's sound on its own, so the return can be muted / balanced
            std::fill(ret, ret + 2 * (size_t)frameCount, 0.0f);
            if (ac.type == AUXT_PLUGIN) {                                         // a CLAP plugin: its output is the return (a slot that is empty or busy returns silence)
                const double qs = quarter_seconds_at(base);
                const float* scp = nullptr;
                if (ac.sidechain >= sc::CH0 && ac.sidechain < sc::AUX0) scp = sc_buf[ac.sidechain].data();
                else if (ac.sidechain >= sc::AUX0 && ac.sidechain < sc::COUNT && ac.sidechain != sc::AUX0 + k) scp = aux_bus[ac.sidechain - sc::AUX0].data();
                clap_slot_process(k, aux_bus[k].data(), ret, (int)frameCount, qs > 0.0 ? 60.0 / qs : 0.0, running, running ? tempo_ticks_d((double)base) / (double)PPQ : 0.0, scp);
            }
            else if (ac.type == AUXT_REVERB) g_aux_rev[k].process(aux_bus[k].data(), ret, (int)frameCount);
            else if (ac.type == AUXT_CHORUS) g_aux_cho[k].process(aux_bus[k].data(), ret, (int)frameCount);
            else if (aux_gen(ac.type) >= 0) {
                g_aux_gen[k].set_beat(running ? tempo_ticks_d((double)base) / (double)PPQ : -1.0, quarter_seconds_at(base));
                g_aux_gen[k].process(aux_gen(ac.type), ac.gen.v[aux_gen(ac.type)], aux_bus[k].data(), ret, (int)frameCount);
            }
            else g_aux_dly[k].process(aux_bus[k].data(), ret, (int)frameCount);
            if (g_aux_eq[k].active()) g_aux_eq[k].process(ret, (int)frameCount);   // the return's own equalizer
            if (!ac.mute) {
                static float ret_prev[NUM_AUX] = { 1.0f, 1.0f, 1.0f, 1.0f };                      // the lane's Return level, ramped across the block
                const float rt = g_ret_trim[k].load(std::memory_order_relaxed), r0 = ret_prev[k];  ret_prev[k] = rt;
                const float gl = ac.bal > 0.0f ? 1.0f - ac.bal : 1.0f, gr = ac.bal < 0.0f ? 1.0f + ac.bal : 1.0f;
                float* dst = (pdc_max > 0 && ac.type == AUXT_PLUGIN) ? pl_ret[k].data() : out;                  // (a plugin's return waits for the compensation below)
                for (ma_uint32 i = 0; i < frameCount; ++i) { const float rg = r0 + (rt - r0) * (float)(i + 1) / (float)frameCount;  dst[2 * i] += ret[2 * i] * gl * rg;  dst[2 * i + 1] += ret[2 * i + 1] * gr * rg; }
            }
            aux_tail[k] -= (int)frameCount;
            if (aux_tail[k] <= 0) { g_aux_rev[k].clear();  g_aux_cho[k].clear();  g_aux_dly[k].clear();  g_aux_gen[k].clear();  g_aux_eq[k].clear();  if (ac.type == AUXT_PLUGIN) clap_slot_reset(k); }
        }
        {   // The vocoder: its own unit, not an aux bus. Voice = a Rec channel (taken before or after its fader), carrier = the real sound of channels, a built-in synth or noise.
            if (!voc_run) { if (voc_tail > 0) { g_voc_gen.clear();  voc_tail = 0; } }
            else {
                int keys[fx::VOC_VOICES], nk = 0;
                if ((voc_carrier == 1 || voc_carrier == 2) && voc_pitch == 0) {
                    const uint16_t chmask = voc_plays == 0 ? (uint16_t)0xFFFF : (uint16_t)(1u << (voc_plays - 1));
                    for (int key = 0; key < 128 && nk < fx::VOC_VOICES; ++key) if (g_sounding[key].load(std::memory_order_relaxed) & chmask) keys[nk++] = key;
                    if (nk > 0) voc_fed = true;
                } else if ((voc_carrier == 3 || voc_carrier == 1 || voc_carrier == 2) && g_mod_buf[voc_src].size() >= 2 * (size_t)frameCount) {     // whisper, or a carrier that follows the voice: runs while the voice is loud enough to hear
                    for (ma_uint32 i = 0; i < 2 * frameCount; i += 8) if (std::fabs(g_mod_buf[voc_src][i]) > 0.0005f) { voc_fed = true;  break; }
                }
                g_voc_gen.set_notes(keys, nk);
                if (voc_fed) voc_tail = g_sample_rate / 2;
                if (voc_tail > 0) {
                    float* ret = aux_ret.data();
                    std::fill(ret, ret + 2 * (size_t)frameCount, 0.0f);
                    g_voc_gen.set_modulator(g_mod_buf[voc_src].size() >= 2 * (size_t)frameCount ? g_mod_buf[voc_src].data() : nullptr, (int)frameCount);
                    g_voc_gen.process(fx::GEN_VOCODER, vcp, voc_car.data(), ret, (int)frameCount);
                    if (!voc.mute) {
                        const float gl = voc.bal > 0.0f ? 1.0f - voc.bal : 1.0f, gr = voc.bal < 0.0f ? 1.0f + voc.bal : 1.0f;
                        for (ma_uint32 i = 0; i < frameCount; ++i) { out[2 * i] += ret[2 * i] * gl;  out[2 * i + 1] += ret[2 * i + 1] * gr; }
                    }
                    voc_tail -= (int)frameCount;
                    if (voc_tail <= 0) g_voc_gen.clear();
                }
            }
        }
        {   // the compensation: dry mix later by the longest latency, each plugin's return by what it lacks; with no plugin latency the rings are emptied
            pdc_dry.process(out, (int)frameCount, pdc_max);
            for (int k = 0; k < NUM_AUX; ++k) {
                if (pdc_max > 0 && fxc.aux[k].type == AUXT_PLUGIN && fxc.aux[k].active()) {
                    pdc_ret[k].process(pl_ret[k].data(), (int)frameCount, pdc_max - pdc_lat[k]);
                    for (ma_uint32 i = 0; i < 2 * frameCount; ++i) out[i] += pl_ret[k][i];
                } else pdc_ret[k].process(nullptr, 0, 0);
            }
        }
        g_eq.process(out, (int)frameCount);

        // Master volume / mute: applied here (not by the device) so the metronome below is not affected by it.
        // Ramped across the block so a volume change doesn't click.
        static float gain = -1.0f;
        const float target = g_master.load() * g_master_trim.load(std::memory_order_relaxed);
        if (gain < 0.0f) gain = target;
        if (gain != 1.0f || target != 1.0f)
            for (ma_uint32 i = 0; i < frameCount; ++i) {
                const float g = gain + (target - gain) * (float)(i + 1) / (float)frameCount;
                out[2 * i] *= g;  out[2 * i + 1] *= g;
            }
        gain = target;

        // Safety limiter: after the master gain, so turning the master up never clips. Before the metronome, which stays untouched.
        static Limiter limiter;
        const float lowest = limiter.process(out, (int)frameCount, g_limiter_on.load(), g_sample_rate);
        if (auto sink = g_out_sink.load()) sink(out, (int)frameCount, running);       // the bounce input: exactly what goes to the speakers (without the metronome)

        if (g_spec_idle.load(std::memory_order_relaxed) < 400) {          // the spectrum display is open: record the output (mono)
            g_spec_idle.fetch_add(1, std::memory_order_relaxed);
            uint32_t w = g_spec_w.load(std::memory_order_relaxed);
            for (ma_uint32 i = 0; i < frameCount; ++i) g_spec_ring[(w++) & (SPEC_RING - 1)].store(0.5f * (out[2 * i] + out[2 * i + 1]), std::memory_order_relaxed);
            g_spec_w.store(w, std::memory_order_release);
        }

        if (g_st_idle.load(std::memory_order_relaxed) < 400) {            // the phase view is open: record the output, left and right apart
            g_st_idle.fetch_add(1, std::memory_order_relaxed);
            uint32_t w = g_st_w.load(std::memory_order_relaxed);
            for (ma_uint32 i = 0; i < frameCount; ++i, ++w) {
                g_st_l[w & (ST_RING - 1)].store(out[2 * i], std::memory_order_relaxed);
                g_st_r[w & (ST_RING - 1)].store(out[2 * i + 1], std::memory_order_relaxed);
            }
            g_st_w.store(w, std::memory_order_release);
        }

        static loud::KWeight kw[2];
        static int kw_rate = 0, blk_n = 0;
        static double sum[2] = { 0, 0 };
        static float pk = 0.0f, tpk = 0.0f;
        static loud::TruePeak tp[2];
        static bool was_on = false;
        if (g_loud_idle.load(std::memory_order_relaxed) < 400) {          // the loudness display is open: measure the output in 100 ms blocks
            g_loud_idle.fetch_add(1, std::memory_order_relaxed);
            if (kw_rate != g_sample_rate) { kw_rate = g_sample_rate;  kw[0].design(kw_rate);  kw[1].design(kw_rate);  was_on = false; }
            if (!was_on) { kw[0].reset();  kw[1].reset();  blk_n = 0;  sum[0] = sum[1] = 0.0;  pk = tpk = 0.0f;  tp[0].reset();  tp[1].reset();  was_on = true; }
            const int blk_len = std::max(1, kw_rate / 10);
            uint32_t w = g_loud_w.load(std::memory_order_relaxed);
            const int lsrc = g_loud_src.load(std::memory_order_relaxed);
            const bool from_ch = lsrc >= 0;                                  // one channel: its sound from the tap (silence while the tap is still switching over)
            const bool ch_ok = from_ch && lsrc == g_cspec_src.load(std::memory_order_relaxed) && g_cspec_idle.load(std::memory_order_relaxed) < 400;
            const uint32_t cw = g_cspec_w.load(std::memory_order_relaxed) - (uint32_t)frameCount;
            for (ma_uint32 i = 0; i < frameCount; ++i) {
                float xl = out[2 * i], xr = out[2 * i + 1];
                if (from_ch) {
                    const uint32_t k = (cw + i) & (SPEC_RING - 1);
                    xl = ch_ok ? g_cst_l[k].load(std::memory_order_relaxed) : 0.0f;  xr = ch_ok ? g_cst_r[k].load(std::memory_order_relaxed) : 0.0f;
                }
                const double l = kw[0].run(xl), r = kw[1].run(xr);
                sum[0] += l * l;  sum[1] += r * r;
                pk = std::max(pk, std::max(std::fabs(xl), std::fabs(xr)));
                tpk = std::max(tpk, std::max(tp[0].push(xl), tp[1].push(xr)));
                if (++blk_n >= blk_len) {
                    const uint32_t k = w & (LOUD_RING - 1);
                    g_loud_l[k].store((float)(sum[0] / blk_n), std::memory_order_relaxed);
                    g_loud_r[k].store((float)(sum[1] / blk_n), std::memory_order_relaxed);
                    g_loud_pk[k].store(pk, std::memory_order_relaxed);
                    g_loud_tp[k].store(tpk, std::memory_order_relaxed);
                    ++w;
                    g_loud_w.store(w, std::memory_order_release);
                    blk_n = 0;  sum[0] = sum[1] = 0.0;  pk = tpk = 0.0f;
                }
            }
        } else was_on = false;                                           // the next time it starts afresh

        // Metronome: a short click on every beat, accented on beat 1 of the bar. Mixed after the master gain, so the
        // master volume and mute don't touch it (it has its own volume), and it isn't in the level meters.
        // Beats follow the tempo map. Inside the lock because the map may be edited as soon as the transport stops.
        static int64_t last_beat = -1;                  // the tick where the beat that last clicked started
        static int64_t beat_lo = -1, beat_hi = -1;       // the beat the song is in (ticks), and whether it is the first of its bar
        static bool    beat_first = false;
        static int click_pos = 1 << 30;                 // samples since the click started (huge = silent)
        static float click_hz = 1000.0f;
        static bool  click_acc = false;                 // the click is the first beat of the bar
        static int   click_len = 44100 / 25;           // set from the sound before it is used (below)
        static uint32_t click_rng = 12345u;
        static float click_prev = 0.0f;
        if (!running) {
            last_beat = -1;  beat_lo = beat_hi = -1;
        } else {
            const bool met = g_metronome.load();
            const float mv = g_metro_vol.load();
            const float amp = 0.30f * mv * mv;
            const int sound = g_metro_sound.load();
            static const int LEN_MS[4] = { 40, 70, 15, 60 };
            for (ma_uint32 i = 0; i < frameCount; ++i) {
                const int64_t tk = (int64_t)std::floor(tempo_ticks_d((double)(wrap_index >= 0 && (int)i >= wrap_index ? wrap_to + (int64_t)(i - wrap_index) : base + i)) + 1e-9);
                if (tk < beat_lo || tk >= beat_hi) {                 // another beat: its start, and whether it is beat 1 of its bar (the map says where bars are)
                    int64_t bar_s, bar_l;  int beat_l;
                    g_tsmap.bar_span(tk, bar_s, bar_l, beat_l);
                    beat_lo = bar_s + (tk - bar_s) / beat_l * beat_l;
                    beat_hi = std::min(beat_lo + beat_l, bar_s + bar_l);
                    beat_first = beat_lo == bar_s;
                }
                const int64_t beat = beat_lo;
                if (beat != last_beat) {
                    last_beat = beat;
                    click_pos = 0;
                    click_acc = beat_first;
                    click_hz = click_acc ? 1600.0f : 1000.0f;
                    click_len = g_sample_rate * LEN_MS[std::clamp(sound, 0, 3)] / 1000;
                }
                if (click_pos < click_len) {
                    if (met) {
                        const float t = (float)click_pos / g_sample_rate;
                        const float env = 1.0f - (float)click_pos / click_len;
                        click_rng = click_rng * 1664525u + 1013904223u;
                        const float noise = (float)(click_rng >> 8) / 8388608.0f - 1.0f;      // -1..1
                        const float hp = noise - click_prev;  click_prev = noise;             // crude high-pass: no rumble
                        float s;
                        switch (sound) {
                            case 1: {                                                          // wood block: two quickly dying tones
                                const float hz = click_acc ? 1000.0f : 700.0f;
                                s = 1.3f * amp * (std::sin(6.2831853f * hz * t) * std::exp(-t * 70.0f)
                                                  + 0.4f * std::sin(6.2831853f * hz * 2.4f * t) * std::exp(-t * 110.0f));
                                break; }
                            case 2:                                                            // click: a very short burst
                                s = 0.9f * amp * hp * env * env * env * (click_acc ? 1.0f : 0.6f);
                                break;
                            case 3:                                                            // hi-hat: noise, tighter on the off-beats
                                s = 0.9f * amp * hp * std::exp(-t * (click_acc ? 45.0f : 100.0f)) * (click_acc ? 1.0f : 0.65f);
                                break;
                            default:                                                           // beep
                                s = amp * env * env * std::sin(6.2831853f * click_hz * click_pos / g_sample_rate);
                        }
                        out[2 * i] += s;  out[2 * i + 1] += s;
                    }
                    ++click_pos;
                }
            }
        }

        const float fall = 0.92f;                       // meters: instant attack, slow fall, once per callback
        for (int c = 0; c < AUDIO_CHANNELS; ++c)
            for (int k = 0; k < 2; ++k) {
                const float v = std::max(peak[c][k], g_level[c][k].load() * fall);
                g_level[c][k] = v < 0.0005f ? 0.0f : v;  // snap to 0 so the UI can go idle again
            }

        {                                               // limiter meter: dB of reduction, falls like the level meters
            const float gr_db = lowest < 1.0f ? -20.0f * std::log10(lowest) : 0.0f;
            const float v = std::max(gr_db, g_limiter_gr.load() * fall);
            g_limiter_gr = v < 0.05f ? 0.0f : v;
        }

        {                                               // voice count for the Settings tab
            int total = 0;
            for (int c = 0; c < AUDIO_CHANNELS; ++c) total += sf_active_voice_count(g_sf[c]);
            g_voices = total;
        }

        float master_peak[2] = {0.0f, 0.0f};            // the master meter: what really leaves the program
        for (ma_uint32 i = 0; i < frameCount; ++i) {    // (after the master volume, mute and metronome)
            master_peak[0] = std::max(master_peak[0], std::fabs(out[2 * i]));
            master_peak[1] = std::max(master_peak[1], std::fabs(out[2 * i + 1]));
        }
        for (int k = 0; k < 2; ++k) {
            const float v = std::max(master_peak[k], g_master_level[k].load() * fall);
            g_master_level[k] = v < 0.0005f ? 0.0f : v;
        }
        if (running) g_song_pos = cur_pos;          // inside the lock, so Stop can't race with it
        g_stamp = std::chrono::steady_clock::now();     // every callback, so the stamp is fresh when the transport starts
        g_stamp_period = (int)frameCount;
    }

    double used   = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double budget = frameCount / (double)g_sample_rate;
    g_dsp_load = 0.9f * g_dsp_load.load() + 0.1f * (float)(used / budget);
    const float load = (float)(used / budget);
    g_dsp_peak = std::max(load, g_dsp_peak.load() * 0.995f);      // falls about 40% per second
    if (load > 1.0f) ++g_late_blocks;                             // took longer than the audio it made: a dropout risk
    // Where the slow blocks come from: the thread's own CPU time (the real work), the wait for the program's lock (the GUI thread held it), and the rest
    // (the system did not run the thread: other programs, CPU speed changes). Shown as a tip on the DSP bar.
    const float cpu = (float)((thread_cpu_seconds() - cpu0) / budget), wait = (float)(lock_wait / budget);
    g_dsp_cpu_peak = std::max(cpu, g_dsp_cpu_peak.load() * 0.995f);
    g_dsp_wait_peak = std::max(wait, g_dsp_wait_peak.load() * 0.995f);
}

std::string audio_device_info() { return g_device_info; }

bool audio_open() {
    if (g_sample_rate != 44100 && g_sample_rate != 48000) g_sample_rate = 44100;
    for (int k = 0; k < NUM_AUX; ++k) { g_aux_rev[k].set_rate((float)g_sample_rate);  g_aux_cho[k].set_rate((float)g_sample_rate);  g_aux_dly[k].set_rate((float)g_sample_rate);  g_aux_gen[k].set_rate((float)g_sample_rate); }     // before the audio runs: the delay lines are made here
    g_voc_gen.set_rate((float)g_sample_rate);
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format    = ma_format_f32;
    config.playback.channels  = 2;
    config.sampleRate         = g_sample_rate;
    config.dataCallback       = data_callback;
    config.periodSizeInFrames = (ma_uint32)std::clamp(g_audio_buffer.load(), 128, 2048);   // small = low latency, big = safer against CPU spikes (Settings)
    if (ma_device_init(nullptr, &config, &g_device) != MA_SUCCESS) return false;
    const double buf_frames = (double)g_device.playback.internalPeriodSizeInFrames * g_device.playback.internalPeriods;
    g_latency_ms = std::clamp((int)std::lround(1000.0 * buf_frames / std::max<ma_uint32>(1, g_device.playback.internalSampleRate)), 0, 250);
    g_device_buffer_ms = 1000.0 * buf_frames / std::max<ma_uint32>(1, g_device.playback.internalSampleRate);
    {
        char b[160];
        std::snprintf(b, sizeof b, "%s, %u x %u frames at %u Hz", ma_get_backend_name(g_device.pContext->backend),
                      (unsigned)g_device.playback.internalPeriods, (unsigned)g_device.playback.internalPeriodSizeInFrames, (unsigned)g_device.playback.internalSampleRate);
        g_device_info = b;
    }
    g_device_ready = true;
    return true;
}

bool audio_start() {
    return g_device_ready && ma_device_start(&g_device) == MA_SUCCESS;
}

void audio_close() {
    if (!g_device_ready) return;
    ma_device_uninit(&g_device);
    g_device_ready = false;
}

void audio_set_master_volume(float v) {
    g_master = std::clamp(v, 0.0f, 2.0f);       // picked up by the next audio callback
}
