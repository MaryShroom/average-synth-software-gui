// The audio recording channels (Rec 1, Rec 2): the input of each, arming, recording takes beside the MIDI recording, the takes that play with
// the song, and what a project file keeps of them. GUI thread only (the audio thread plays the takes through audio_takes_set()).
//
//   - Arm a channel: its input opens and the level meter works. Rec (the transport's) then starts MIDI and audio together.
//   - A take is a .wav in the samples folder (24-bit stereo). It is placed on the song clock minus the latency: the output latency
//     (Settings > Latency compensation), the input's own buffering and the extra offset (Settings > Audio recording).
//   - Project file lines:  arec <ch> level=<0..2> balance=<-1..1> mute=<0/1>     atake <ch> <start frame> <file name, to the end of the line>
#pragma once

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <memory>
#include <string>
#include <vector>

#include "audio.h"
#include "capture.h"

namespace arec {

constexpr int CHANNELS = 2;

struct Take {
    std::string file;                                   // a name inside the samples folder
    int64_t start = 0;                                  // song-clock frame of the first sample
    int64_t frames = 0;                                 // the length that plays (a trimmed take is shorter than its file)
    int64_t offset = 0;                                 // frames of the file that are skipped at its start (a trimmed or split take)
    int64_t length = 0;                                 // frames that play from the offset; 0 = to the end of the file
    std::shared_ptr<const smp::Data> data;              // null when the file is missing or can't be read
    std::shared_ptr<const std::vector<float>> peaks;    // min, max (left + right) of each PEAK_BLOCK frames: the waveform lane draws from it
};
constexpr int PEAK_BLOCK = 128;
std::shared_ptr<const std::vector<float>> make_peaks(const smp::Data& d);   // min / max per PEAK_BLOCK frames, for the waveform lane
struct Chan {
    bool  armed = false;
    float level = 1.0f, balance = 0.0f;
    bool  mute = false;
    bool  solo = false;                                 // not saved (as the solo of the 16 channels)
    std::vector<Take> takes;
};
extern Chan g_chan[CHANNELS];

// ---- inputs
// The input name "@bounce" is not a device: the channel records the program's own output (after the master volume, the equalizer and the limiter;
// not the metronome), so a song with its effects, the other takes and the played pads can be recorded as a take. It starts and ends with the song.
extern const char* const BOUNCE_INPUT;
std::string input_label(const std::string& name);              // "Default input", "Program output (bounce)" or the device's name
bool is_bounce(int ch);                                         // the input of the channel is the program's output
// The input name "@app:<program>|<media name>" is the sound of ONE other application (PulseAudio, or PipeWire through pipewire-pulse; needs pactl and parec).
// While that application is not playing a silence is recorded, so the take stays in time; it is picked up again when it plays.
extern const char* const APP_INPUT_PREFIX;
bool is_app(int ch);                                            // the input of the channel is one application
bool is_app_name(const std::string& name);
const std::vector<CaptureProgram>& programs(bool refresh = false);   // the applications that play sound now
const std::string& programs_why();                              // "" or why the list is empty (the tools are missing, the sound server does not answer)
const std::vector<CaptureDevice>& devices(bool refresh = false);
int  device_index(const std::string& name);                     // index in devices() of a saved name (-1 = none found; "" is the default input)
std::string input_name(int ch);                                 // the saved choice ("" = the system's default input)
bool  monitor_read(int ch, float* interleaved, uint32_t frames);         // the audio callback: the live input of Rec ch (with its gain) to play; false = nothing now (not armed, the bounce input, ...)
constexpr float GAIN_DB_MIN = -12.0f, GAIN_DB_MAX = 36.0f;      // the input gain range (dB)
void  set_gain_db(int ch, float db);                            // the input gain: a boost for a quiet microphone; it is in what is recorded and in the meter (not for the bounce input); saved in the preferences
float gain_db(int ch);
void set_input(int ch, const std::string& name);                // saves the choice; reopens the input when armed
bool arm(int ch, bool on, std::string& err);                    // false (with err) when the input can't be opened; not while recording
bool is_open(int ch);
float peak(int ch, int side);                                   // the input level, 0..1
std::string input_info(int ch);                                 // "PulseAudio, 4 x 256 frames at 44100 Hz, 2 channels" ("" when closed)
double compensation_ms(int ch);                                 // what a take is moved earlier by: output latency + input buffering + the extra offset

// ---- the live input, for the Visual tab (a channel that is not armed gives silence)
void tap_get(int ch, float* left, float* right, int n);        // the last n frames (n <= 8192), left and right apart, oldest first
void tap_loudness(int ch, std::vector<LoudBlock>& out);        // the 100 ms blocks measured since the last call (as audio.h's loudness_poll)

// ---- a recording for the Sampler tab: the input of Rec ch is recorded into a new .wav in the samples folder, apart from the song
std::string sampler_start(int ch);                              // arms the input when needed and starts the file; "" or why not (not while the song records)
std::string sampler_stop(std::string& file, bool cancel = false);   // ends it: `file` = the name of the recorded file ("" = nothing / cancelled, the file is then deleted); returns "" or why it failed
int    sampler_channel();                                       // the Rec channel being recorded (-1 = none)
double sampler_seconds();                                       // how long it has recorded
bool   transport_recording();                                   // the song's recording is running
// ---- recording (called by the transport)
bool any_armed();
int64_t end_frame();                                            // the frame where the last take ends (0 without takes)
bool input_active();                                            // an armed input has a level to show (keeps the window redrawing)
bool recording();
// Starts the files of the armed channels at the same moment the MIDI recording starts (start_frame = the song clock then). Returns a message to
// show ("" = nothing to say), e.g. when a channel could not start. Armed channels are skipped (with a message) while the loop is on.
std::string begin(int64_t start_frame, bool loop_on);
void stop_files();                                              // the transport stopped: the files are finished, the takes are loaded in the background
// Every frame: takes whose file has been read are added and start to play. Returns a message to show ("" = none); `changed` = the project changed.
std::string poll(bool& changed);
bool loading();

// ---- takes and the project
void push();                                                    // sends the takes and the channel mix to the audio engine
int  remove_take(int ch, int idx);                              // takes one out of the project (its file stays on disk); returns the index to select next (-1 = none)
int  move_take(int ch, int idx, int64_t start);                 // new start frame (>= 0); the list stays sorted, returns the take's new index
// Undo / redo of the take list (moves, removals, relinks, renames): one step each. A step is saved by undo_mark() before the edit; remove_take,
// delete_takes, relink_take and rename_take do it themselves, move_take does not (a drag moves a take many times: mark once when it starts).
// A newly recorded take, a new project or an opened project empties both lists.
void undo_mark();
void undo_clear();
void undo_drop_last();                                          // the edit that was marked did not happen (Esc during a drag)
bool can_undo();
bool can_redo();
std::string undo();                                             // "" or the reason it could not be done
std::string redo();
std::string rename_take(int ch, int idx, const std::string& stem);   // renames the take's .wav in the samples folder (keeps the extension); "" or the reason it failed
// Cutting (non-destructive: the file is not touched, a take just plays a part of it; split takes share the one file in memory). Each is one undo step
// and returns "" or the reason it could not be done; `*sel` gets the index of the take to select afterwards.
std::string split_take(int ch, int idx, int64_t at, int* sel = nullptr);                  // at = a song-clock frame inside the take: it becomes two takes (the second selected)
std::string trim_take(int ch, int idx, int64_t new_start, int64_t new_end, int* sel = nullptr);   // the part of the file that plays, as song-clock frames (it may reach back out to what was cut off)
std::string move_take_to(int ch, int idx, int to, int* sel = nullptr);                    // the take goes to the other audio channel (Rec 1 <-> Rec 2), at the same time; one undo step
std::string reset_trim(int ch, int idx, int* sel = nullptr);                              // plays the whole file again, in place (the sound stays where it is on the song clock)
void delete_takes(int ch);                                      // the files stay on disk (they are in the samples folder)
bool take_missing(int ch, int idx);                             // a take of the project whose file has no sound (not found / unreadable / still loading)
int  missing_count();
int  reload_missing();                                          // reads the files of the missing takes again (e.g. after the .wav was put back); returns how many were queued. The result comes through poll()
std::string add_take(int ch, const std::filesystem::path& src, int64_t start);   // puts a sound file (WAV, FLAC, MP3) in as a take of Rec ch + 1 at this song-clock frame (one from elsewhere is copied into the samples folder); "" or the reason it failed. The take appears when the file is read (poll)
std::string relink_take(int ch, int idx, const std::filesystem::path& src);   // points a take at another file (one from elsewhere is copied into the samples folder); "" or the reason it failed
void set_solo(int ch, bool on);                                 // Rec 1 / Rec 2 solo (shared with the channels: the engine hears only the soloed ones)
bool any_solo();
void clear_all();                                               // new project
std::string to_text();                                          // the project file lines
struct Parsed {
    float level[CHANNELS] = { 1, 1 }, balance[CHANNELS] = { 0, 0 };  bool mute[CHANNELS] = { false, false };
    std::vector<Take> takes[CHANNELS];
    float send_rev[CHANNELS] = { 0, 0 }, send_cho[CHANNELS] = { 0, 0 };
    float send_x[CHANNELS][2] = {};                       // the sends to aux 3 and 4
    int   send_pre[CHANNELS] = { 0, 0 };                  // bit k: the send to aux k is taken before the level
    bool  monitor[CHANNELS] = { false, false };
};
void parse_line(const std::string& key, std::istream& in, Parsed& p);   // "arec" / "atake" lines (others are ignored)
std::string apply(Parsed& p);                                   // reads the take files and puts them in place; returns a warning ("" = fine)
uint64_t fingerprint();                                         // for the "unsaved changes" check
std::string folder();                                           // where the takes are written ("" = no folder)

}  // namespace arec
