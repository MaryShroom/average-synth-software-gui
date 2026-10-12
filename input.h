// Computer keyboard handling
#pragma once

#include <SDL.h>

struct Synth;

// Returns false when the app should quit
bool handle_key(Synth& s, const SDL_KeyboardEvent& k);
