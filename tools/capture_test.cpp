// A small program to try the audio input on its own (no synth, no window):
//   ./ASSCaptureTest                      lists the inputs
//   ./ASSCaptureTest <n|default> [seconds] [file.wav] [rate] [bits: 16 | 24 | 32 (float)]   records from input n (default = the system's), shows the level, writes the file
// ASS_CAPTURE_BACKEND=pulseaudio|alsa|jack|null picks the sound system.
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "../src/audio/capture.cpp"

#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv) {
    const auto devs = capture_devices();
    std::printf("Sound system: %s\n", capture_backend_name().c_str());
    if (devs.empty()) std::printf("No input devices found.\n");
    for (size_t i = 0; i < devs.size(); ++i)
        std::printf("  [%zu] %s%s%s\n", i, devs[i].name.c_str(), devs[i].is_default ? "  (default)" : "", devs[i].is_monitor ? "  (sound of an output)" : "");
    if (argc < 2) return devs.empty() ? 1 : 0;

    const int dev = std::string(argv[1]) == "default" ? -1 : std::atoi(argv[1]);
    const double secs = argc > 2 ? std::atof(argv[2]) : 3.0;
    const std::string path = argc > 3 ? argv[3] : "capture_test.wav";
    const int rate = argc > 4 ? std::atoi(argv[4]) : 44100;
    const int bits = argc > 5 ? std::atoi(argv[5]) : 24;
    AudioCapture cap;
    std::string err;
    if (!cap.open(dev, rate, err)) { std::printf("open failed: %s\n", err.c_str());  return 2; }
    std::printf("Opened: %s\n  %s\n  input buffering: %.1f ms\n", cap.device_name().c_str(), cap.info().c_str(), cap.input_latency_ms());
    if (!cap.start_file(path, err, bits == 16 ? 0 : bits == 32 ? 2 : 1)) { std::printf("file failed: %s\n", err.c_str());  return 3; }
    std::printf("Recording %.1f s to %s ...\n", secs, path.c_str());
    const auto t0 = std::chrono::steady_clock::now();
    float maxpk = 0.0f;
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < secs) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const float l = cap.peak(0), r = cap.peak(1);
        maxpk = std::max({ maxpk, l, r });
        const int n = (int)std::lround(std::max(l, r) * 40.0f);
        std::printf("\r  [%-40.*s]  L %.3f  R %.3f  written %lld  dropped %lld   ", n, "########################################", l, r,
                    (long long)cap.frames_written(), (long long)cap.frames_dropped());
        std::fflush(stdout);
    }
    bool ok = true;
    const int64_t frames = cap.stop_file(&ok);
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("\nDone: %lld frames = %.2f s of audio in %.2f s of waiting (they should match within about 0.1 s)\n", (long long)frames, frames / (double)rate, wall);
    std::printf("Dropped: %lld frames, write errors: %s, loudest level: %.3f\n", (long long)cap.frames_dropped(), ok ? "none" : "YES", maxpk);
    return ok && cap.frames_dropped() == 0 ? 0 : 4;
}
