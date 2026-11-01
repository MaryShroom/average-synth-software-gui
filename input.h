// Computer keyboard handling
#pragma once

#include <SDL.h>

struct Synth;

// F11 and the fullscreen button: the window takes the whole screen / goes back (the result is put in s.status)
void toggle_fullscreen(Synth& s);

// Returns false when the app should quit
bool handle_key(Synth& s, const SDL_KeyboardEvent& k);

// Semitone above C of the piano key on this scancode (0 = the A key), or -1 if the key is not a piano key.
int key_piano_semitone(int scancode);
