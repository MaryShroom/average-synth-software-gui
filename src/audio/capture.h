#pragma once
// Audio input: lists the capture devices (a microphone, a line-in, or a "monitor" of another program's sound) and records one of them to a
// .wav file (24-bit stereo at the program's sample rate; a mono microphone is copied to both sides). The program records through
// AudioCapture; nothing here touches the synth or the output device. Needs miniaudio.h to be included (with its implementation) by the program.
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct CaptureDevice {
    std::string name;
    bool is_default = false;
    bool is_monitor = false;        // the sound system's name says it is the sound of an output ("Monitor of ...", "loopback")
};

// A fresh list of the capture devices (index 0.. is what AudioCapture::open takes). Empty when there is no input or the sound system has none.
std::vector<CaptureDevice> capture_devices();
// The name of the sound system in use ("PulseAudio", "ALSA", ...), for a message; "" before the first call to capture_devices() / open().
std::string capture_backend_name();

struct CaptureImpl;

class AudioCapture {
public:
    AudioCapture();
    ~AudioCapture();
    AudioCapture(const AudioCapture&) = delete;
    AudioCapture& operator=(const AudioCapture&) = delete;

    // Opens (and starts) a device: dev = index in capture_devices(), -1 = the system's default. Levels work from now on; nothing is written yet.
    bool open(int dev, int sample_rate, std::string& err);
    void close();                                       // stops a recording too
    bool is_open() const;

    // Writes what comes in to a new .wav file until stop_file(). Returns false (with err) when the file can't be made.
    // format: 0 = 16-bit (with a little dither), 1 = 24-bit, 2 = 32-bit float (keeps peaks above full scale, as an effects chain can make).
    bool start_file(const std::string& path, std::string& err, int format = 1);
    // Finishes the file; returns the frames written (0 = nothing was recorded). `ok` is false if writing failed on the way.
    int64_t stop_file(bool* ok = nullptr);
    bool recording() const;

    int64_t frames_written() const;                     // frames in the file so far
    int64_t frames_dropped() const;                     // frames lost because the disk could not keep up (should stay 0)
    float   peak(int side) const;                       // 0..1, falls off by itself; updated while the device is open
    std::string info() const;                           // "PulseAudio, 2 x 441 frames at 44100 Hz"
    double  input_latency_ms() const;                   // the device's buffering: for the latency compensation of a recording
    std::string device_name() const;

private:
    std::unique_ptr<CaptureImpl> p_;
};
