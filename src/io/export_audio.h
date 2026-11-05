// Export the song to a .wav, .flac, .mp3 or .ogg file. The song is rendered offline (faster than real time) on a background thread with its
// own copies of the 16 instruments, so playing, recording and editing can go on meanwhile. It sounds like playback:
// the same channel settings (instrument, volume, pan, mono, transpose, tune, bend range, modulation, sustain latch,
// mute and solo), the recorded notes and controllers, the master volume and the safety limiter. Not included: the
// metronome, and the master Mute (that is for listening).
#pragma once

#include <string>
#include "synth.h"

enum class WavFormat { PCM16 = 0, PCM24 = 1, FLOAT32 = 2 };

struct AudioExportOptions {
    WavFormat format = WavFormat::PCM24;
    int  sample_rate = 44100;    // 44100, 48000, 88200 or 96000: the engine renders at 44.1 kHz and the file is resampled (resample.h)
    bool flac = false;           // write a .flac (16 or 24 bit; 32-bit float becomes 24) instead of a .wav
    int  lossy = 0;              // 1 = .mp3, 2 = .ogg (Vorbis); written through libmp3lame / libvorbis when the system has them (lossy.h). Overrides flac
    int  kbps = 192;             // lossy: bit rate (MP3 constant, Vorbis nominal)
    double speed = 1.0;          // song speed (0.25 .. 2.0): the file plays slower / faster, the pitch of the notes stays (like Playback speed)
    bool normalize = false;      // scale the whole file so its loudest sample is at -1 dBFS (renders twice)
};

// GUI thread. Takes a snapshot of the song and starts the job. False (and msg) when it can't start.
bool  audio_export_start(Synth& s, const fs::path& path, const AudioExportOptions& opt, std::string& msg);
bool  audio_export_running();                 // true from start until audio_export_poll() has returned the result
float audio_export_progress();                // 0..1
std::string audio_export_file();              // the file being written (for the progress box)
void  audio_export_cancel();                  // the file is not kept
// GUI thread, once per frame: true exactly once when a job has finished (ok = file written, msg = the text to show).
bool  audio_export_poll(std::string& msg, bool& ok);
void  audio_export_shutdown();                // cancels and waits; call before the soundfont is unloaded
