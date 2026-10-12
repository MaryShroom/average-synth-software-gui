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
std::atomic<float>   g_dsp_load{0.0f};
std::atomic<bool>    g_mono{false};

static ma_device g_device;
static bool g_device_ready = false;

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
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        std::fill(out, out + 2 * (size_t)frameCount, 0.0f);
        for (ma_uint32 done = 0; done < frameCount; done += MAX_CHUNK) {
            const int n = (int)std::min<ma_uint32>(MAX_CHUNK, frameCount - done);
            float* dst = out + 2 * (size_t)done;
            for (int c = 0; c < AUDIO_CHANNELS; ++c) {
                float pl = 0.0f, pr = 0.0f;
                if (tsf_active_voice_count(g_sf[c]) > 0) {        // idle channels cost almost nothing
                    tsf_render_float(g_sf[c], scratch, n, 0);
                    for (int i = 0; i < n; ++i) {
                        const float l = scratch[2 * i], r = scratch[2 * i + 1];
                        pl = std::max(pl, std::fabs(l));  pr = std::max(pr, std::fabs(r));
                        dst[2 * i] += l;  dst[2 * i + 1] += r;
                    }
                }
                const float fall = 0.92f;                          // instant attack, slow fall
                const float nl = std::max(pl, g_level[c][0].load() * fall);
                const float nr = std::max(pr, g_level[c][1].load() * fall);
                g_level[c][0] = nl < 0.0005f ? 0.0f : nl;          // snap to 0 so the UI can go idle again
                g_level[c][1] = nr < 0.0005f ? 0.0f : nr;
            }
        }
    }

    if (g_mono.load()) {                                // downmix; 0.5 keeps the loudness equal to stereo centre
        for (ma_uint32 i = 0; i < frameCount; ++i) {
            const float m = (out[2 * i] + out[2 * i + 1]) * 0.5f;
            out[2 * i] = out[2 * i + 1] = m;
        }
    }
    if (g_transport_running.load()) g_song_pos += frameCount;      // the audio clock drives the timeline
    double used   = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double budget = frameCount / (double)SAMPLE_RATE;
    g_dsp_load = 0.9f * g_dsp_load.load() + 0.1f * (float)(used / budget);   // smoothed
}

bool audio_open() {
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format    = ma_format_f32;
    config.playback.channels  = 2;
    config.sampleRate         = SAMPLE_RATE;
    config.dataCallback       = data_callback;
    config.periodSizeInFrames = 256;          // lower latency
    if (ma_device_init(nullptr, &config, &g_device) != MA_SUCCESS) return false;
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
