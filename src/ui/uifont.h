#pragma once
// The interface font. "Smooth text" uses a system font (a plain .ttf found in the usual font folders); when none is found, or
// loading it fails, or the setting is off, the interface uses ImGui's built-in bitmap font as before.
#include <string>
#include <vector>

struct ImFontAtlas;
struct ImFont;

// Fills the atlas with the interface font at the given UI scale (the font is made `scale` times larger and the caller sets
// FontGlobalScale to 1 / scale, so the text stays sharp). Clears the atlas first. smooth = use the system font when there is one.
// Returns true when the system font is in use.
// `want` = the theme's font (a file name, "" = automatic), px = the text size at 100% (13 = the original size). A wanted font that can't be
// used falls back to the automatic one (see ui_font_want_missing). The automatic font also fills in glyphs a chosen font lacks.
bool ui_fonts_build(ImFontAtlas* atlas, float scale, bool smooth, const std::string& want = "", float px = 13.0f);

// The fonts that can be chosen: .ttf files in the program's fonts folder (mine = true) and in the system's font folders, sorted by name.
// Read once (a few milliseconds); ui_font_rescan reads again.
struct UiFontEntry { std::string label, file, path;  bool mine = false; };
const std::vector<UiFontEntry>& ui_font_list();
void ui_font_rescan();

// Copies a .ttf into the program's fonts folder (after checking it). Returns true with the file name, or false with the reason.
bool ui_font_install(const std::string& src_path, std::string& file_or_error);
std::string ui_fonts_dir();

// The wanted font of the last ui_fonts_build was not found or not usable.
bool ui_font_want_missing();

// True when a usable system font exists (the first call looks for it, which reads the font folders once: a few milliseconds).
bool ui_font_available();

// The name of the system font that was found ("" = none), and of the one in use now ("" = the built-in font).
const std::string& ui_font_found_name();
const std::string& ui_font_in_use_name();

// A larger font of the same face (about 21 px at 100%), for the time readout. nullptr before the fonts are built. Valid until the next ui_fonts_build.
ImFont* ui_font_big();
