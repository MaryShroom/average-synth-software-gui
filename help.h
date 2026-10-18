// Help window: the whole keyboard drawn out, with what every key does. Keys light up while they are pressed.
#pragma once

struct Synth;

// Call once per frame, after the main window. Draws only while s.show_help is on (the "?" button or F1).
void draw_help(Synth& s);
