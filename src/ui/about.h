// About window: name, version, licence and the third-party credits. Opened from the "About" button in the keyboard help window.
#pragma once

struct Synth;

// Call once per frame, after the help window. Draws only while s.show_about is on.
void draw_about(Synth& s);
