// The whole window: draw_ui() is called once per drawn frame
#pragma once

#include <string>

#include "stats.h"

struct Synth;

void draw_ui(Synth& s, const Stats& st);
void draw_splash(const std::string& line);   // start-up screen: name + version at the top, `line` in the middle
