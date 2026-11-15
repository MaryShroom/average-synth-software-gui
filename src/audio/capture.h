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

// ---- the sound of one program (PulseAudio, or PipeWire through pipewire-pulse; needs the tools pactl and parec, see capture_prog.h)
struct CaptureProgram {
    std::string key;                    // what is saved for a channel: "<program>|<media name>", or "<program>|*" = all streams of the program mixed
    bool present = true;                // false: not playing now (kept in the list because a channel has it picked)
    std::string label;                  // for the list: "Firefox - Playback"
    bool playing = true;                // false = paused
};
// The programs that play sound now. When none can be listed because the tools or the sound server are missing, *why says so (otherwise it is empty).
std::vector<CaptureProgram> capture_programs(std::string* why = nullptr);
std::string capture_program_label(const std::string& key);     // a saved key, for a name: "Firefox - Playback"

struct CaptureImpl;

class AudioCapture {
public:
    AudioCapture();
    ~AudioCapture();
    AudioCapture(const AudioCapture&) = delete;
    AudioCapture& operator=(const AudioCapture&) = delete;

    // Opens (and starts) a device: dev = index in capture_devices(), -1 = the system's default. Levels work from now on; nothing is written yet.
    bool open(int dev, int sample_rate, std::string& err);
    // A "virtual" input: no device; the program's own output is fed in with feed() (the bounce). Levels, the tap and recording work as for a device.
    bool open_virtual(int sample_rate, std::string& err);
    // The sound of one program (a key from capture_programs()): no device is opened. It records whatever that program plays; when it is not playing (yet, or any
    // more) a silence is recorded in its place, so a take stays in time, and it is picked up again when the program plays (a new song, a new tab).
    bool open_program(const std::string& key, int sample_rate, std::string& err);
    bool is_program() const;
    std::string program_state() const;                  // "Firefox - Playback" / "waiting for the app to play" / the reason it can't record
    bool is_virtual() const;
    void feed(const float* interleaved, uint32_t frames, bool record);   // the audio callback calls it (no waiting, no allocation); `record` = write it to the file (when one is being recorded)
    void close();                                       // stops a recording too
    void set_gain(float factor);                        // a gain on what comes in from a device (1 = none): the levels, the tap and the file get it (the bounce input ignores it); works while open
    float gain() const;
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

    // A live tap for the Visual tab (a display of the input before and during a recording). The device callback keeps the last samples only while
    // somebody asks (as the spectrum of the output does), so it costs nothing when nobody looks.
    void tap_get(float* left, float* right, int n);     // the last n frames (n <= 8192), oldest first; zeros until the first ones arrive
    // Copies the frames that came in since `cursor` (at most maxn); a cursor of 0xFFFFFFFF starts at the present. `gap` = frames were missed (too long since the last call).
    int  tap_since(uint32_t& cursor, float* left, float* right, int maxn, bool& gap);
    // Monitoring: the audio callback takes the live input (with its gain) from a small ring to play it. Only while somebody asks (every call
    // keeps it filled for a while), so it costs nothing otherwise. Returns false (and writes nothing) while there is nothing to play (a bounce input, a
    // device that is not open, the first moments); it keeps a small reserve so the two devices' different buffer sizes do not make gaps.
    bool monitor_read(float* interleaved, uint32_t frames);
    void tap_feed(const float* interleaved, uint32_t frames);   // what the device callback calls; a test may call it too

private:
    std::unique_ptr<CaptureImpl> p_;
};
