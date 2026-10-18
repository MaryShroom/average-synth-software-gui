// Computer keyboard handling
#pragma once

#include <SDL.h>

struct Synth;

// Returns false when the app should quit
bool handle_key(Synth& s, const SDL_KeyboardEvent& k);

// Semitone above C of the piano key on this scancode (0 = the A key), or -1 if the key is not a piano key.
int key_piano_semitone(int scancode);
