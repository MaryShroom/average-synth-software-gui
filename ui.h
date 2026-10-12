// The whole window: draw_ui() is called once per drawn frame
#pragma once

#include "stats.h"

struct Synth;

void draw_ui(Synth& s, const Stats& st);
