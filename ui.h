// The whole window: draw_ui() is called once per drawn frame
#pragma once

#include <string>

#include "stats.h"

struct Synth;

void draw_ui(Synth& s, const Stats& st);
void ui_toast(const std::string& text, bool error = false);   // a message in the corner for a few seconds (needs the ImGui context)
void ui_file_dropped(const std::string& path, int x, int y);   // a file was dropped on the window at x, y (window pixels, already divided by the UI scale)
void ui_sample_copy_shutdown();               // cancels a running sample copy and waits for it (call before quitting)
bool ui_peak_holds_active();                // true while a meter's peak line is still showing: keep drawing frames
bool ui_toast_active();                      // true while one is showing: keep drawing frames
void draw_splash(const std::string& line);   // start-up screen: name + version at the top, `line` in the middle
