#include "audio.h"

#include <chrono>

#define TSF_IMPLEMENTATION
#include "tsf.h"

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

tsf* g_sf = nullptr;
std::mutex g_mutex;
std::atomic<float> g_dsp_load{0.0f};
std::atomic<bool>  g_mono{false};

static ma_device g_device;
static bool g_device_ready = false;

// Swap soundfont at runtime
bool switch_soundfont(const std::string& path) {
    tsf* fresh = tsf_load_filename(path.c_str());
    if (!fresh) return false;
    if (tsf_get_presetcount(fresh) == 0) {
        tsf_close(fresh);
        return false;
    }
    tsf_set_output(fresh, TSF_STEREO_INTERLEAVED, SAMPLE_RATE, 0.0f);

    tsf* old;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        old = g_sf;
        g_sf = fresh;
    }
    if (old) tsf_close(old);                 // null on the very first load
    return true;
}

void unload_soundfont() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_sf) tsf_close(g_sf);
    g_sf = nullptr;
}

static void data_callback(ma_device*, void* pOutput, const void*, ma_uint32 frameCount) {
    auto t0 = std::chrono::steady_clock::now();
    float* out = static_cast<float*>(pOutput);          // stereo interleaved: L R L R ...
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        tsf_render_float(g_sf, out, (int)frameCount, 0);
    }
    if (g_mono.load()) {                                // downmix; 0.5 keeps the loudness equal to stereo centre
        for (ma_uint32 i = 0; i < frameCount; ++i) {
            const float m = (out[2 * i] + out[2 * i + 1]) * 0.5f;
            out[2 * i] = out[2 * i + 1] = m;
        }
    }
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
