// MIDI keyboard input (RtMidi). One input device at a time. The device's callback runs on RtMidi's own thread and only queues the
// message; midi_pump() (GUI thread, every loop) applies the queue to the Synth, so every Synth call happens on the thread that already
// owns the Synth. Without RtMidi in the build (no ALSA headers) all of it is a harmless stub: midi_compiled() is false, no ports.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

class Synth;

bool midi_compiled();                                  // true when the program was built with RtMidi
void midi_init();                                      // once, after SDL_Init: the wake-up event type and the (closed) input
void midi_shutdown();
std::vector<std::string> midi_ports();                // the input ports there are right now (full names)
bool midi_open(const std::string& name);              // opens the port with that name (a replug may change its numbers, the rest must match)
void midi_close();
bool midi_open2(const std::string& name);              // the second port: a control surface's own port (SMK-25: the one named like the maker, Mackie Control); its messages are only listed in the message log
void midi_close2();
bool midi_connected2();
std::string midi_take_notice(bool& error);             // a note about a device that went away or came back by itself ("MIDI controller disconnected: ..."), once; "" = none
const std::string& midi_device2_name();
void midi_handle_second(Synth& s, const uint8_t* m, int n);   // one raw message of the second port: into the message log, and the transport buttons / faders of a control surface
bool midi_connected();
const std::string& midi_device_name();                // the open device ("" = none)
const std::string& midi_error();                      // why the last open failed ("" = no error)
void midi_pump(Synth& s);                             // GUI thread, every loop: apply what arrived, and retry the saved device now and then
void midi_counts(int& notes_on, int& notes_off);
int  midi_dropped();                                  // messages lost because the queue (4096) was full: should always be 0
int  midi_timed_out();                                // how many held keys were let go by the stuck-note timeout (Settings > MIDI)
void midi_counts_odd(int& pressed_twice, int& released_unpressed);   // a key pressed again while still down / a release of a key that was not down
std::vector<std::string> midi_log();                  // the last messages, oldest first ("0123.456  Note on C4, velocity 90  [90 3C 5A]")
void midi_log_clear();       // how many note-on / note-off messages arrived since the start (a stuck note shows as on > off)
std::string midi_last_message();                      // a text for the last message ("Note on C4 vel 90", "CC 7 = 64 (volume)" ...), "" = none yet
uint32_t midi_sdl_event();                            // the SDL user event the callback pushes to wake the loop (0 = none)

// ---- MIDI learn: which control moves which function ----
enum MidiTarget { MT_MASTER_VOLUME, MT_CHANNEL_VOLUME, MT_CHANNEL_PAN, MT_MODULATION, MT_PITCH_BEND, MT_SUSTAIN, MT_TAP_TEMPO,
                  MT_PLAY, MT_STOP, MT_RECORD, MT_FADERS, MT_COUNT };      // (new ones go last: the saved bindings are kept by number)
const char* midi_target_name(int target);
int         midi_target_source(int target);            // the control (a number, see midi_source_name) that moves it; -1 = none
std::string midi_source_name(int source);              // "CC 7", "Pitch bend", "SysEx master volume", "(none)"
void midi_learn_start(int target);                     // the next control message (not a key) becomes the control of this function
void midi_learn_cancel();
int  midi_learning();                                  // the target waiting for a message, -1 = not learning
void midi_bind_default(int target);                    // back to the usual control (CC 7 for the channel volume ...)
void midi_bind_clear(int target);                      // no control

// ---- MIDI learn for the parameters of a CLAP plugin: kept in the preferences by the plugin's id and the parameter's id, so it works in every project ----
// A control moves one thing: learning a control that moves something else takes it from there. The parameter is set on every aux that holds that plugin.
struct PlugMidiBind { std::string plugin, label;  uint32_t param;  int source; };
void midi_plug_learn_start(const std::string& plugin, uint32_t param, const std::string& label);   // the next control message (a CC, or the pitch bend) becomes the control of this parameter
bool midi_plug_learning();                             // waiting for a message for a plugin parameter
bool midi_plug_learning_for(const std::string& plugin, uint32_t param);
int  midi_plug_source(const std::string& plugin, uint32_t param);       // the control that moves it, -1 = none
void midi_plug_clear(const std::string& plugin, uint32_t param);
std::vector<PlugMidiBind> midi_plug_list();            // all of them, for Settings > MIDI

// ---- tap tempo from outside the Tap button: the F8 key and a learned MIDI control (a foot switch or a pad that sends a CC) ----
double tap_clock();                                    // seconds on one steady clock, for the time of a tap (the button uses it too)
void   tap_request();                                  // a tap now (GUI thread)
std::vector<double> tap_take();                        // the taps since the last call, oldest first (their times from tap_clock)

// Applies one raw MIDI message to the synth (what midi_pump does for each queued message; also used by the tests).
void midi_handle(Synth& s, const uint8_t* m, int n);
