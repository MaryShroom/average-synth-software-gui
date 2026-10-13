#include "audio.h"

#include <chrono>
#include <cmath>
#include <algorithm>

#define TSF_IMPLEMENTATION
#include "tsf.h"

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

tsf* g_sf[AUDIO_CHANNELS] = {};
std::atomic<float> g_level[AUDIO_CHANNELS][2];
std::mutex g_mutex;
std::atomic<int64_t> g_song_pos{0};
std::atomic<bool>    g_transport_running{false};
std::atomic<double>  g_bpm{120.0};
std::atomic<bool>    g_metronome{false};
std::vector<PlayEvent> g_events;
size_t g_next_event = 0;
std::atomic<bool>  g_playback_finished{false};
std::atomic<float> g_dsp_load{0.0f};
std::atomic<float> g_dsp_peak{0.0f};
std::atomic<int>   g_late_blocks{0};
std::atomic<bool>  g_ch_mono[AUDIO_CHANNELS];

std::atomic<int> g_latency_ms{20};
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
    return base + std::clamp<int64_t>((int64_t)(since * SAMPLE_RATE), 0, 2 * g_stamp_period);
}

// Swap soundfont at runtime
bool switch_soundfont(const std::string& path) {
    tsf* base = tsf_load_filename(path.c_str());
    if (!base) return false;
    if (tsf_get_presetcount(base) == 0) { tsf_close(base); return false; }

    tsf* fresh[AUDIO_CHANNELS];
    fresh[0] = base;
    for (int c = 1; c < AUDIO_CHANNELS; ++c) fresh[c] = tsf_copy(base);   // shares the sample data
    for (int c = 0; c < AUDIO_CHANNELS; ++c)
        tsf_set_output(fresh[c], TSF_STEREO_INTERLEAVED, SAMPLE_RATE, 0.0f);

    tsf* old[AUDIO_CHANNELS];
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (int c = 0; c < AUDIO_CHANNELS; ++c) { old[c] = g_sf[c]; g_sf[c] = fresh[c]; }
    }
    for (int c = 0; c < AUDIO_CHANNELS; ++c) if (old[c]) tsf_close(old[c]);
    return true;
}

void unload_soundfont() {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (auto& f : g_sf) { if (f) tsf_close(f); f = nullptr; }
}

bool meters_active() {
    for (auto& ch : g_level) for (auto& v : ch) if (v.load(std::memory_order_relaxed) > 0.0f) return true;
    return false;
}

static void data_callback(ma_device*, void* pOutput, const void*, ma_uint32 frameCount) {
    auto t0 = std::chrono::steady_clock::now();
    float* out = static_cast<float*>(pOutput);          // stereo interleaved: L R L R ...

    constexpr ma_uint32 MAX_CHUNK = 4096;
    static float scratch[2 * MAX_CHUNK];
    float peak[AUDIO_CHANNELS][2] = {};                 // loudest sample per channel in this callback
    bool running = false;
    int64_t base = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        std::fill(out, out + 2 * (size_t)frameCount, 0.0f);

        running = g_transport_running.load();
        base = g_song_pos.load();                       // position at the start of this callback

        for (ma_uint32 done = 0; done < frameCount; ) {
            ma_uint32 n = std::min<ma_uint32>(MAX_CHUNK, frameCount - done);

            if (running) {                              // fire due events, then render up to the next one
                const int64_t pos = base + done;
                while (g_next_event < g_events.size() && g_events[g_next_event].frame <= pos) {
                    const PlayEvent& e = g_events[g_next_event++];
                    if (e.on) {
                        tsf_channel_note_on(g_sf[e.channel], e.channel, e.note, e.velocity / 127.0f);
                        g_playing[e.note].fetch_or((uint16_t)(1u << e.channel));
                    } else {
                        tsf_channel_note_off(g_sf[e.channel], e.channel, e.note);
                        g_playing[e.note].fetch_and((uint16_t)~(1u << e.channel));
                    }
                    if (g_next_event == g_events.size()) g_playback_finished = true;
                }
                if (g_next_event < g_events.size())
                    n = (ma_uint32)std::min<int64_t>(n, g_events[g_next_event].frame - pos);   // always >= 1 here
            }

            float* dst = out + 2 * (size_t)done;
            for (int c = 0; c < AUDIO_CHANNELS; ++c) {
                if (tsf_active_voice_count(g_sf[c]) == 0) continue;      // idle channels cost almost nothing
                tsf_render_float(g_sf[c], scratch, (int)n, 0);
                if (g_ch_mono[c].load())                                   // per-channel downmix
                    for (ma_uint32 i = 0; i < n; ++i) {
                        const float m = 0.5f * (scratch[2 * i] + scratch[2 * i + 1]);
                        scratch[2 * i] = scratch[2 * i + 1] = m;
                    }
                for (ma_uint32 i = 0; i < n; ++i) {
                    const float l = scratch[2 * i], r = scratch[2 * i + 1];
                    peak[c][0] = std::max(peak[c][0], std::fabs(l));
                    peak[c][1] = std::max(peak[c][1], std::fabs(r));
                    dst[2 * i] += l;  dst[2 * i + 1] += r;
                }
            }
            done += n;
        }

        const float fall = 0.92f;                       // meters: instant attack, slow fall, once per callback
        for (int c = 0; c < AUDIO_CHANNELS; ++c)
            for (int k = 0; k < 2; ++k) {
                const float v = std::max(peak[c][k], g_level[c][k].load() * fall);
                g_level[c][k] = v < 0.0005f ? 0.0f : v;  // snap to 0 so the UI can go idle again
            }

        if (running) g_song_pos += frameCount;          // inside the lock, so Stop can't race with it
        g_stamp = std::chrono::steady_clock::now();     // every callback, so the stamp is fresh when the transport starts
        g_stamp_period = (int)frameCount;
    }

    // Metronome: a short click on every beat, accented on beat 1 of the bar. Mixed after the channels,
    // so it isn't in the level meters. The master volume and mute still apply.
    static int64_t last_beat = -1;
    static int click_pos = 1 << 30;                     // samples since the click started (huge = silent)
    static float click_hz = 1000.0f;
    if (!running) {
        last_beat = -1;
    } else {
        const bool met = g_metronome.load();
        const double spb = 60.0 * SAMPLE_RATE / g_bpm.load();           // frames per beat
        constexpr int CLICK_LEN = SAMPLE_RATE / 25;                     // 40 ms
        for (ma_uint32 i = 0; i < frameCount; ++i) {
            const int64_t beat = (int64_t)((base + i) / spb);
            if (beat != last_beat) {
                last_beat = beat;
                click_pos = 0;
                click_hz = (beat % BEATS_PER_BAR == 0) ? 1600.0f : 1000.0f;
            }
            if (click_pos < CLICK_LEN) {
                if (met) {
                    const float env = 1.0f - (float)click_pos / CLICK_LEN;
                    const float s = 0.25f * env * env * std::sin(6.2831853f * click_hz * click_pos / SAMPLE_RATE);
                    out[2 * i] += s;  out[2 * i + 1] += s;
                }
                ++click_pos;
            }
        }
    }

    double used   = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double budget = frameCount / (double)SAMPLE_RATE;
    g_dsp_load = 0.9f * g_dsp_load.load() + 0.1f * (float)(used / budget);
    const float load = (float)(used / budget);
    g_dsp_peak = std::max(load, g_dsp_peak.load() * 0.995f);      // falls about 40% per second
    if (load > 1.0f) ++g_late_blocks;                             // took longer than the audio it made: a dropout risk
}

bool audio_open() {
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format    = ma_format_f32;
    config.playback.channels  = 2;
    config.sampleRate         = SAMPLE_RATE;
    config.dataCallback       = data_callback;
    config.periodSizeInFrames = 256;          // lower latency
    if (ma_device_init(nullptr, &config, &g_device) != MA_SUCCESS) return false;
    const double buf_frames = (double)g_device.playback.internalPeriodSizeInFrames * g_device.playback.internalPeriods;
    g_latency_ms = std::clamp((int)std::lround(1000.0 * buf_frames / std::max<ma_uint32>(1, g_device.playback.internalSampleRate)), 0, 250);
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
    if (g_device_ready) ma_device_set_master_volume(&g_device, v);
}
