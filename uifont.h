#pragma once
// The interface font. "Smooth text" uses a system font (a plain .ttf found in the usual font folders); when none is found, or
// loading it fails, or the setting is off, the interface uses ImGui's built-in bitmap font as before.
#include <string>

struct ImFontAtlas;
struct ImFont;

// Fills the atlas with the interface font at the given UI scale (the font is made `scale` times larger and the caller sets
// FontGlobalScale to 1 / scale, so the text stays sharp). Clears the atlas first. smooth = use the system font when there is one.
// Returns true when the system font is in use.
bool ui_fonts_build(ImFontAtlas* atlas, float scale, bool smooth);

// True when a usable system font exists (the first call looks for it, which reads the font folders once: a few milliseconds).
bool ui_font_available();

// The name of the system font that was found ("" = none), and of the one in use now ("" = the built-in font).
const std::string& ui_font_found_name();
const std::string& ui_font_in_use_name();

// A larger font of the same face (about 21 px at 100%), for the time readout. nullptr before the fonts are built. Valid until the next ui_fonts_build.
ImFont* ui_font_big();
