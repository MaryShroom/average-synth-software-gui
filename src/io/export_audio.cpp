#include "export_audio.h"

#include "audio.h"
#include "clap_host.h"
#include "audiorec.h"
#include "flacenc.h"
#include "lossy.h"
#include "limiter.h"
#include "pdc.h"
#include "sidechain.h"
#include "resample.h"
#include "version.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <system_error>
#include <thread>
#include <vector>

#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {

constexpr int BLOCK = 256;                                  // frames per step, like the audio buffer: the vibrato is refreshed once per block
constexpr int64_t MAX_TAIL = 10 * (int64_t)EXPORT_ENGINE_RATE;     // render at most this long after the last event (a latched pedal can ring forever)
constexpr int   RENDER_CHUNK = 8;                           // frames per call of tsf_render_float (the live engine uses tsf's own block of 16)
constexpr float SILENCE = 1.0e-5f;                          // about -100 dBFS
constexpr float VIB_HZ_E = 5.5f, VIB_DEPTH_E = 0.5f;        // must match audio.cpp

struct Snapshot {
    std::vector<PlayEvent> events;                          // the whole song, sorted by frame, as playback would fire them
    struct Ch {
        int preset = 0;  float vol = 1.0f, pan = 0.0f;  bool mono = false;  int transpose = 0;  bool pitchfx = true;
        int tune = 0;  int bend_range = 2;  float mod = 0.0f;  float snd[4] = { 0, 0, 0, 0 };  float sfsend = 0.0f;  float expr = 1.0f;  float breath = 1.0f;  float bbr = 0.0f;  bool oneshot = false;  bool porta = false;  bool portalegato = false;  int custom_target[NUM_CUSTOM] = { 0, 0, 0, 0, 0, 0, 0, 0 };  bool custom_wide[NUM_CUSTOM] = {};  int portatime = 64;  float gain = 1.0f;  bool latch = false;  bool muted = false;  bool solo = false;
    } ch[AUDIO_CHANNELS];
    // The recorded audio takes (Rec 1, Rec 2). They are copied when the export starts (the data is shared, not copied) and resampled to the export
    // engine's rate by the worker (prep); they are added to the mix after the instruments, so they get the effects' equalizer, the master gain and the limiter.
    struct TakeIn { int64_t start = 0;  std::shared_ptr<const smp::Data> data;  int64_t offset = 0, frames = 0; };
    std::vector<TakeIn> takes_in[2];
    int   take_rate = 44100;                                // the rate the takes were read at (the playback rate)
    float take_level[2] = { 1.0f, 1.0f }, take_bal[2] = { 0.0f, 0.0f };
    bool  take_mute[2] = { false, false };
    bool  rec_solo_any = false;                             // Rec 1 / Rec 2 soloed: the 16 channels that are not soloed are silent too
    struct TakePrep { int64_t start = 0;  std::vector<float> pcm;  int channel = 0; };
    std::vector<TakePrep> prep;                             // made by the worker, read by render_pass
    int64_t take_end = 0;                                   // export frame where the last take ends
    std::string note;                                       // added to the "Exported ..." message
    std::shared_ptr<const smp::Data> pad_data[smp::SLOTS];  // the sample pads the recorded hits use, decoded at the export rate
    float pad_send[smp::SLOTS][4] = {};  float pad_level = 1.0f;   // their sends, and the Pads strip's level (0 when muted, or when something else is soloed)
    float master_gain = 1.0f;
    int64_t lead_frames = 0, tail_frames = 0;               // silence added before the song and after its end (the project's delay start / end)
    FxSettings fx;                                          // the aux buses, equalizer (see audio.h)
    size_t pdc_lat[NUM_AUX] = {};  size_t pdc_max = 0;     // plugin delay compensation (see pdc.h): each plugin's latency in frames of the export, and the longest one (0 = off)
    mutable ClapFxPtr clap_fx[NUM_AUX];                     // the CLAP plugin of each aux (own instances, made on the GUI thread, with the plugin's saved state)
    float send[AUDIO_CHANNELS][NUM_AUX] = {};               // each channel's amount for each aux bus
    bool  send_pre[AUDIO_CHANNELS][NUM_AUX] = {};           // ... and whether it is taken before the channel's fader
    float rec_send[2][NUM_AUX] = {};                        // the same for Rec 1 / Rec 2
    bool  rec_send_pre[2][NUM_AUX] = {};
    std::vector<std::pair<int64_t, double>> quarter_s;      // the delay's tempo sync: from this export frame on, a quarter note lasts this many seconds (one entry per tempo point)
    bool  limiter = true;
    int   max_voices = MAX_VOICES_DEFAULT;
    AudioExportOptions opt;
    fs::path path;
    int   passes = 1;
    SfInst*  sf[2][AUDIO_CHANNELS] = {};                       // working copies, one set per pass. Made and closed on the GUI thread: the
                                                            // sample data is shared and counted, and a soundfont switch closes too.
};

// ---------------------------------------------------------------- the .wav file

class WavWriter {
public:
    bool open(const fs::path& path, WavFormat fmt, int rate) {
        fmt_ = fmt;  rate_ = rate;
        f_ = std::fopen(path.c_str(), "wb");
        if (!f_) return false;
        header(0);
        return !std::ferror(f_);
    }
    // Writes interleaved stereo, every sample times `gain`. False on a write error or when the file would pass 4 GB.
    bool write(const float* in, int frames, float gain) {
        const int bps = bytes_per_sample();
        buf_.resize((size_t)frames * 2 * bps);
        unsigned char* p = buf_.data();
        for (int i = 0; i < frames * 2; ++i) {
            const float x = in[i] * gain;
            if (fmt_ == WavFormat::FLOAT32) {
                std::memcpy(p, &x, 4);  p += 4;
            } else if (fmt_ == WavFormat::PCM24) {
                const int v = (int)std::lrintf(std::clamp(x, -1.0f, 1.0f) * 8388607.0f);
                p[0] = (unsigned char)(v & 255);  p[1] = (unsigned char)((v >> 8) & 255);  p[2] = (unsigned char)((v >> 16) & 255);  p += 3;
            } else {                                         // 16 bit with triangular dither of one step
                const float d = (rnd() - rnd()) * (1.0f / 32768.0f);
                const int v = (int)std::lrintf(std::clamp(x + d, -1.0f, 1.0f) * 32767.0f);
                p[0] = (unsigned char)(v & 255);  p[1] = (unsigned char)((v >> 8) & 255);  p += 2;
            }
        }
        data_ += buf_.size();
        if (data_ > 0xFFFFF000u) { too_big_ = true; return false; }
        return std::fwrite(buf_.data(), 1, buf_.size(), f_) == buf_.size();
    }
    bool too_big() const { return too_big_; }
    bool close(bool finish) {                                // finish: fix the sizes in the header
        if (!f_) return true;
        bool ok = true;
        if (finish) { ok = std::fseek(f_, 0, SEEK_SET) == 0; if (ok) header((uint32_t)data_); }
        ok = (std::fclose(f_) == 0) && ok;
        f_ = nullptr;
        return ok;
    }
    ~WavWriter() { if (f_) std::fclose(f_); }
private:
    int bytes_per_sample() const { return fmt_ == WavFormat::PCM16 ? 2 : fmt_ == WavFormat::PCM24 ? 3 : 4; }
    float rnd() { seed_ ^= seed_ << 13;  seed_ ^= seed_ >> 17;  seed_ ^= seed_ << 5;  return (float)(seed_ & 0xFFFFFF) / 16777216.0f; }
    void u32(uint32_t v) { unsigned char b[4] = { (unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24) }; std::fwrite(b, 1, 4, f_); }
    void u16(uint16_t v) { unsigned char b[2] = { (unsigned char)v, (unsigned char)(v >> 8) }; std::fwrite(b, 1, 2, f_); }
    void header(uint32_t data_bytes) {
        const bool fl = fmt_ == WavFormat::FLOAT32;
        const int bps = bytes_per_sample();
        const uint32_t frames = data_bytes / (uint32_t)(2 * bps);
        const uint32_t extra = fl ? 12 : 0;                  // the float format has a "fact" chunk
        std::fwrite("RIFF", 1, 4, f_);  u32(4 + 24 + extra + 8 + data_bytes + (data_bytes & 1));
        std::fwrite("WAVE", 1, 4, f_);
        std::fwrite("fmt ", 1, 4, f_);  u32(16);
        u16(fl ? 3 : 1);  u16(2);  u32((uint32_t)rate_);  u32((uint32_t)(rate_ * 2 * bps));  u16((uint16_t)(2 * bps));  u16((uint16_t)(8 * bps));
        if (fl) { std::fwrite("fact", 1, 4, f_);  u32(4);  u32(frames); }
        std::fwrite("data", 1, 4, f_);  u32(data_bytes);
    }
    std::FILE* f_ = nullptr;
    WavFormat fmt_ = WavFormat::PCM24;
    int rate_ = EXPORT_ENGINE_RATE;
    std::vector<unsigned char> buf_;
    uint64_t data_ = 0;
    uint32_t seed_ = 2463534242u;
    bool too_big_ = false;
};

// ---------------------------------------------------------------- the offline engine (mirrors data_callback in audio.cpp)

struct Sink {
    virtual ~Sink() = default;
    virtual bool put(const float* interleaved, int frames) = 0;     // false: stop (error)
};

// Converts the takes to the export engine's rate and places them on the export clock.
void prepare_takes(Snapshot& S) {
    S.prep.clear();  S.take_end = 0;
    for (int ch = 0; ch < 2; ++ch)
        for (const Snapshot::TakeIn& t : S.takes_in[ch]) {
            if (!t.data || t.data->frames() == 0) continue;
            const int64_t dn = (int64_t)t.data->frames(), off = std::clamp<int64_t>(t.offset, 0, dn), len = std::clamp<int64_t>(t.frames, 0, dn - off);
            if (len == 0) continue;
            Snapshot::TakePrep p;
            p.channel = ch;
            p.start = (int64_t)std::llround((double)t.start * (double)EXPORT_ENGINE_RATE / (double)S.take_rate);
            const float* src = t.data->pcm.data() + 2 * off;
            if (S.take_rate == EXPORT_ENGINE_RATE) p.pcm.assign(src, src + 2 * len);
            else {
                Resampler rs;
                rs.init(S.take_rate, EXPORT_ENGINE_RATE);
                p.pcm.reserve((size_t)((double)(2 * len) * (double)EXPORT_ENGINE_RATE / (double)S.take_rate) + 4096);
                auto emit = [&p](const float* o, int n) { p.pcm.insert(p.pcm.end(), o, o + 2 * (size_t)n);  return true; };
                rs.push(src, (int)len, emit);
                rs.finish(emit);
            }
            S.take_end = std::max(S.take_end, p.start + (int64_t)(p.pcm.size() / 2));
            S.prep.push_back(std::move(p));
        }
}

// Adds the takes' part of the block [pos0, pos0 + BLOCK) to `block`.
void mix_takes(const Snapshot& S, int64_t pos0, float* const* chblock) {       // chblock[ch]: that Rec channel's block (the takes are added there)
    constexpr int EDGE = 96;                                 // frames of fade at a take's start and end (as in the live engine)
    for (const Snapshot::TakePrep& t : S.prep) {
        const int ch = t.channel;
        float* block = chblock[ch];
        if (S.take_mute[ch]) continue;
        const int64_t n = (int64_t)(t.pcm.size() / 2);
        if (pos0 + BLOCK <= t.start || pos0 >= t.start + n) continue;
        const float gl = (S.take_bal[ch] > 0.0f ? 1.0f - S.take_bal[ch] : 1.0f);          // (the level is applied after the channel's equalizer, in render_pass)
        const float gr = (S.take_bal[ch] < 0.0f ? 1.0f + S.take_bal[ch] : 1.0f);
        for (int i = 0; i < BLOCK; ++i) {
            const int64_t k = pos0 + i - t.start;
            if (k < 0 || k >= n) continue;
            float g = 1.0f;
            if (k < EDGE) g = (float)k / (float)EDGE;
            else if (n - 1 - k < EDGE) g = (float)(n - 1 - k) / (float)EDGE;
            block[2 * i]     += t.pcm[2 * (size_t)k]     * gl * g;
            block[2 * i + 1] += t.pcm[2 * (size_t)k + 1] * gr * g;
        }
    }
}

// Renders the whole song with the working copies in `sf`. Returns false when cancelled or when the sink failed.
bool render_pass(const Snapshot& S, SfInst** sf, Sink& sink, std::atomic<bool>& cancel, std::atomic<float>& progress, float p0, float p1) {
    float breath[AUDIO_CHANNELS], bbr[AUDIO_CHANNELS];  bool porta[AUDIO_CHANNELS];  int portatime[AUDIO_CHANNELS];
    float sfs[AUDIO_CHANNELS], gainl[AUDIO_CHANNELS];           // the SF send trim and the gain now (the custom lanes can move them)
    float send_mul[AUDIO_CHANNELS][4];                          // what the custom lanes do to the sends (1 = the knobs as set)
    for (auto& r : send_mul) for (float& v : r) v = 1.0f;
    float send_lvl[AUDIO_CHANNELS][4];                          // what the custom level lanes say the sends are (< 0 = none)
    for (auto& r : send_lvl) for (float& v : r) v = -1.0f;
    float ret_trim[NUM_AUX] = { 1.0f, 1.0f, 1.0f, 1.0f }, pad_trim = 1.0f, master_trim = 1.0f, ret_prev[NUM_AUX] = { 1.0f, 1.0f, 1.0f, 1.0f }, master_prev = 1.0f;     // the custom lanes with a Return / Pads / Master target
    float vol[AUDIO_CHANNELS], expr[AUDIO_CHANNELS], pan[AUDIO_CHANNELS], bend[AUDIO_CHANNELS], mod[AUDIO_CHANNELS];
    float snd[AUDIO_CHANNELS][SND_COUNT];                       // the WASTE sound controllers
    bool play_sustain[AUDIO_CHANNELS];
    static_assert(AUDIO_CHANNELS == 16, "mute_gain below has 16 entries");
    float mute_gain[AUDIO_CHANNELS] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
    int8_t trans_applied[AUDIO_CHANNELS][128] = {};
    bool any_solo = false;

    float fader_gain[AUDIO_CHANNELS];                           // the fader (volume x expression, squared) is applied here, after the engine, like the live engine: a pre-fader send is taken before it
    auto apply_volume = [&](int c) { sf_channel_set_volume(sf[c], c, gainl[c]); };
    auto apply_pan    = [&](int c) { sf_channel_set_pan(sf[c], c, S.ch[c].mono ? 0.5f : 0.5f + 0.5f * pan[c]); };
    auto apply_sustain = [&](int c) { sf_channel_set_sustain(sf[c], c, (play_sustain[c] || S.ch[c].latch) ? 1 : 0); };

    for (int c = 0; c < AUDIO_CHANNELS; ++c) {
        const Snapshot::Ch& k = S.ch[c];
        sf_set_output(sf[c], EXPORT_ENGINE_RATE);
        if (!sf_set_max_voices(sf[c], S.max_voices)) return false;
        sf_channel_set_presetindex(sf[c], c, k.preset);
        vol[c] = k.vol;  expr[c] = k.expr;  breath[c] = k.breath;  bbr[c] = k.bbr;  porta[c] = k.porta;  portatime[c] = k.portatime;  pan[c] = k.pan;  bend[c] = 0.0f;  mod[c] = k.mod;  play_sustain[c] = false;      // as a stopped song has them
        for (int j = 0; j < 4; ++j) snd[c][j] = k.snd[j];
        sfs[c] = k.sfsend;  gainl[c] = k.gain;
        snd[c][SND_PRESSURE] = 0.0f;
        apply_volume(c);  apply_pan(c);  fader_gain[c] = vol[c] * expr[c] * breath[c] * vol[c] * expr[c] * breath[c];
        sf_channel_set_tuning(sf[c], c, k.tune / 100.0f);
        sf_channel_set_pitchrange(sf[c], c, (float)k.bend_range);
        sf_channel_set_oneshot(sf[c], c, k.oneshot);
        sf_channel_set_porta_legato(sf[c], c, k.portalegato);
        sf_channel_set_porta(sf[c], c, k.porta ? porta_seconds(k.portatime) : 0.0f);
        apply_sustain(c);
        any_solo = any_solo || k.solo;
    }
    any_solo = any_solo || S.rec_solo_any;
    constexpr float MUTE_STEP = 1.0f / (0.005f * (float)EXPORT_ENGINE_RATE);

    const std::vector<PlayEvent>& ev = S.events;
    const int64_t last_event = std::max(ev.empty() ? (int64_t)0 : ev.back().frame, S.take_end);      // (a take can go on after the last note)
    const int64_t cap_end = last_event + MAX_TAIL;
    size_t next = 0;
    float vib_phase = 0.0f;
    Limiter limiter;
    fx::Reverb aux_rev[NUM_AUX];  fx::Chorus aux_cho[NUM_AUX];  fx::Delay aux_dly[NUM_AUX];  fx::GenFx aux_gen_fx[NUM_AUX];  fx::Eq eq;      // the same effects as the live engine, with the settings the song has now
    int ex_rev = -1, ex_cho = -1;                           // the first active reverb / chorus aux: the soundfont's own sends go there
    for (int k = 0; k < NUM_AUX; ++k) {
        const AuxCfg& ac = S.fx.aux[k];
        aux_rev[k].set(ac.rev);  aux_cho[k].set(ac.cho);  aux_dly[k].set(ac.dly);  aux_gen_fx[k].set_rate((float)EXPORT_ENGINE_RATE);
        if (ac.active() && ac.type == AUXT_REVERB && ex_rev < 0) ex_rev = k;
        if (ac.active() && ac.type == AUXT_CHORUS && ex_cho < 0) ex_cho = k;
    }
    eq.set(S.fx.eq, (float)EXPORT_ENGINE_RATE);
    fx::Eq ch_eq[AUDIO_CHANNELS], ch_eq_wr[AUDIO_CHANNELS], ch_eq_wc[AUDIO_CHANNELS];       // _wr / _wc: the same equalizer for the soundfont's own reverb / chorus sends
    bool ch_eq_dirty[AUDIO_CHANNELS] = {};
    for (int c = 0; c < AUDIO_CHANNELS; ++c) { ch_eq[c].set(S.fx.ch_eq[c], (float)EXPORT_ENGINE_RATE);  ch_eq_wr[c].set(S.fx.ch_eq[c], (float)EXPORT_ENGINE_RATE);  ch_eq_wc[c].set(S.fx.ch_eq[c], (float)EXPORT_ENGINE_RATE); }
    fx::Eq rec_eq[2], aux_eq[NUM_AUX];
    for (int k = 0; k < NUM_AUX; ++k) aux_eq[k].set(S.fx.ch_eq[AUDIO_CHANNELS + 2 + k], (float)EXPORT_ENGINE_RATE);
    for (int a = 0; a < 2; ++a) rec_eq[a].set(S.fx.ch_eq[AUDIO_CHANNELS + a], (float)EXPORT_ENGINE_RATE);
    bool aux_used[NUM_AUX] = {};                            // some channel sends to it (so its tail has to be waited for)
    const bool sf_wet = g_sf_engine.load() == SF_ENGINE_OWN && g_waste_sendlvl.load() > 0 && (ex_rev >= 0 || ex_cho >= 0);   // WASTE: the soundfont's own sends
    for (int k = 0; k < NUM_AUX; ++k) {
        if (!S.fx.aux[k].active()) continue;
        for (int a = 0; a < 2; ++a) aux_used[k] = aux_used[k] || S.rec_send[a][k] > 0.0f;
        for (int c = 0; c < AUDIO_CHANNELS; ++c) aux_used[k] = aux_used[k] || S.send[c][k] > 0.0f;
        for (int c = 0; c < AUDIO_CHANNELS; ++c) for (int i = 0; i < NUM_CUSTOM; ++i) aux_used[k] = aux_used[k] || S.ch[c].custom_target[i] == CT_LVL1 + k;   // a level lane may bring the send in from nothing
    }
    if (sf_wet) { if (ex_rev >= 0) aux_used[ex_rev] = true;  if (ex_cho >= 0) aux_used[ex_cho] = true; }
    bool voc_dry_ch[AUDIO_CHANNELS] = {}, voc_dry_rec[2] = {};      // the vocoder unit (as in the live engine): DRY SOUND = Mute takes the voice and the channels its carrier uses out of the mix
    fx::GenFx voc_fx;  voc_fx.set_rate((float)EXPORT_ENGINE_RATE);
    const AuxCfg& voc = S.fx.voc;
    const float* vcp = voc.gen.v[fx::GEN_VOCODER];
    const bool voc_run = voc.active();
    const int voc_src = std::clamp((int)std::lround(vcp[0]), 0, 1), voc_tap = vcp[1] >= 0.5f ? 1 : 0;
    const int voc_carrier = std::clamp((int)std::lround(vcp[2]), 0, 3), voc_plays = std::clamp((int)std::lround(vcp[4]), 0, 16);
    const int voc_pitch = (voc_carrier == 1 || voc_carrier == 2) ? std::clamp((int)std::lround(vcp[3]), 0, 2) : 0;     // 0 = the carrier plays the keys, 1 / 2 = it follows the voice's pitch
    if (voc_run && !voc.mute && vcp[11] >= 0.5f) {
        voc_dry_rec[voc_src] = true;
        if (voc_carrier == 0 || (voc_carrier <= 2 && voc_pitch == 0)) for (int c = 0; c < AUDIO_CHANNELS; ++c) if (voc_plays == 0 || c == voc_plays - 1) voc_dry_ch[c] = true;     // (a carrier that follows the voice does not use the channels)
    }
    int voc_tail = 0;
    uint16_t snd_mask[128] = {};                            // per key: the channels holding it (the vocoder's own synth plays these)
    float dry_g[AUDIO_CHANNELS], rdry_g[2] = { 1.0f, 1.0f };
    for (float& g : dry_g) g = 1.0f;
    float dly_frames[NUM_AUX] = {};                         // a used delay's repeat time (frames): the end waits long enough for its next repeat
    auto quarter_s_at = [&](int64_t frame) {
        double q = 0.5;
        for (const auto& e : S.quarter_s) { if (e.first <= frame) q = e.second; else break; }
        return q;
    };
    auto quarters_at = [&](int64_t frame) {                 // the song position in quarter notes at a frame (for the LFOs that follow the tempo)
        double qs = 0.0, cur = 0.5;
        int64_t at = 0;
        for (const auto& e : S.quarter_s) {
            if (e.first <= 0) { cur = e.second;  continue; }
            if (e.first >= frame) break;
            qs += (double)(e.first - at) / (cur * (double)EXPORT_ENGINE_RATE);  at = e.first;  cur = e.second;
        }
        return qs + (double)(frame - at) / (cur * (double)EXPORT_ENGINE_RATE);
    };
    smp::Sampler pad_sampler;                               // the Pads channel's hits play through their own sampler (the samples are shared, not copied)
    bool pad_on = false;
    for (int sl = 0; sl < smp::SLOTS; ++sl) if (S.pad_data[sl]) {
        pad_sampler.set_data(sl, S.pad_data[sl]);
        pad_sampler.set_sends(sl, S.pad_send[sl][0], S.pad_send[sl][1], S.pad_send[sl][2], S.pad_send[sl][3]);
        pad_on = true;
        for (int k = 0; k < NUM_AUX; ++k) if (S.pad_send[sl][k] > 0.0f && S.fx.aux[k].active()) aux_used[k] = true;
    }
    int skip = Limiter::LOOKAHEAD + (int)S.pdc_max;         // the limiter delays the sound a little, the plugin compensation too: drop that much silence at the start
    pdc::Ring pdc_dry, pdc_ret[NUM_AUX];                    // the compensation: the dry mix is held back by the longest plugin latency, a plugin by what it lacks
    std::vector<float> pl_ret[NUM_AUX];
    int64_t pdc_after = 0;                                  // frames run since the song ended: the held-back end of the mix has to come out too
    if (S.pdc_max > 0) { pdc_dry.init(S.pdc_max + 1);  for (int k = 0; k < NUM_AUX; ++k) { pdc_ret[k].init(S.pdc_max + 1);  pl_ret[k].assign(2 * BLOCK, 0.0f); } }
    int64_t silent_run = 0;
    bool wind_down = false;                                 // the cap was reached: all sounds end, then we stop
    int wind_blocks = 0;

    static thread_local float sc_blk[sc::AUX0][2 * BLOCK], block[2 * BLOCK], scratch[2 * BLOCK], aux_bus[NUM_AUX][2 * BLOCK], aux_ret[2 * BLOCK], voc_car[2 * BLOCK], pre_blk[2 * BLOCK], rec_pre[2][2 * BLOCK], rec_blk[2][2 * BLOCK], rec_mod[2][2 * BLOCK], wet_r[2 * BLOCK], wet_c[2 * BLOCK];
    // delay start: silence before the song (the limiter's own delay is dropped from the first block below, so this is exact)
    std::fill(block, block + 2 * BLOCK, 0.0f);
    for (int64_t left = S.lead_frames; left > 0; ) {
        if (cancel.load()) return false;
        const int n = (int)std::min<int64_t>(left, BLOCK);
        if (!sink.put(block, n)) return false;
        left -= n;
    }
    for (int64_t pos0 = 0; ; pos0 += BLOCK) {
        if (cancel.load()) return false;

        vib_phase = std::fmod(vib_phase + 6.2831853f * VIB_HZ_E * (float)BLOCK / (float)EXPORT_ENGINE_RATE, 6.2831853f);
        const float vib = std::sin(vib_phase);
        for (int c = 0; c < AUDIO_CHANNELS; ++c) {
            int wheel = 8192;
            if (S.ch[c].pitchfx) {
                const float range = std::max(1.0f, sf_channel_get_pitchrange(sf[c], c));
                const float semis = bend[c] * range + mod[c] * VIB_DEPTH_E * vib;
                wheel = std::clamp(8192 + (int)std::lround(semis / range * 8192.0f), 0, 16383);
            }
            sf_channel_set_pitchwheel(sf[c], c, wheel);
            for (int j = 0; j < SND_COUNT; ++j) sf_channel_set_ctl(sf[c], c, j, j == SND_BRIGHT ? breath_dark(snd[c][j], breath[c], bbr[c]) : snd[c][j]);
        }

        std::fill(block, block + 2 * BLOCK, 0.0f);
        for (int a = 0; a < 2; ++a) std::fill(rec_mod[a], rec_mod[a] + 2 * BLOCK, 0.0f);
        for (int k = 0; k < NUM_AUX; ++k) std::fill(aux_bus[k], aux_bus[k] + 2 * BLOCK, 0.0f);
        bool sc_want[sc::COUNT] = {};                                                // side-chain sources (as live): copied while the mix is made
        for (int k = 0; k < NUM_AUX; ++k) {
            const AuxCfg& sa = S.fx.aux[k];
            if (sa.type == AUXT_PLUGIN && sa.active() && sa.sidechain > sc::NONE && sa.sidechain < sc::COUNT && sa.sidechain != sc::AUX0 + k) sc_want[sa.sidechain] = true;
        }
        for (int s = sc::CH0; s < sc::AUX0; ++s) std::fill(sc_blk[s], sc_blk[s] + 2 * BLOCK, 0.0f);
        std::fill(voc_car, voc_car + 2 * BLOCK, 0.0f);
        bool voc_fed = false;
        for (int done = 0; done < BLOCK; ) {
            int n = BLOCK - done;
            const int64_t pos = pos0 + done;
            while (next < ev.size() && ev[next].frame <= pos) {
                const PlayEvent& e = ev[next++];
                const int c = e.channel;
                if (e.ctl == PLAY_PAD) {                              // a recorded pad hit (same rules as the live engine)
                    const int slot = e.channel, mode = e.note;
                    if (slot >= 0 && slot < smp::SLOTS) {
                        const float g = (float)e.velocity / 1000.0f;
                        if (e.on) { if (!(mode == smp::LOOP && pad_sampler.state(slot) != smp::IDLE)) pad_sampler.press(slot, mode, g, -1); }
                        else if (mode == smp::LOOP) { if (pad_sampler.state(slot) != smp::IDLE) pad_sampler.press(slot, mode, g, -1); }
                        else pad_sampler.release(slot);
                    }
                    continue;
                }
                if (e.ctl >= 0) {
                    switch (e.ctl) {
                        case CTL_BEND:    bend[c] = std::clamp((float)(e.note - BEND_CENTER) / (float)BEND_CENTER, -1.0f, 1.0f); break;
                        case CTL_MOD:     mod[c]  = (float)std::clamp(e.note, 0, 127) / 127.0f;                                   break;
                        case CTL_SUSTAIN: play_sustain[c] = e.note >= 64;  apply_sustain(c);                                      break;
                        case CTL_VOLUME:  vol[c] = vol_from_value(e.note);  apply_volume(c);                                      break;
                        case CTL_EXPRESSION: expr[c] = vol_from_value(e.note);  apply_volume(c);                                  break;
                        case CTL_BREATH:     breath[c] = vol_from_value(e.note);  apply_volume(c);                                break;
                        case CTL_PORTA:      porta[c] = e.note >= 64;  sf_channel_set_porta(sf[c], c, porta[c] ? porta_seconds(portatime[c]) : 0.0f);   break;
                        case CTL_LEGATO:     sf_channel_set_porta_legato(sf[c], c, e.note >= 64);                              break;
                        case CTL_CUSTOM0: case CTL_CUSTOM1: case CTL_CUSTOM2: case CTL_CUSTOM3: case CTL_CUSTOM4: case CTL_CUSTOM5: case CTL_CUSTOM6: case CTL_CUSTOM7: {
                            const int t = S.ch[c].custom_target[e.ctl - CTL_CUSTOM0];
                            const float v = custom_norm(e.note, S.ch[c].custom_wide[e.ctl - CTL_CUSTOM0]);       // 0..127 (a 14 bit lane: in between the steps)
                            if (custom_is_send(t)) send_mul[c][t - CT_SEND1] = v / 127.0f;
                            else if (custom_is_lvl(t)) send_lvl[c][t - CT_LVL1] = v / 127.0f;
                            else if (custom_is_ret(t)) ret_trim[t - CT_RET1] = v / 127.0f;
                            else if (t == CT_PADS) pad_trim = v / 127.0f;
                            else if (t == CT_MASTER) master_trim = v / 127.0f;
                            else if (t >= CT_SND0 && t < CT_SFSEND) snd[c][t - CT_SND0] = snd_from_value(t - CT_SND0, v);
                            else if (t == CT_SFSEND) sfs[c] = snd_from_value(SND_BRIGHT, v);
                            else if (t == CT_GAIN)  { gainl[c] = gain_from_db(custom_gain_db(v));  apply_volume(c); }
                            else if (t == CT_TUNE)  sf_channel_set_tuning(sf[c], c, custom_tune_centsf(v) / 100.0f);
                            break; }
                        case CTL_PORTATIME:  portatime[c] = std::clamp(e.note, 0, 127);  sf_channel_set_porta(sf[c], c, porta[c] ? porta_seconds(portatime[c]) : 0.0f);   break;
                        case CTL_PAN:     pan[c] = pan_from_value(e.note);  apply_pan(c);                                         break;
                        case CTL_BRIGHT: case CTL_RESONANCE: case CTL_RELEASE: case CTL_ATTACK: case CTL_PRESSURE:
                            snd[c][e.ctl - CTL_BRIGHT] = snd_from_value(e.ctl - CTL_BRIGHT, e.note);                                  break;
                        default: break;
                    }
                } else if (e.on) {
                    const int tr = S.ch[c].transpose;
                    const int key = e.note + tr;
                    trans_applied[c][e.note] = (int8_t)tr;
                    if (key >= 0 && key <= 127) { sf_channel_note_on(sf[c], c, key, e.velocity);  snd_mask[key] |= (uint16_t)(1u << c); }
                } else {
                    const int key = e.note + trans_applied[c][e.note];
                    if (key >= 0 && key <= 127) { sf_channel_note_off(sf[c], c, key);  snd_mask[key] &= (uint16_t)~(1u << c); }
                }
            }
            if (next < ev.size()) n = (int)std::min<int64_t>(n, ev[next].frame - pos);

            float* dst = block + 2 * (size_t)done;
            for (int c = 0; c < AUDIO_CHANNELS; ++c) {
                const bool silent = S.ch[c].muted || (any_solo && !S.ch[c].solo);
                const float mute_target = silent ? 0.0f : 1.0f;
                if (sf_active_voice_count(sf[c]) == 0) { mute_gain[c] = mute_target; if (ch_eq_dirty[c]) { ch_eq[c].clear();  ch_eq_wr[c].clear();  ch_eq_wc[c].clear();  ch_eq_dirty[c] = false; } continue; }
                if (sf_wet) { std::fill(wet_r, wet_r + 2 * (size_t)n, 0.0f);  std::fill(wet_c, wet_c + 2 * (size_t)n, 0.0f); }
                bool wet = false;
                for (int o = 0; o < n; o += RENDER_CHUNK) {     // tsf holds its envelopes constant inside one call: small calls make smooth fades (no clicks)
                    const int m = std::min(RENDER_CHUNK, n - o);
                    if (sf_wet) wet = sf_render_sends(sf[c], scratch + 2 * o, m, ex_rev >= 0 ? wet_r + 2 * o : nullptr, ex_cho >= 0 ? wet_c + 2 * o : nullptr) || wet;
                    else sf_render_float(sf[c], scratch + 2 * o, m, 0);
                }
                if (S.ch[c].mono) {
                    for (int i = 0; i < n; ++i) { const float m = 0.5f * (scratch[2 * i] + scratch[2 * i + 1]); scratch[2 * i] = scratch[2 * i + 1] = m; }
                    if (wet) for (int i = 0; i < n; ++i) {
                        float m = 0.5f * (wet_r[2 * i] + wet_r[2 * i + 1]);  wet_r[2 * i] = wet_r[2 * i + 1] = m;
                        m = 0.5f * (wet_c[2 * i] + wet_c[2 * i + 1]);  wet_c[2 * i] = wet_c[2 * i + 1] = m;
                    }
                }
                if (wet) {                                                  // the soundfont's own sends: the channel's trim, then its equalizer, like live
                    const float tw = std::clamp(1.0f + sfs[c], 0.0f, 2.0f);
                    if (tw != 1.0f) for (int i = 0; i < 2 * n; ++i) { wet_r[i] *= tw;  wet_c[i] *= tw; }
                    if (ch_eq[c].active()) { ch_eq_wr[c].process(wet_r, n);  ch_eq_wc[c].process(wet_c, n);  ch_eq_dirty[c] = true; }
                }
                if (ch_eq[c].active()) { ch_eq[c].process(scratch, n);  ch_eq_dirty[c] = true; }
                bool have_pre = false;                                       // a pre-fader send: keep the sound before the fader
                for (int k = 0; k < NUM_AUX && !have_pre; ++k) have_pre = S.fx.aux[k].active() && S.send_pre[c][k] && send_eff(S.send[c][k], send_mul[c][k], send_lvl[c][k]) > 0.0f;
                const bool vcar = voc_run && voc_carrier == 0 && (voc_plays == 0 || c == voc_plays - 1);
                if (vcar && voc_tap == 0) have_pre = true;
                if (have_pre) std::copy(scratch, scratch + 2 * (size_t)n, pre_blk);
                {
                    const float fv = vol[c] * expr[c] * breath[c], ft = fv * fv, g0 = fader_gain[c], dg = (ft - g0) / (float)n;
                    if (g0 != 1.0f || ft != 1.0f) for (int i = 0; i < n; ++i) {
                        const float g = g0 + dg * (float)(i + 1);
                        scratch[2 * i] *= g;  scratch[2 * i + 1] *= g;
                        if (wet) { wet_r[2 * i] *= g;  wet_r[2 * i + 1] *= g;  wet_c[2 * i] *= g;  wet_c[2 * i + 1] *= g; }
                    }
                    fader_gain[c] = ft;
                }
                if (mute_gain[c] == 1.0f && mute_target == 1.0f) {
                } else if (mute_gain[c] == 0.0f && mute_target == 0.0f) {
                    continue;
                } else {
                    float mg = mute_gain[c];
                    for (int i = 0; i < n; ++i) {
                        mute_gain[c] += std::clamp(mute_target - mute_gain[c], -MUTE_STEP, MUTE_STEP);
                        scratch[2 * i] *= mute_gain[c];  scratch[2 * i + 1] *= mute_gain[c];
                        if (have_pre) { pre_blk[2 * i] *= mute_gain[c];  pre_blk[2 * i + 1] *= mute_gain[c]; }
                        if (wet) { mg += std::clamp(mute_target - mg, -MUTE_STEP, MUTE_STEP);  wet_r[2 * i] *= mg;  wet_r[2 * i + 1] *= mg;  wet_c[2 * i] *= mg;  wet_c[2 * i + 1] *= mg; }
                    }
                }
                if (wet) {                                                    // the soundfont's own sends (WASTE)
                    if (ex_rev >= 0) for (int i = 0; i < 2 * n; ++i) aux_bus[ex_rev][2 * (size_t)done + i] += wet_r[i];
                    if (ex_cho >= 0) for (int i = 0; i < 2 * n; ++i) aux_bus[ex_cho][2 * (size_t)done + i] += wet_c[i];
                }
                if (sc_want[sc::CH0 + c]) std::copy(scratch, scratch + 2 * (size_t)n, sc_blk[sc::CH0 + c] + 2 * (size_t)done);
                if (vcar) { const float* src = (voc_tap == 0 && have_pre) ? pre_blk : scratch;  voc_fed = true;  for (int i = 0; i < 2 * n; ++i) voc_car[2 * (size_t)done + i] += src[i]; }
                if (dry_g[c] == 1.0f && !voc_dry_ch[c]) { for (int i = 0; i < n; ++i) { dst[2 * i] += scratch[2 * i];  dst[2 * i + 1] += scratch[2 * i + 1]; } }
                else { const float dt = voc_dry_ch[c] ? 0.0f : 1.0f;  for (int i = 0; i < n; ++i) { dry_g[c] += std::clamp(dt - dry_g[c], -MUTE_STEP, MUTE_STEP);  dst[2 * i] += scratch[2 * i] * dry_g[c];  dst[2 * i + 1] += scratch[2 * i + 1] * dry_g[c]; } }
                for (int k = 0; k < NUM_AUX; ++k) {                           // the channel's own sends: after the fader, or before it (pre)
                    const float s = S.fx.aux[k].active() ? send_eff(S.send[c][k], send_mul[c][k], send_lvl[c][k]) : 0.0f;
                    if (s <= 0.0f) continue;
                    const float* src = (have_pre && S.send_pre[c][k]) ? pre_blk : scratch;
                    for (int i = 0; i < 2 * n; ++i) aux_bus[k][2 * (size_t)done + i] += src[i] * s;
                }
            }
            if (pad_on) {                                                          // the sample pads: into the mix and (their own sends) into the aux buses
                float* pb[NUM_AUX];
                for (int k = 0; k < NUM_AUX; ++k) pb[k] = S.fx.aux[k].active() ? aux_bus[k] + 2 * (size_t)done : nullptr;
                bool fed[NUM_AUX] = {};
                if (sc_want[sc::PADS]) std::copy(dst, dst + 2 * (size_t)n, sc_blk[sc::PADS] + 2 * (size_t)done);
                pad_sampler.render(dst, n, pos, true, pb, fed, S.pad_level * pad_trim);
                if (sc_want[sc::PADS]) for (int i = 0; i < 2 * n; ++i) sc_blk[sc::PADS][2 * (size_t)done + i] = dst[i] - sc_blk[sc::PADS][2 * (size_t)done + i];
            }
            done += n;
        }
        if (!S.prep.empty()) {                                                    // the audio takes: each Rec channel on its own, then its equalizer and sends, like in the live engine
            float* rb[2] = { rec_blk[0], rec_blk[1] };
            for (int a = 0; a < 2; ++a) std::fill(rec_blk[a], rec_blk[a] + 2 * BLOCK, 0.0f);
            mix_takes(S, pos0, rb);
            for (int a = 0; a < 2; ++a) {
                if (rec_eq[a].active()) rec_eq[a].process(rec_blk[a], BLOCK);
                bool rec_has_pre = false;
                for (int k = 0; k < NUM_AUX && !rec_has_pre; ++k) rec_has_pre = S.fx.aux[k].active() && S.rec_send_pre[a][k] && S.rec_send[a][k] > 0.0f;
                if (rec_has_pre) std::copy(rec_blk[a], rec_blk[a] + 2 * BLOCK, rec_pre[a]);
                if (voc_tap == 0) std::copy(rec_blk[a], rec_blk[a] + 2 * BLOCK, rec_mod[a]);                // the voice for the vocoder: after the equalizer, before the level (FADER = Pre)
                if (S.take_level[a] != 1.0f) for (int i = 0; i < 2 * BLOCK; ++i) rec_blk[a][i] *= S.take_level[a];     // the level (fader), after the equalizer
                if (voc_tap == 1) std::copy(rec_blk[a], rec_blk[a] + 2 * BLOCK, rec_mod[a]);                // FADER = Post
                if (sc_want[sc::REC0 + a]) std::copy(rec_blk[a], rec_blk[a] + 2 * BLOCK, sc_blk[sc::REC0 + a]);
                for (int k = 0; k < NUM_AUX; ++k) {
                    const float s = S.fx.aux[k].active() ? S.rec_send[a][k] : 0.0f;
                    if (s <= 0.0f) continue;
                    const float* src = (rec_has_pre && S.rec_send_pre[a][k]) ? rec_pre[a] : rec_blk[a];
                    for (int i = 0; i < 2 * BLOCK; ++i) aux_bus[k][i] += src[i] * s;
                }
                if (rdry_g[a] == 1.0f && !voc_dry_rec[a]) { for (int i = 0; i < 2 * BLOCK; ++i) block[i] += rec_blk[a][i]; }
                else { const float dt = voc_dry_rec[a] ? 0.0f : 1.0f;  for (int i = 0; i < BLOCK; ++i) { rdry_g[a] += std::clamp(dt - rdry_g[a], -MUTE_STEP, MUTE_STEP);  block[2 * i] += rec_blk[a][2 * i] * rdry_g[a];  block[2 * i + 1] += rec_blk[a][2 * i + 1] * rdry_g[a]; } }
            }
        }
        if (sc_want[sc::MIX]) std::copy(block, block + 2 * BLOCK, sc_blk[sc::MIX]);
        if (S.pdc_max > 0) for (int k = 0; k < NUM_AUX; ++k) std::fill(pl_ret[k].begin(), pl_ret[k].end(), 0.0f);
        for (int k = 0; k < NUM_AUX; ++k) {                                   // the effects' sound is added (through the return's mute and balance), then the equalizer, then the master gain
            if (!aux_used[k]) continue;
            const AuxCfg& ac = S.fx.aux[k];
            if (aux_gen(ac.type) == fx::GEN_VOCODER) continue;                       // (the vocoder is its own unit, below)
            std::fill(aux_ret, aux_ret + 2 * BLOCK, 0.0f);
            if (ac.type == AUXT_PLUGIN) {
                if (S.clap_fx[k]) {
                    const float* scp = nullptr;
                    if (ac.sidechain >= sc::CH0 && ac.sidechain < sc::AUX0) scp = sc_blk[ac.sidechain];
                    else if (ac.sidechain >= sc::AUX0 && ac.sidechain < sc::COUNT && ac.sidechain != sc::AUX0 + k) scp = aux_bus[ac.sidechain - sc::AUX0];
                    clap_run(*S.clap_fx[k], aux_bus[k], aux_ret, BLOCK, quarter_s_at(pos0) > 0.0 ? 60.0 / quarter_s_at(pos0) : 0.0, true, quarters_at(pos0), scp);
                }
            }
            else if (ac.type == AUXT_REVERB) aux_rev[k].process(aux_bus[k], aux_ret, BLOCK);
            else if (ac.type == AUXT_CHORUS) aux_cho[k].process(aux_bus[k], aux_ret, BLOCK);
            else if (aux_gen(ac.type) >= 0) {
                aux_gen_fx[k].set_beat(quarters_at(pos0), quarter_s_at(pos0));
                aux_gen_fx[k].process(aux_gen(ac.type), ac.gen.v[aux_gen(ac.type)], aux_bus[k], aux_ret, BLOCK);
            }
            else {
                const double dly_s = ac.dly.sync ? fx::delay_div_quarters(ac.dly.div) * quarter_s_at(pos0) : std::clamp(ac.dly.time_ms, 10.0f, 2000.0f) * 0.001;
                dly_frames[k] = (float)(dly_s * EXPORT_ENGINE_RATE);
                aux_dly[k].set_time(dly_frames[k]);
                aux_dly[k].process(aux_bus[k], aux_ret, BLOCK);
            }
            if (aux_eq[k].active()) aux_eq[k].process(aux_ret, BLOCK);
            if (!ac.mute) {
                const float gl = ac.bal > 0.0f ? 1.0f - ac.bal : 1.0f, gr = ac.bal < 0.0f ? 1.0f + ac.bal : 1.0f;
                const float rt = ret_trim[k], r0 = ret_prev[k];  ret_prev[k] = rt;                // (ramped across the block, like live)
                float* dst = (S.pdc_max > 0 && ac.type == AUXT_PLUGIN) ? pl_ret[k].data() : block;               // (a plugin's return waits for the compensation below)
                for (int i = 0; i < BLOCK; ++i) { const float rg = r0 + (rt - r0) * (float)(i + 1) / (float)BLOCK;  dst[2 * i] += aux_ret[2 * i] * gl * rg;  dst[2 * i + 1] += aux_ret[2 * i + 1] * gr * rg; }
            }
        }
        if (voc_run) {                                                            // the vocoder unit: voice = a Rec channel, carrier = channels' sound, a built-in synth or noise
            int keys[fx::VOC_VOICES], nk = 0;
            if ((voc_carrier == 1 || voc_carrier == 2) && voc_pitch == 0) {
                const uint16_t chmask = voc_plays == 0 ? (uint16_t)0xFFFF : (uint16_t)(1u << (voc_plays - 1));
                for (int key = 0; key < 128 && nk < fx::VOC_VOICES; ++key) if (snd_mask[key] & chmask) keys[nk++] = key;
                if (nk > 0) voc_fed = true;
            } else if (voc_carrier >= 1) {                                          // whisper, or a carrier that follows the voice
                for (int i = 0; i < 2 * BLOCK; i += 8) if (std::fabs(rec_mod[voc_src][i]) > 0.0005f) { voc_fed = true;  break; }
            }
            voc_fx.set_notes(keys, nk);
            if (voc_fed) voc_tail = EXPORT_ENGINE_RATE / 2;
            if (voc_tail > 0) {
                std::fill(aux_ret, aux_ret + 2 * BLOCK, 0.0f);
                voc_fx.set_modulator(rec_mod[voc_src], BLOCK);
                voc_fx.process(fx::GEN_VOCODER, vcp, voc_car, aux_ret, BLOCK);
                if (!voc.mute) {
                    const float gl = voc.bal > 0.0f ? 1.0f - voc.bal : 1.0f, gr = voc.bal < 0.0f ? 1.0f + voc.bal : 1.0f;
                    for (int i = 0; i < BLOCK; ++i) { block[2 * i] += aux_ret[2 * i] * gl;  block[2 * i + 1] += aux_ret[2 * i + 1] * gr; }
                }
                voc_tail -= BLOCK;
                if (voc_tail <= 0) voc_fx.clear();
            }
        }
        if (S.pdc_max > 0) {                                                      // plugin delay compensation (as live)
            pdc_dry.process(block, BLOCK, S.pdc_max);
            for (int k = 0; k < NUM_AUX; ++k) {
                if (S.fx.aux[k].type != AUXT_PLUGIN || !S.fx.aux[k].active()) continue;
                pdc_ret[k].process(pl_ret[k].data(), BLOCK, S.pdc_max - S.pdc_lat[k]);
                for (int i = 0; i < 2 * BLOCK; ++i) block[i] += pl_ret[k][(size_t)i];
            }
        }
        eq.process(block, BLOCK);

        float peak = 0.0f;
        {   const float m0 = master_prev, m1 = master_trim;  master_prev = m1;
            for (int i = 0; i < 2 * BLOCK; ++i) { const float mg = m0 + (m1 - m0) * (float)(i / 2 + 1) / (float)BLOCK;  block[i] *= S.master_gain * mg; peak = std::max(peak, std::fabs(block[i])); } }
        limiter.process(block, BLOCK, S.limiter, EXPORT_ENGINE_RATE);
        {
            const int drop = std::min(skip, BLOCK);
            skip -= drop;
            if (drop < BLOCK && !sink.put(block + 2 * drop, BLOCK - drop)) return false;
        }

        const int64_t end = pos0 + BLOCK;
        progress = p0 + (p1 - p0) * (float)std::min(0.99, (double)end / (double)(last_event + EXPORT_ENGINE_RATE));
        silent_run = peak < SILENCE ? silent_run + BLOCK : 0;
        if (wind_down) { if (++wind_blocks >= 3) break; continue; }
        if (next >= ev.size() && end >= S.take_end) {
            int voices = 0;
            for (int c = 0; c < AUDIO_CHANNELS; ++c) voices += sf_active_voice_count(sf[c]);
            if (pad_on) for (int sl = 0; sl < smp::SLOTS; ++sl) if (pad_sampler.state(sl) != smp::IDLE) ++voices;   // a sample pad still playing (a once pad at the very end, a loop nobody stopped)
            bool tails = false;                              // a reverb rings on after the last note, a delay repeats: wait until it is quiet (the chorus' tail is shorter than the silence below)
            int64_t silent_need = EXPORT_ENGINE_RATE / 4;    // (a delay is silent between its repeats: wait longer than one of them)
            for (int k = 0; k < NUM_AUX; ++k) if (aux_used[k] && S.fx.aux[k].type != AUXT_CHORUS) { tails = true;  if (S.fx.aux[k].type == AUXT_PLUGIN && S.clap_fx[k]) silent_need = std::max<int64_t>(silent_need, std::min<int64_t>(clap_tail_frames(*S.clap_fx[k]), 3 * (int64_t)EXPORT_ENGINE_RATE));  if (S.fx.aux[k].type == AUXT_DELAY) silent_need = std::max<int64_t>(silent_need, (int64_t)(1.5f * dly_frames[k])); }
            pdc_after += BLOCK;
            if (((voices == 0 && !tails) || silent_run >= silent_need) && pdc_after >= (int64_t)S.pdc_max) break;      // (the held-back end of the mix is let out first)
            if (end >= cap_end) {                           // still ringing (a latched pedal): end every sound with a short fade
                for (int c = 0; c < AUDIO_CHANNELS; ++c) sf_channel_sounds_off_all(sf[c], c);
                if (pad_on) pad_sampler.stop_all();
                wind_down = true;
            }
        }
    }
    // let the limiter's delayed frames out
    std::fill(block, block + 2 * BLOCK, 0.0f);
    limiter.process(block, Limiter::LOOKAHEAD, S.limiter, EXPORT_ENGINE_RATE);
    if (!sink.put(block, Limiter::LOOKAHEAD)) return false;
    std::fill(block, block + 2 * BLOCK, 0.0f);                          // (the flush above wrote the limiter's last frames into it)
    for (int64_t left = S.tail_frames; left > 0; ) {                    // delay end: silence after the last sound (and its reverb tail)
        if (cancel.load()) return false;
        const int n = (int)std::min<int64_t>(left, BLOCK);
        if (!sink.put(block, n)) return false;
        left -= n;
    }
    progress = p1;
    return true;
}

// Sits in front of another sink and converts the sample rate (the engine always renders at EXPORT_ENGINE_RATE).
struct ResampleSink : Sink {
    Sink& next;  Resampler rs;
    ResampleSink(Sink& n, int out_rate) : next(n) { rs.init(EXPORT_ENGINE_RATE, out_rate); }
    bool put(const float* in, int frames) override { return rs.push(in, frames, [this](const float* o, int n) { return next.put(o, n); }); }
    bool finish() { return rs.finish([this](const float* o, int n) { return next.put(o, n); }); }
};

struct PeakSink : Sink {
    float peak = 0.0f;
    bool put(const float* in, int frames) override { for (int i = 0; i < 2 * frames; ++i) peak = std::max(peak, std::fabs(in[i])); return true; }
};

struct FlacSink : Sink {
    flacenc::Writer* w; float gain;
    FlacSink(flacenc::Writer* wr, float g) : w(wr), gain(g) {}
    bool put(const float* in, int frames) override { return w->write(in, frames, gain); }
};

struct LossySink : Sink {
    lossy::Writer* w; float gain;
    LossySink(lossy::Writer* wr, float g) : w(wr), gain(g) {}
    bool put(const float* in, int frames) override { return w->write(in, frames, gain); }
};

struct WavSink : Sink {
    WavWriter* w; float gain;
    WavSink(WavWriter* wr, float g) : w(wr), gain(g) {}
    bool put(const float* in, int frames) override { return w->write(in, frames, gain); }
};

// ---------------------------------------------------------------- the job

std::unique_ptr<Snapshot> g_snap;                           // owned by the GUI thread; the worker reads it
std::thread        g_thread;
std::atomic<bool>  g_cancel{false};
std::atomic<bool>  g_finished{false};
std::atomic<float> g_progress{0.0f};
std::string        g_result;                                // written by the worker before g_finished is set
bool               g_result_ok = false;

fs::path part_path(const fs::path& p) { fs::path q = p; q += ".part"; return q; }

void worker() {
    (void)setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 10);          // the live audio thread always goes first
    Snapshot& S = *g_snap;
    prepare_takes(S);
    const fs::path part = part_path(S.path);
    std::string msg;
    bool ok = false;
    {
        float gain = 1.0f;
        bool alive = true;
        if (S.opt.normalize) {
            PeakSink ps;
            ResampleSink rps(ps, S.opt.sample_rate);                                  // the peak is measured in the file's own rate
            alive = render_pass(S, S.sf[0], rps, g_cancel, g_progress, 0.0f, 0.5f) && rps.finish();
            if (alive) {
                if (ps.peak > 1.0e-4f) gain = 0.891251f / ps.peak;                    // -1 dBFS
                else { msg = "The song is silent: nothing to export"; alive = false; }
            }
        }
        WavWriter w;
        flacenc::Writer fw;
        lossy::Writer lw;
        if (alive && S.opt.flac) {                                                    // tags: the file name as title, this program, today's date
            char date[16] = "";
            const std::time_t now = std::time(nullptr);
            std::tm tmv{};
            if (localtime_r(&now, &tmv)) std::strftime(date, sizeof date, "%Y-%m-%d", &tmv);
            std::vector<std::pair<std::string, std::string>> tags;
            tags.emplace_back("TITLE", S.path.stem().string());
            tags.emplace_back("ENCODER", std::string(APP_NAME) + " " + APP_VERSION);
            if (date[0]) tags.emplace_back("DATE", date);
            fw.set_tags(std::move(tags));
        }
        if (alive) {
            const bool opened = S.opt.lossy ? lw.open(S.opt.lossy, part.string(), S.opt.sample_rate, S.opt.kbps, S.path.stem().string(), std::string(APP_NAME) + " " + APP_VERSION)
                              : S.opt.flac ? fw.open(part, S.opt.format == WavFormat::PCM16 ? 16 : 24, S.opt.sample_rate)
                                           : w.open(part, S.opt.format, S.opt.sample_rate);
            if (!opened) { msg = "Could not write " + S.path.filename().string(); alive = false; }
        }
        if (alive) {
            const int pass = S.passes - 1;
            WavSink ws(&w, gain);
            FlacSink fs_(&fw, gain);
            LossySink ls_(&lw, gain);
            ResampleSink rws(S.opt.lossy ? static_cast<Sink&>(ls_) : S.opt.flac ? static_cast<Sink&>(fs_) : static_cast<Sink&>(ws), S.opt.sample_rate);
            alive = render_pass(S, S.sf[pass], rws, g_cancel, g_progress, S.opt.normalize ? 0.5f : 0.0f, 1.0f) && rws.finish();
            if (!alive && !g_cancel.load()) msg = (!S.opt.flac && !S.opt.lossy && w.too_big()) ? "The song is too long for a .wav file (4 GB limit)" : "Could not write " + S.path.filename().string() + " (disk full?)";
            ok = (S.opt.lossy ? lw.close(alive) : S.opt.flac ? fw.close(alive) : w.close(alive)) && alive;
            if (alive && !ok) msg = "Could not write " + S.path.filename().string();
        }
        std::error_code ec;
        if (ok) {
            fs::rename(part, S.path, ec);
            if (ec) { ok = false; msg = "Could not write " + S.path.filename().string(); }
        }
        if (!ok) fs::remove(part, ec);
        if (ok) msg = "Exported " + S.path.filename().string() + S.note;
        else if (g_cancel.load()) msg = "Export cancelled";
    }
    g_result = msg;
    g_result_ok = ok;
    g_finished = true;
}

void release_job() {
    if (g_thread.joinable()) g_thread.join();
    if (g_snap) {
        for (auto& set : g_snap->sf) for (auto& f : set) { if (f) sf_close(f); f = nullptr; }
        g_snap.reset();
    }
}

}  // namespace

bool audio_export_start(Synth& s, const fs::path& path_in, const AudioExportOptions& opt, std::string& msg) {
    if (g_snap) { msg = "An export is already running"; return false; }
    const int play_rate = g_sample_rate;                    // the rate the audio takes were read at
    RateScope export_rate(EXPORT_ENGINE_RATE);             // frames here are frames of the export engine, whatever the playback rate is
    SpeedScope file_speed(opt.speed);                      // the file follows its own song speed, never the practice speed of the box next to the BPM
    fs::path path = path_in;
    const char* want_ext = opt.lossy == 1 ? ".mp3" : opt.lossy == 2 ? ".ogg" : opt.flac ? ".flac" : ".wav";
    if (path.extension() != want_ext) path += want_ext;

    auto snap = std::make_unique<Snapshot>();
    snap->events = s.build_events();
    snap->events.erase(std::remove_if(snap->events.begin(), snap->events.end(), [](const PlayEvent& e) { return e.ctl == PLAY_END_MARK; }), snap->events.end());   // the export places the takes itself
    {   // the audio takes: only at the song's own speed (a take can't be stretched without changing its pitch)
        bool any_take = false;
        snap->rec_solo_any = arec::any_solo() || g_pad_solo.load();
        bool any_solo_all = snap->rec_solo_any;                                   // a solo anywhere (a channel or Rec 1 / Rec 2) silences what is not soloed
        for (int c = 0; c < AUDIO_CHANNELS; ++c) any_solo_all = any_solo_all || g_ch_solo[c].load();
        for (int ch = 0; ch < arec::CHANNELS; ++ch) {
            snap->take_level[ch] = arec::g_chan[ch].level;  snap->take_bal[ch] = arec::g_chan[ch].balance;
            snap->take_mute[ch] = arec::g_chan[ch].mute || (any_solo_all && !arec::g_chan[ch].solo);
            for (const arec::Take& t : arec::g_chan[ch].takes) if (t.data) any_take = true;
        }
        if (any_take && std::fabs(opt.speed - 1.0) > 1.0e-6) snap->note = " (the audio takes are not in it: they can't follow a song speed other than 100%)";
        else if (any_take) {
            snap->take_rate = play_rate;
            for (int ch = 0; ch < arec::CHANNELS; ++ch)
                for (const arec::Take& t : arec::g_chan[ch].takes) if (t.data) snap->takes_in[ch].push_back({ t.start, t.data, t.offset, t.frames });
        }
    }
    {   // the Pads channel: decode the samples the hits use at the export rate (a hit whose file is gone is silent)
        bool used[smp::SLOTS] = {};
        for (const PlayEvent& e : snap->events) if (e.ctl == PLAY_PAD && e.channel >= 0 && e.channel < smp::SLOTS) used[e.channel] = true;
        int missing = 0;
        for (int sl = 0; sl < smp::SLOTS; ++sl) {
            if (!used[sl]) continue;
            const Pad& p = s.pads.pad[sl / PAD_COUNT][sl % PAD_COUNT];
            if (p.type == PAD_SAMPLE) snap->pad_data[sl] = audio_sample_decode(p.path, EXPORT_ENGINE_RATE);
            if (!snap->pad_data[sl]) { ++missing;  continue; }
            snap->pad_send[sl][0] = p.send_rev;  snap->pad_send[sl][1] = p.send_cho;  snap->pad_send[sl][2] = p.send_x[0];  snap->pad_send[sl][3] = p.send_x[1];
        }
        const bool any_solo_p = snap->rec_solo_any || [&] { for (int c = 0; c < AUDIO_CHANNELS; ++c) if (g_ch_solo[c].load()) return true;  return false; }();
        snap->pad_level = (g_pad_mute.load() || (any_solo_p && !g_pad_solo.load())) ? 0.0f : g_pad_level.load();
        if (missing) snap->note += " (" + std::to_string(missing) + " pad sample file(s) not found: those hits are silent)";
    }
    if (snap->events.empty() && snap->takes_in[0].empty() && snap->takes_in[1].empty()) { msg = "Nothing recorded yet" + snap->note; return false; }
    if (s.master_db <= Synth::MASTER_DB_MIN) { msg = "The master volume is -inf dB: the file would be silent"; return false; }
    snap->master_gain = std::pow(10.0f, s.master_db / 20.0f);
    snap->limiter = g_limiter_on.load();
    snap->lead_frames = (int64_t)std::lround(std::clamp(g_export_delay_start.load(), 0.0f, EXPORT_DELAY_MAX) * (float)EXPORT_ENGINE_RATE);
    snap->tail_frames = (int64_t)std::lround(std::clamp(g_export_delay_end.load(), 0.0f, EXPORT_DELAY_MAX) * (float)EXPORT_ENGINE_RATE);
    fx_get(snap->fx);
    for (int k = 0; k < NUM_AUX; ++k) if (snap->fx.aux[k].type == AUXT_PLUGIN && snap->fx.aux[k].active()) {     // a plugin works offline on a copy of its own: same state, the export's rate
        std::string perr;
        snap->clap_fx[k] = clap_make(clap_slot_save(k), (double)EXPORT_ENGINE_RATE, perr);
        if (!snap->clap_fx[k]) snap->note += " (the plugin of Aux " + std::to_string(k + 1) + " could not start: " + perr + ")";
    }
    if (g_plugin_pdc.load()) {                                                       // plugin delay compensation: the latency each plugin has now, in frames of the export
        for (int k = 0; k < NUM_AUX; ++k) if (snap->clap_fx[k]) {
            snap->pdc_lat[k] = (size_t)std::lround(std::clamp(clap_slot_latency_ms(k), 0.0, 1000.0) * 0.001 * (double)EXPORT_ENGINE_RATE);
            snap->pdc_max = std::max(snap->pdc_max, snap->pdc_lat[k]);
        }
    }
    for (int a = 0; a < 2; ++a) for (int k = 0; k < NUM_AUX; ++k) { snap->rec_send[a][k] = g_rec_send[a][k].load();  snap->rec_send_pre[a][k] = g_rec_send_pre[a][k].load(); }
    for (int c = 0; c < AUDIO_CHANNELS; ++c) for (int k = 0; k < NUM_AUX; ++k) { snap->send[c][k] = g_ch_send[c][k].load();  snap->send_pre[c][k] = g_ch_send_pre[c][k].load(); }
    for (const TempoPoint& tp : g_tempo) {                                          // the delay's tempo sync (the scopes above make these frames of the export)
        const double f0 = tempo_frames_d((double)tp.tick);
        snap->quarter_s.push_back({ (int64_t)std::llround(f0), (tempo_frames_d((double)tp.tick + (double)PPQ) - f0) / (double)EXPORT_ENGINE_RATE });
    }
    snap->max_voices = g_max_voices.load();
    snap->opt = opt;
    if (opt.sample_rate != 44100 && opt.sample_rate != 48000 && opt.sample_rate != 88200 && opt.sample_rate != 96000) snap->opt.sample_rate = 44100;
    if (opt.lossy) {
        std::string why;
        if (!lossy::available(opt.lossy, &why)) { msg = why; return false; }
        snap->opt.kbps = std::clamp(opt.kbps, 64, 320);
        snap->opt.sample_rate = lossy::max_rate(snap->opt.sample_rate);                        // lossy files are at most 48 kHz
    }
    snap->path = path;
    snap->passes = opt.normalize ? 2 : 1;
    for (int c = 0; c < AUDIO_CHANNELS; ++c) {
        Snapshot::Ch& k = snap->ch[c];
        const Synth::ChannelCfg& cfg = s.ch[c];
        k.preset = cfg.preset;  k.vol = cfg.volume;  k.pan = cfg.pan;  k.mono = g_ch_mono[c].load();
        k.transpose = g_ch_transpose[c].load();  k.pitchfx = g_ch_pitchfx[c].load();
        k.tune = cfg.tune;  k.bend_range = cfg.bend_range;  k.mod = cfg.mod;  for (int j = 0; j < 4; ++j) k.snd[j] = cfg.snd[j];  k.sfsend = cfg.sfsend;  k.expr = cfg.expression;  k.breath = cfg.breath;  k.oneshot = cfg.oneshot;  k.bbr = cfg.breath_bright;  k.porta = cfg.porta;  k.portalegato = cfg.portalegato;  for (int j = 0; j < NUM_CUSTOM; ++j) { k.custom_target[j] = cfg.custom_target[j];  k.custom_wide[j] = cfg.custom_wide[j]; }  k.portatime = cfg.portatime;  k.gain = gain_from_db(cfg.gain_db);  k.latch = cfg.sustain;
        k.muted = g_ch_muted[c].load();  k.solo = g_ch_solo[c].load();
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);                                  // the instruments are being played by the audio thread
        for (int p = 0; p < snap->passes; ++p)
            for (int c = 0; c < AUDIO_CHANNELS; ++c) {
                snap->sf[p][c] = g_sf[c] ? sf_copy(g_sf[c]) : nullptr;
                if (snap->sf[p][c]) sf_set_offline(snap->sf[p][c], true);
                if (!snap->sf[p][c]) {
                    for (auto& set : snap->sf) for (auto& f : set) { if (f) sf_close(f); f = nullptr; }
                    msg = "No soundfont loaded";
                    return false;
                }
            }
    }
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);

    g_cancel = false;
    g_finished = false;
    g_progress = 0.0f;
    g_result.clear();
    g_snap = std::move(snap);
    g_thread = std::thread(worker);
    msg = "Exporting " + path.filename().string() + " ...";
    return true;
}

bool  audio_export_running() { return g_snap != nullptr; }
float audio_export_progress() { return g_progress.load(); }
std::string audio_export_file() { return g_snap ? g_snap->path.filename().string() : std::string(); }
void  audio_export_cancel() { g_cancel = true; }

bool audio_export_poll(std::string& msg, bool& ok) {
    if (!g_snap || !g_finished.exchange(false)) return false;
    release_job();
    msg = g_result;
    ok = g_result_ok;
    return true;
}

void audio_export_shutdown() {
    if (!g_snap) return;
    g_cancel = true;
    release_job();
}
