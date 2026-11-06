// Colour themes: every colour the Settings > Theme tab can change is listed once here (THEME_COLORS), with its file key, its label, its group and its
// default (the program's original look = the Dark theme). Header-only and free of ImGui, so the table and the file format can be tested on their own;
// theme.cpp has the part that touches ImGui (built-in themes, the ImGui style, the helpers that mix channel colours).
//
// A theme file (<config dir>/themes/<name>.theme, plain text, the same text Export writes and Import reads):
//   # Average Synth Software theme
//   theme 1
//   base dark                      (dark or light: the ImGui colours that the list does not name start from this)
//   ui_text = FFFFFFFF             (RRGGBBAA in hex; a colour that is missing keeps the Dark theme's value)
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "prefs.h"

namespace theme {

namespace fs = std::filesystem;

constexpr uint32_t rgba(int r, int g, int b, int a = 255) { return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24); }   // the same layout as ImGui's IM_COL32

enum Group { G_UI, G_TITLE, G_PIANO, G_ROLL, G_RULER, G_CONTROL, G_CHANNELS, G_CHCOL, GROUP_COUNT };
inline const char* GROUP_NAMES[GROUP_COUNT] = { "Interface (windows, buttons, tabs, sliders)", "Title bar", "Piano keyboard (bottom bar)", "Piano roll and Control tab",
                                                "Ruler, playhead, loop and markers", "Control tab lanes", "Channels tab", "Channel colours (notes, keys)" };

//   id,               file key,             label,                       group,       default (Dark)
#define THEME_COLORS(X) \
    X(UI_TEXT,         "ui_text",            "Text",                      G_UI,        rgba(255, 255, 255, 255)) \
    X(UI_TEXT_DIM,     "ui_text_dim",        "Disabled text",             G_UI,        rgba(128, 128, 128, 255)) \
    X(UI_WINDOW_BG,    "ui_window_bg",       "Window background",         G_UI,        rgba(15, 15, 15, 240)) \
    X(UI_POPUP_BG,     "ui_popup_bg",        "Popup background",          G_UI,        rgba(20, 20, 20, 240)) \
    X(UI_BORDER,       "ui_border",          "Borders",                   G_UI,        rgba(110, 110, 128, 128)) \
    X(UI_FRAME,        "ui_frame",           "Boxes and sliders",         G_UI,        rgba(41, 74, 122, 138)) \
    X(UI_FRAME_HOVER,  "ui_frame_hover",     "Boxes, under the mouse",    G_UI,        rgba(66, 150, 250, 102)) \
    X(UI_FRAME_ACTIVE, "ui_frame_active",    "Boxes, pressed",            G_UI,        rgba(66, 150, 250, 171)) \
    X(UI_BUTTON,       "ui_button",          "Buttons",                   G_UI,        rgba(66, 150, 250, 102)) \
    X(UI_BUTTON_HOVER, "ui_button_hover",    "Buttons, under the mouse",  G_UI,        rgba(66, 150, 250, 255)) \
    X(UI_BUTTON_ACTIVE,"ui_button_active",   "Buttons, pressed",          G_UI,        rgba(15, 135, 250, 255)) \
    X(UI_HEADER,       "ui_header",          "Selected rows",             G_UI,        rgba(66, 150, 250, 79)) \
    X(UI_HEADER_HOVER, "ui_header_hover",    "Rows, under the mouse",     G_UI,        rgba(66, 150, 250, 204)) \
    X(UI_HEADER_ACTIVE,"ui_header_active",   "Rows, pressed",             G_UI,        rgba(66, 150, 250, 255)) \
    X(UI_TAB,          "ui_tab",             "Tabs",                      G_UI,        rgba(46, 89, 148, 220)) \
    X(UI_TAB_HOVER,    "ui_tab_hover",       "Tab, under the mouse",      G_UI,        rgba(66, 150, 250, 204)) \
    X(UI_TAB_ACTIVE,   "ui_tab_active",      "Tab, selected",             G_UI,        rgba(51, 105, 173, 255)) \
    X(UI_SCROLL_BG,    "ui_scroll_bg",       "Scroll bar background",     G_UI,        rgba(5, 5, 5, 135)) \
    X(UI_SCROLL_GRAB,  "ui_scroll_grab",     "Scroll bar",                G_UI,        rgba(79, 79, 79, 255)) \
    X(UI_SLIDER_GRAB,  "ui_slider_grab",     "Slider handle",             G_UI,        rgba(61, 133, 224, 255)) \
    X(UI_SLIDER_GRAB_ACTIVE, "ui_slider_grab_active", "Slider handle, pressed", G_UI,  rgba(66, 150, 250, 255)) \
    X(UI_CHECK,        "ui_check",           "Check marks",               G_UI,        rgba(66, 150, 250, 255)) \
    X(UI_SEPARATOR,    "ui_separator",       "Separator lines",           G_UI,        rgba(110, 110, 128, 128)) \
    X(UI_ICON,         "ui_icon",            "Icons",                     G_UI,        rgba(176, 180, 190, 255)) \
    X(UI_ICON_HOVER,   "ui_icon_hover",      "Icons, under the mouse",    G_UI,        rgba(255, 255, 255, 255)) \
    X(UI_ICON_DIM,     "ui_icon_dim",        "Icons, quiet",              G_UI,        rgba(150, 154, 164, 255)) \
    X(TITLE_BG,        "title_bg",           "Title bar",                 G_TITLE,     rgba(30, 32, 42, 255)) \
    X(TITLE_LINE,      "title_line",         "Line under the title bar",  G_TITLE,     rgba(70, 72, 90, 255)) \
    X(TITLE_TEXT,      "title_text",         "Title text",                G_TITLE,     rgba(215, 215, 225, 255)) \
    X(TITLE_DIM,       "title_dim",          "FPS text",                  G_TITLE,     rgba(130, 130, 145, 255)) \
    X(TITLE_ICON,      "title_icon",         "Title bar icons",           G_TITLE,     rgba(200, 204, 214, 255)) \
    X(TITLE_ICON_HOVER, "title_icon_hover",  "Title bar icons, under the mouse", G_TITLE, rgba(255, 255, 255, 255)) \
    X(TITLE_GLYPH,     "title_glyph",        "Title bar drawn glyphs (without icon files)", G_TITLE, rgba(228, 228, 236, 255)) \
    X(TITLE_BTN_HOVER, "title_btn_hover",    "Title bar button, under the mouse", G_TITLE, rgba(255, 255, 255, 28)) \
    X(TITLE_CLOSE,     "title_close",        "Close button, under the mouse", G_TITLE,  rgba(222, 66, 66, 255)) \
    X(TITLE_CLOSE_DOWN, "title_close_down",  "Close button, pressed",     G_TITLE,     rgba(190, 55, 55, 255)) \
    X(WINDOW_FRAME,    "window_frame",       "Window outline",            G_TITLE,     rgba(80, 82, 100, 255)) \
    X(PIANO_WHITE,     "piano_white",        "White key",                 G_PIANO,     rgba(240, 240, 235, 255)) \
    X(PIANO_WHITE_RANGE, "piano_white_range", "White key, computer keyboard range", G_PIANO, rgba(214, 228, 250, 255)) \
    X(PIANO_WHITE_HOVER, "piano_white_hover", "White key, under the mouse", G_PIANO,   rgba(200, 215, 240, 255)) \
    X(PIANO_BLACK,     "piano_black",        "Black key",                 G_PIANO,     rgba(30, 30, 34, 255)) \
    X(PIANO_BLACK_RANGE, "piano_black_range", "Black key, computer keyboard range", G_PIANO, rgba(48, 56, 84, 255)) \
    X(PIANO_BLACK_HOVER, "piano_black_hover", "Black key, under the mouse", G_PIANO,   rgba(70, 70, 84, 255)) \
    X(PIANO_BORDER,    "piano_border",       "Key outline",                G_PIANO,     rgba(15, 15, 18, 255)) \
    X(PIANO_NAME_WHITE, "piano_name_white",  "Note name on a white key",  G_PIANO,     rgba(90, 90, 95, 255)) \
    X(PIANO_NAME_BLACK, "piano_name_black",  "Note name on a black key",  G_PIANO,     rgba(190, 190, 196, 255)) \
    X(PIANO_LETTER_WHITE, "piano_letter_white", "Computer key letter, white key", G_PIANO, rgba(30, 80, 170, 255)) \
    X(PIANO_LETTER_BLACK, "piano_letter_black", "Computer key letter, black key", G_PIANO, rgba(140, 190, 255, 255)) \
    X(ROLL_LANE_BG,    "roll_lane_bg",       "Velocity lane background",  G_ROLL,      rgba(24, 24, 28, 255)) \
    X(ROLL_ROW_WHITE,  "roll_row_white",     "Row of a white key",        G_ROLL,      rgba(38, 38, 44, 255)) \
    X(ROLL_ROW_BLACK,  "roll_row_black",     "Row of a black key (drums: every second row)", G_ROLL, rgba(26, 26, 30, 255)) \
    X(ROLL_ROW_MISSING, "roll_row_missing",  "Row of a drum with no sound", G_ROLL,    rgba(16, 16, 18, 255)) \
    X(ROLL_OCTAVE_LINE, "roll_octave_line",  "Line between octaves",      G_ROLL,      rgba(70, 70, 80, 255)) \
    X(ROLL_SCALE,      "roll_scale",         "Scale tint (song key)",     G_ROLL,      rgba(80, 170, 130, 20)) \
    X(ROLL_TONIC,      "roll_tonic",         "Tonic tint (song key)",     G_ROLL,      rgba(80, 170, 130, 52)) \
    X(ROLL_GRID_BAR,   "roll_grid_bar",      "Grid: bar line",            G_ROLL,      rgba(120, 120, 135, 255)) \
    X(ROLL_GRID_BEAT,  "roll_grid_beat",     "Grid: beat line",           G_ROLL,      rgba(80, 80, 92, 255)) \
    X(ROLL_GRID_SUB,   "roll_grid_sub",      "Grid: finer line",          G_ROLL,      rgba(52, 52, 60, 255)) \
    X(LANE_GRID_BAR,   "lane_grid_bar",      "Velocity lane: bar line",   G_ROLL,      rgba(90, 90, 105, 255)) \
    X(LANE_GRID_BEAT,  "lane_grid_beat",     "Velocity lane: beat line",  G_ROLL,      rgba(48, 48, 56, 255)) \
    X(LANE_GUIDE,      "lane_guide",         "Velocity lane: 32, 64, 96, 127 lines", G_ROLL, rgba(255, 255, 255, 18)) \
    X(LANE_TEXT,       "lane_text",          "Velocity lane: scale text", G_ROLL,      rgba(110, 110, 125, 255)) \
    X(NOTE_OUTLINE,    "note_outline",       "Note outline",              G_ROLL,      rgba(0, 0, 0, 160)) \
    X(NOTE_SEL_OUTLINE, "note_sel_outline",  "Selected note outline",     G_ROLL,      rgba(255, 255, 255, 255)) \
    X(NOTE_PASTE_OUTLINE, "note_paste_outline", "Pasted note outline",    G_ROLL,      rgba(190, 255, 205, 255)) \
    X(NOTE_PASTE_FILL, "note_paste_fill",    "Pasted note",               G_ROLL,      rgba(115, 255, 154, 255)) \
    X(NOTE_TEXT_LIGHT, "note_text_light",    "Text on a dark note",       G_ROLL,      rgba(255, 255, 255, 255)) \
    X(NOTE_TEXT_DARK,  "note_text_dark",     "Text on a light note",      G_ROLL,      rgba(15, 15, 20, 255)) \
    X(ROLL_SELECT_FILL, "roll_select_fill",  "Selection box",             G_ROLL,      rgba(120, 200, 255, 40)) \
    X(ROLL_SELECT_LINE, "roll_select_line",  "Selection box outline",     G_ROLL,      rgba(120, 200, 255, 220)) \
    X(ROLL_KEY_WHITE,  "roll_key_white",     "Keyboard at the left: white key", G_ROLL, rgba(225, 225, 230, 255)) \
    X(ROLL_KEY_BLACK,  "roll_key_black",     "Keyboard at the left: black key", G_ROLL, rgba(20, 20, 22, 255)) \
    X(ROLL_KEY_DRUM_A, "roll_key_drum_a",    "Drum name, odd row",        G_ROLL,      rgba(44, 44, 52, 255)) \
    X(ROLL_KEY_DRUM_B, "roll_key_drum_b",    "Drum name, even row",       G_ROLL,      rgba(52, 52, 60, 255)) \
    X(ROLL_KEY_LINE,   "roll_key_line",      "Keyboard at the left: lines", G_ROLL,    rgba(90, 90, 100, 255)) \
    X(ROLL_KEY_LABEL,  "roll_key_label",     "Keyboard text (drums, black keys)", G_ROLL, rgba(225, 225, 232, 255)) \
    X(ROLL_KEY_LABEL_DIM, "roll_key_label_dim", "Keyboard text, drum with no sound", G_ROLL, rgba(90, 90, 100, 255)) \
    X(ROLL_KEY_OCTAVE, "roll_key_octave",    "Keyboard text, octave number", G_ROLL,   rgba(130, 130, 145, 255)) \
    X(ROLL_KEY_ON_LIT, "roll_key_on_lit",    "Keyboard text on white and lit keys", G_ROLL, rgba(20, 20, 22, 255)) \
    X(RULER_BG,        "ruler_bg",           "Ruler and corner background", G_RULER,   rgba(30, 30, 36, 255)) \
    X(RULER_BAR_LINE,  "ruler_bar_line",     "Bar line",                  G_RULER,     rgba(120, 120, 135, 255)) \
    X(RULER_BAR_TEXT,  "ruler_bar_text",     "Bar number",                G_RULER,     rgba(200, 200, 210, 255)) \
    X(RULER_SIG,       "ruler_sig",          "Time signature",            G_RULER,     rgba(130, 200, 255, 255)) \
    X(RULER_TEMPO,     "ruler_tempo",        "Tempo mark",                G_RULER,     rgba(255, 165, 65, 255)) \
    X(RULER_START,     "ruler_start",        "Start position",            G_RULER,     rgba(90, 170, 255, 255)) \
    X(PLAYHEAD,        "playhead",           "Playhead",                  G_RULER,     rgba(230, 70, 60, 255)) \
    X(LOOP_ON,         "loop_on",            "Loop region, on",           G_RULER,     rgba(40, 175, 165, 255)) \
    X(LOOP_ON_EDGE,    "loop_on_edge",       "Loop edges, on",            G_RULER,     rgba(60, 210, 195, 255)) \
    X(LOOP_OFF,        "loop_off",           "Loop region, off",          G_RULER,     rgba(120, 120, 130, 255)) \
    X(LOOP_OFF_EDGE,   "loop_off_edge",      "Loop edges, off",           G_RULER,     rgba(140, 140, 150, 255)) \
    X(MARKER_LINE,     "marker_line",        "Marker line",               G_RULER,     rgba(170, 110, 240, 255)) \
    X(MARKER_FLAG,     "marker_flag",        "Marker flag",               G_RULER,     rgba(120, 70, 190, 255)) \
    X(MARKER_TEXT,     "marker_text",        "Marker name",               G_RULER,     rgba(245, 238, 255, 255)) \
    X(CTL_BEND,        "ctl_bend",           "Bend lane",                 G_CONTROL,   rgba(255, 170, 70, 255)) \
    X(CTL_MOD,         "ctl_mod",            "Mod lane",                  G_CONTROL,   rgba(110, 200, 255, 255)) \
    X(CTL_SUSTAIN,     "ctl_sustain",        "Sustain lane",              G_CONTROL,   rgba(190, 130, 255, 255)) \
    X(CTL_VOLUME,      "ctl_volume",         "Volume lane",               G_CONTROL,   rgba(110, 230, 140, 255)) \
    X(CTL_PAN,         "ctl_pan",            "Pan lane",                  G_CONTROL,   rgba(255, 120, 170, 255)) \
    X(CTL_TEMPO,       "ctl_tempo",          "Tempo lane",                G_CONTROL,   rgba(255, 160, 60, 255)) \
    X(CTL_VELOCITY,    "ctl_velocity",       "Velocity lane",             G_CONTROL,   rgba(255, 205, 90, 255)) \
    X(CTL_VEL_NAME,    "ctl_vel_name",       "Velocity lane name (selected)", G_CONTROL, rgba(120, 190, 255, 255)) \
    X(CTL_NAME_DIM,    "ctl_name_dim",       "Lane name, lane off",       G_CONTROL,   rgba(150, 150, 165, 255)) \
    X(CTL_CENTER,      "ctl_center",         "Centre line of a lane",     G_CONTROL,   rgba(100, 100, 115, 255)) \
    X(CTL_HINT,        "ctl_hint",           "Hint text in the graph",    G_CONTROL,   rgba(150, 150, 165, 200)) \
    X(CTL_POINT_RING,  "ctl_point_ring",     "Ring around a point",       G_CONTROL,   rgba(15, 15, 18, 255)) \
    X(CTL_SHADE,       "ctl_shade",          "Shade of the note under the graph", G_CONTROL, rgba(255, 255, 255, 22)) \
    X(CTL_SCALE_TEXT,  "ctl_scale_text",     "Value scale text",          G_CONTROL,   rgba(190, 190, 200, 255)) \
    X(CH_BG,           "ch_bg",              "Channel preview background", G_CHANNELS,  rgba(22, 22, 27, 255)) \
    X(CH_GRID_BAR,     "ch_grid_bar",        "Preview: bar line",         G_CHANNELS,  rgba(95, 95, 110, 255)) \
    X(CH_GRID_BEAT,    "ch_grid_beat",       "Preview: beat line",        G_CHANNELS,  rgba(45, 45, 54, 255)) \
    X(CH_CURRENT,      "ch_current",         "Selected channel outline",  G_CHANNELS,  rgba(255, 255, 255, 90)) \
    X(CH_SELECT_BAR,   "ch_select_bar",      "Selected channel bar",      G_CHANNELS,  rgba(120, 200, 255, 255)) \
    X(CH_NUMBER,       "ch_number",          "Channel number",            G_CHANNELS,  rgba(255, 255, 255, 150)) \
    X(CH_MUTE,         "ch_mute",            "Mute button, on",           G_CHANNELS,  rgba(255, 80, 80, 255)) \
    X(CH_SOLO,         "ch_solo",            "Solo button, on",           G_CHANNELS,  rgba(255, 210, 50, 255)) \
    X(CH_NAME,         "ch_name",            "Instrument name, under the mouse", G_CHANNELS, rgba(255, 255, 255, 255)) \
    X(CH_NAME_DIM,     "ch_name_dim",        "Instrument name",           G_CHANNELS,  rgba(200, 200, 210, 130)) \
    X(CHCOL_00, "chcol_00", "Channel 1",  G_CHCOL, rgba(255, 51, 51, 255)) \
    X(CHCOL_01, "chcol_01", "Channel 2",  G_CHCOL, rgba(255, 128, 51, 255)) \
    X(CHCOL_02, "chcol_02", "Channel 3",  G_CHCOL, rgba(255, 204, 51, 255)) \
    X(CHCOL_03, "chcol_03", "Channel 4",  G_CHCOL, rgba(230, 255, 51, 255)) \
    X(CHCOL_04, "chcol_04", "Channel 5",  G_CHCOL, rgba(153, 255, 51, 255)) \
    X(CHCOL_05, "chcol_05", "Channel 6",  G_CHCOL, rgba(76, 255, 51, 255)) \
    X(CHCOL_06, "chcol_06", "Channel 7",  G_CHCOL, rgba(51, 255, 102, 255)) \
    X(CHCOL_07, "chcol_07", "Channel 8",  G_CHCOL, rgba(51, 255, 178, 255)) \
    X(CHCOL_08, "chcol_08", "Channel 9",  G_CHCOL, rgba(51, 255, 255, 255)) \
    X(CHCOL_09, "chcol_09", "Channel 10", G_CHCOL, rgba(51, 178, 255, 255)) \
    X(CHCOL_10, "chcol_10", "Channel 11", G_CHCOL, rgba(51, 102, 255, 255)) \
    X(CHCOL_11, "chcol_11", "Channel 12", G_CHCOL, rgba(76, 51, 255, 255)) \
    X(CHCOL_12, "chcol_12", "Channel 13", G_CHCOL, rgba(153, 51, 255, 255)) \
    X(CHCOL_13, "chcol_13", "Channel 14", G_CHCOL, rgba(230, 51, 255, 255)) \
    X(CHCOL_14, "chcol_14", "Channel 15", G_CHCOL, rgba(255, 51, 204, 255)) \
    X(CHCOL_15, "chcol_15", "Channel 16", G_CHCOL, rgba(255, 51, 128, 255))

enum Id : int {
#define X(id, key, label, grp, def) id,
    THEME_COLORS(X)
#undef X
    COUNT
};

struct Def { const char* key; const char* label; int group; uint32_t def; };
inline const Def* defs() {
    static const Def d[COUNT] = {
#define X(id, key, label, grp, def) { key, label, grp, def },
        THEME_COLORS(X)
#undef X
    };
    return d;
}

struct Theme {
    std::string name = "Dark";
    bool light = false;                              // the ImGui colours the table does not name start from ImGui's Light (else Dark) colours
    uint32_t c[COUNT];
    Theme() { for (int i = 0; i < COUNT; ++i) c[i] = defs()[i].def; }
    bool operator==(const Theme& o) const { return light == o.light && std::equal(c, c + COUNT, o.c); }
    bool operator!=(const Theme& o) const { return !(*this == o); }
};

// The working theme: what is drawn with.
inline Theme g_theme;
inline uint32_t col(Id i) { return g_theme.c[i]; }
inline uint32_t col(Id i, int alpha) { return (g_theme.c[i] & 0x00FFFFFFu) | ((uint32_t)std::clamp(alpha, 0, 255) << 24); }   // the colour with another alpha

#define TC(id) (theme::col(theme::id))                 // a theme colour: TC(PIANO_WHITE)
#define TCA(id, a) (theme::col(theme::id, (a)))        // ... with another alpha (0..255)

// ---- the channel colours ----
// Channel c's colour (CHCOL_00 + c) is the base of every colour the program draws for that channel: the notes, the keys that light up, the cells of the lists. The
// derived colours keep the original look: with the default colours (hue = c / 16, saturation 0.8, value 1) chan(c, 1, v) is HSV(hue, 0.8, v) and so on. A custom
// channel colour changes the hue, and its own saturation and value scale all of them.
inline float g_hsv[16][3];
inline void rgb_to_hsv(uint32_t c, float& h, float& s, float& v) {
    const float r = (c & 255) / 255.0f, g = ((c >> 8) & 255) / 255.0f, b = ((c >> 16) & 255) / 255.0f;
    const float mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b)), d = mx - mn;
    v = mx;  s = mx > 0.0f ? d / mx : 0.0f;  h = 0.0f;
    if (d > 0.0f) {
        if (mx == r) h = (g - b) / d + (g < b ? 6.0f : 0.0f);
        else if (mx == g) h = (b - r) / d + 2.0f;
        else h = (r - g) / d + 4.0f;
        h /= 6.0f;
    }
}
inline uint32_t hsv_to_rgba(float h, float s, float v, float a = 1.0f) {
    h = h - std::floor(h);
    const float k = h * 6.0f;
    const int i = (int)k;
    const float f = k - (float)i, p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f));
    float r = v, g = t, b = p;
    switch (i % 6) { case 1: r = q; g = v; b = p; break;  case 2: r = p; g = v; b = t; break;  case 3: r = p; g = q; b = v; break;
                     case 4: r = t; g = p; b = v; break;  case 5: r = v; g = p; b = q; break;  default: break; }
    return rgba((int)std::lround(r * 255.0f), (int)std::lround(g * 255.0f), (int)std::lround(b * 255.0f), (int)std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
}
inline void refresh() { for (int c = 0; c < 16; ++c) rgb_to_hsv(g_theme.c[CHCOL_00 + c], g_hsv[c][0], g_hsv[c][1], g_hsv[c][2]); }   // after the theme changed
// Channel c's colour with its saturation times `sat` and value times `val` (and alpha `a`, 0..1).
inline uint32_t chan(int c, float sat = 1.0f, float val = 1.0f, float a = 1.0f) {
    const float* h = g_hsv[(unsigned)c & 15u];
    return hsv_to_rgba(h[0], std::clamp(h[1] * sat, 0.0f, 1.0f), std::clamp(h[2] * val, 0.0f, 1.0f), a);
}
// A theme colour with a hue / saturation of its own kept apart (for the presets).
inline uint32_t with_hue(uint32_t c, float hue, float sat_mul = 1.0f, float val_mul = 1.0f) {
    float h, s, v;  rgb_to_hsv(c, h, s, v);
    return (hsv_to_rgba(hue, std::clamp(s * sat_mul, 0.0f, 1.0f), std::clamp(v * val_mul, 0.0f, 1.0f)) & 0x00FFFFFFu) | (c & 0xFF000000u);
}

// ---- built in themes, the current theme (theme.cpp) ----
inline std::string g_current = "Dark";             // the name of the theme the working copy came from (a built in one, or a file in dir())
inline Theme g_saved;                              // that theme as it is stored: the working copy differs from it once a colour is edited
std::vector<std::string> builtin_names();
bool is_builtin(const std::string& name);
bool builtin(const std::string& name, Theme& out); // false: not a built in theme
void apply();                                      // the working theme -> the ImGui style, and refresh()
bool select(const std::string& name);              // load a built in or saved theme as the working theme (false: not found, Dark is used)
void startup();                                    // at start: the theme of the preferences (and the unsaved edits of last time)
void shutdown();                                   // at exit: keeps unsaved edits for the next start
void touch();                                      // the working theme was edited: apply

// ---- files ----
inline const char* EXT = ".theme";
inline fs::path dir() { return prefs_config_dir() / "themes"; }

// A name that is safe as a file name (as for the equalizer presets): no path characters, no leading dot or space, at most 48 bytes. Empty = not usable.
inline std::string clean_name(const std::string& in) {
    std::string t;
    for (unsigned char ch : in) {
        if (ch < 32 || ch == 127 || ch == '/' || ch == '\\' || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') t += ' ';
        else t += (char)ch;
    }
    const size_t a = t.find_first_not_of(" .");
    if (a == std::string::npos) return "";
    t.erase(0, a);
    while (!t.empty() && (t.back() == ' ' || t.back() == '.')) t.pop_back();
    if (t.size() > 48) { size_t n = 48; while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) --n; t.resize(n); }
    if (t.size() > 6 && t.compare(t.size() - 6, 6, EXT) == 0) t.resize(t.size() - 6);
    while (!t.empty() && (t.back() == ' ' || t.back() == '.')) t.pop_back();
    return t;
}

inline std::string to_text(const Theme& t) {
    std::ostringstream o;
    o << "# Average Synth Software theme\ntheme 1\nbase " << (t.light ? "light" : "dark") << "\n";
    for (int i = 0; i < COUNT; ++i) {
        const uint32_t v = t.c[i];
        char b[16];
        std::snprintf(b, sizeof b, "%02X%02X%02X%02X", v & 255, (v >> 8) & 255, (v >> 16) & 255, (v >> 24) & 255);
        o << defs()[i].key << " = " << b << "\n";
    }
    return o.str();
}

// Reads a theme from text on top of `t` (which starts as the base: Dark or, with "base light", the caller's Light theme). Returns false for text that is not a theme file.
inline bool from_text(const std::string& text, Theme& t, std::string* base_light_seen = nullptr) {
    std::istringstream in(text);
    std::string line;
    bool header = false;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ls(line);
        std::string key;
        ls >> key;
        if (key == "theme") { header = true;  continue; }
        if (key == "base") { std::string v; ls >> v;  if (base_light_seen) *base_light_seen = v;  t.light = v == "light";  continue; }
        std::string eq, hex;
        ls >> eq >> hex;
        if (eq != "=" || hex.size() != 8) continue;
        for (int i = 0; i < COUNT; ++i) {
            if (key != defs()[i].key) continue;
            char* end = nullptr;
            const unsigned long v = std::strtoul(hex.c_str(), &end, 16);
            if (end && !*end) t.c[i] = rgba((int)((v >> 24) & 255), (int)((v >> 16) & 255), (int)((v >> 8) & 255), (int)(v & 255));
            break;
        }
    }
    return header;
}

inline bool read_file(const fs::path& p, std::string& out) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec) || fs::file_size(p, ec) > 64 * 1024) return false;
    std::ifstream f(p);
    if (!f) return false;
    std::ostringstream o;
    o << f.rdbuf();
    out = o.str();
    return true;
}
inline bool write_file(const fs::path& p, const Theme& t) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;  tmp += ".tmp";
    { std::ofstream f(tmp);  if (!f) return false;  f << to_text(t);  if (!f) return false; }
    fs::rename(tmp, p, ec);
    return !ec;
}

// The names of the saved themes (the files in dir()), sorted.
inline std::vector<std::string> user_names() {
    std::vector<std::string> v;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir(), ec)) {
        if (ec || !e.is_regular_file() || e.path().extension() != EXT) continue;
        const std::string n = e.path().stem().string();
        if (!n.empty() && n[0] != '.') v.push_back(n);
    }
    std::sort(v.begin(), v.end());
    return v;
}

}   // namespace theme
