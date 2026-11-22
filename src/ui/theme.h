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

enum Group { G_UI, G_TITLE, G_MAIN, G_MIXER, G_RACK, G_VISUAL, G_PIANO, G_ROLL, G_RULER, G_CONTROL, G_CHANNELS, G_CHCOL, GROUP_COUNT };
inline const char* GROUP_NAMES[GROUP_COUNT] = { "Interface (windows, buttons, tabs, sliders)", "Title bar", "Main window, meters and seeker", "Mixer tab", "Rack, Pads and Effects tabs", "Visual tab and help window", "Piano keyboard (bottom bar)", "Piano roll and Control tab",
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
    X(UI_TITLE,        "ui_title",           "Popup window title",        G_UI,        rgba(10, 10, 10, 255)) \
    X(UI_TITLE_ACTIVE, "ui_title_active",    "Popup window title, in front", G_UI,      rgba(41, 74, 122, 255)) \
    X(UI_DIM,          "ui_dim",             "Dimmed program behind a popup", G_UI,    rgba(204, 204, 204, 89)) \
    X(UI_SEPARATOR,    "ui_separator",       "Separator lines",           G_UI,        rgba(110, 110, 128, 128)) \
    X(UI_ICON,         "ui_icon",            "Icons",                     G_UI,        rgba(176, 180, 190, 255)) \
    X(UI_ICON_HOVER,   "ui_icon_hover",      "Icons, under the mouse",    G_UI,        rgba(255, 255, 255, 255)) \
    X(KNOB_TRACK,      "knob_track",         "Knob, track",               G_UI,        rgba(30, 47, 71, 255)) \
    X(KNOB_VALUE,      "knob_value",         "Knob, value",               G_UI,        rgba(58, 115, 184, 255)) \
    X(KNOB_VALUE_LIT,  "knob_value_lit",     "Knob, value (under the mouse)", G_UI,    rgba(77, 133, 199, 255)) \
    X(KNOB_BODY,       "knob_body",          "Knob, body (icons/knob.svg)", G_UI,       rgba(78, 90, 110, 255)) \
    X(KNOB_BODY_LIT,   "knob_body_lit",      "Knob, body (under the mouse)", G_UI,      rgba(104, 118, 141, 255)) \
    X(KNOB_TEXT,       "knob_text",          "Knob and pad labels",       G_UI,        rgba(255, 255, 255, 255)) \
    X(XY_BG,           "xy_bg",              "XY pad, background",        G_UI,        rgba(18, 26, 38, 255)) \
    X(XY_GRID,         "xy_grid",            "XY pad, grid",              G_UI,        rgba(40, 64, 96, 255)) \
    X(XY_HELD,         "xy_held",            "XY pad, dot being dragged", G_UI,        rgba(240, 185, 90, 255)) \
    X(PLAY_GO,         "play_go",            "Play button",               G_MAIN,      rgba(41, 140, 66, 255)) \
    X(PLAY_PAUSE,      "play_pause",         "Pause button",              G_MAIN,      rgba(204, 140, 31, 255)) \
    X(STOP_ON,         "stop_on",            "Stop button",               G_MAIN,      rgba(92, 97, 107, 255)) \
    X(STOP_OFF,        "stop_off",           "Stop button, nothing to stop", G_MAIN,   rgba(61, 64, 69, 255)) \
    X(REC_ON,          "rec_on",             "Record button, recording",  G_MAIN,      rgba(199, 46, 46, 255)) \
    X(REC_OFF,         "rec_off",            "Record button",             G_MAIN,      rgba(140, 41, 41, 255)) \
    X(MUTE_ON,         "mute_on",            "Master mute, glowing",      G_MAIN,      rgba(158, 36, 36, 255)) \
    X(MUTE_ICON,       "mute_icon",          "Master mute icon, glowing", G_MAIN,      rgba(255, 97, 87, 255)) \
    X(MASTER_BOX,      "master_box",         "Master box",                G_MAIN,      rgba(255, 255, 255, 11)) \
    X(MASTER_FRAME_HOVER, "master_frame_hover", "Master volume, under the mouse", G_MAIN, rgba(255, 255, 255, 15)) \
    X(MASTER_FRAME_DOWN,  "master_frame_down",  "Master volume, dragged",  G_MAIN,    rgba(255, 255, 255, 26)) \
    X(ICON_BTN,        "icon_btn",           "Icon button",               G_UI,        rgba(176, 181, 191, 255)) \
    X(ICON_BTN_HOVER,  "icon_btn_hover",     "Icon button, under the mouse", G_UI,     rgba(255, 255, 255, 255)) \
    X(ICON_BTN_ACTIVE, "icon_btn_active",    "Icon button, on",           G_UI,        rgba(120, 191, 255, 255)) \
    X(BEND_KNOB,       "bend_knob",          "Bend / Mod slider, knob",   G_UI,        rgba(88, 150, 220, 255)) \
    X(BEND_KNOB_LIT,   "bend_knob_lit",      "Bend / Mod slider, knob under the mouse", G_UI, rgba(120, 175, 235, 255)) \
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
    X(METER_BG, "meter_bg", "Meter background", G_MAIN, rgba(15, 15, 18, 255)) \
    X(METER_OK, "meter_ok", "Level meter, low", G_MAIN, rgba(70, 200, 110, 255)) \
    X(METER_WARN, "meter_warn", "Level meter, high", G_MAIN, rgba(230, 200, 60, 255)) \
    X(METER_HOT, "meter_hot", "Level meter, too hot", G_MAIN, rgba(230, 70, 60, 255)) \
    X(METER_HOLD_OK, "meter_hold_ok", "Meter peak hold, low", G_MAIN, rgba(150, 255, 190, 255)) \
    X(METER_HOLD_WARN, "meter_hold_warn", "Meter peak hold, high", G_MAIN, rgba(255, 235, 120, 255)) \
    X(METER_HOLD_HOT, "meter_hold_hot", "Meter peak hold, too hot", G_MAIN, rgba(255, 120, 110, 255)) \
    X(MASTER_OK, "master_ok", "Master volume bar, low", G_MAIN, rgba(60, 150, 90, 170)) \
    X(MASTER_WARN, "master_warn", "Master volume bar, high", G_MAIN, rgba(200, 170, 50, 180)) \
    X(MASTER_HOT, "master_hot", "Master volume bar, too hot", G_MAIN, rgba(210, 70, 60, 190)) \
    X(MASTER_TICK, "master_tick", "Master volume bar, tick lines", G_MAIN, rgba(0, 0, 0, 90)) \
    X(LIMIT_ON, "limit_on", "Limiter working (frame of the volume)", G_MAIN, rgba(240, 170, 40, 255)) \
    X(CLIP_GLOW, "clip_glow", "Clipping glow", G_MAIN, rgba(255, 70, 60, 255)) \
    X(ON_ORANGE, "on_orange", "Toggle on: metronome, By height, Mark loop", G_MAIN, rgba(255, 190, 50, 255)) \
    X(ON_GREEN, "on_green", "Toggle on: loop", G_MAIN, rgba(120, 220, 130, 255)) \
    X(ON_LIME, "on_lime", "Toggle on: keys", G_MAIN, rgba(100, 255, 30, 255)) \
    X(ON_BLUE, "on_blue", "Toggle on: numpad, piano", G_MAIN, rgba(120, 200, 255, 255)) \
    X(SEEKER_BG, "seeker_bg", "Seeker bar", G_MAIN, rgba(60, 62, 68, 255)) \
    X(SEEKER_LOOP, "seeker_loop", "Seeker, loop range", G_MAIN, rgba(230, 200, 60, 255)) \
    X(SEEKER_PLAY, "seeker_play", "Seeker, playing", G_MAIN, rgba(235, 80, 70, 255)) \
    X(SEEKER_PAUSE, "seeker_pause", "Seeker, paused", G_MAIN, rgba(230, 160, 40, 255)) \
    X(SEEKER_IDLE, "seeker_idle", "Seeker, stopped", G_MAIN, rgba(150, 152, 160, 255)) \
    X(SEEKER_KNOB, "seeker_knob", "Seeker, the knob", G_MAIN, rgba(245, 245, 248, 255)) \
    X(FOOT_HOVER, "foot_hover", "Footer, under the mouse", G_MAIN, rgba(255, 255, 255, 255)) \
    X(FOOT_TEXT, "foot_text", "Footer text (channel and instrument)", G_MAIN, rgba(170, 175, 190, 255)) \
    X(FOOT_ARROW, "foot_arrow", "Footer arrow", G_MAIN, rgba(150, 155, 170, 255)) \
    X(VIEWBAR_BG, "viewbar_bg", "View bar background", G_MAIN, rgba(24, 24, 30, 255)) \
    X(VIEWBAR_LOOP, "viewbar_loop", "View bar, loop range", G_MAIN, rgba(255, 200, 60, 70)) \
    X(VIEWBAR_WIN, "viewbar_win", "View bar, the visible part", G_MAIN, rgba(120, 160, 255, 120)) \
    X(VIEWBAR_WIN_EDGE, "viewbar_win_edge", "View bar, edge of the visible part", G_MAIN, rgba(150, 190, 255, 220)) \
    X(VIEWBAR_LEAD, "viewbar_lead", "View bar, Follow position", G_MAIN, rgba(170, 175, 190, 200)) \
    X(VIEWBAR_PARK, "viewbar_park", "View bar, parked playhead", G_MAIN, rgba(150, 150, 160, 255)) \
    X(SPLASH_TITLE, "splash_title", "Start screen, name", G_MAIN, rgba(235, 235, 240, 255)) \
    X(SPLASH_VERSION, "splash_version", "Start screen, version", G_MAIN, rgba(140, 140, 150, 255)) \
    X(SPLASH_LINE, "splash_line", "Start screen, line", G_MAIN, rgba(70, 70, 80, 255)) \
    X(SPLASH_TEXT, "splash_text", "Start screen, text", G_MAIN, rgba(200, 200, 210, 255)) \
    X(DIALOG_DIM, "dialog_dim", "Dim behind a message", G_MAIN, rgba(0, 0, 0, 150)) \
    X(DIALOG_BG, "dialog_bg", "Message box", G_MAIN, rgba(32, 32, 40, 255)) \
    X(DIALOG_BORDER, "dialog_border", "Message box, border", G_MAIN, rgba(90, 90, 105, 255)) \
    X(DIALOG_TEXT, "dialog_text", "Message box, text", G_MAIN, rgba(230, 230, 235, 255)) \
    X(TOAST_BG, "toast_bg", "Pop-up note", G_MAIN, rgba(20, 21, 26, 242)) \
    X(TOAST_OK, "toast_ok", "Pop-up note, border (all well)", G_MAIN, rgba(77, 166, 102, 255)) \
    X(TOAST_ERR, "toast_err", "Pop-up note, border (error)", G_MAIN, rgba(217, 77, 71, 255)) \
    X(TOAST_OK_TEXT, "toast_ok_text", "Pop-up note, text", G_MAIN, rgba(217, 255, 224, 255)) \
    X(TOAST_ERR_TEXT, "toast_err_text", "Pop-up note, text (error)", G_MAIN, rgba(255, 191, 184, 255)) \
    X(CH_LABEL_BACK, "ch_label_back", "Channels, label backing", G_MAIN, rgba(0, 0, 0, 110)) \
    X(MIX_SLOT, "mix_slot", "Fader slot", G_MIXER, rgba(12, 12, 15, 255)) \
    X(MIX_TICK_TEXT, "mix_tick_text", "Fader scale text", G_MIXER, rgba(150, 150, 165, 200)) \
    X(MIX_TICK, "mix_tick", "Fader scale ticks", G_MIXER, rgba(150, 150, 160, 110)) \
    X(MIX_CAP, "mix_cap", "Fader cap", G_MIXER, rgba(172, 172, 180, 255)) \
    X(MIX_CAP_HOVER, "mix_cap_hover", "Fader cap, under the mouse", G_MIXER, rgba(215, 215, 222, 255)) \
    X(MIX_CAP_LINE, "mix_cap_line", "Fader cap, line", G_MIXER, rgba(30, 30, 36, 255)) \
    X(MIX_BTN_BG, "mix_btn_bg", "Small button background", G_MIXER, rgba(0, 0, 0, 90)) \
    X(MIX_BTN_EDGE, "mix_btn_edge", "Small button edge", G_MIXER, rgba(255, 255, 255, 40)) \
    X(MIX_BTN_EDGE_HOVER, "mix_btn_edge_hover", "Small button edge, under the mouse", G_MIXER, rgba(255, 255, 255, 120)) \
    X(MIX_BTN_ON, "mix_btn_on", "Small button text, on", G_MIXER, rgba(255, 255, 255, 255)) \
    X(MIX_BTN_OFF, "mix_btn_off", "Small button text, off", G_MIXER, rgba(170, 175, 190, 255)) \
    X(MIX_MASTER_FILL, "mix_master_fill", "Master strip", G_MIXER, rgba(255, 255, 255, 18)) \
    X(MIX_MASTER_EDGE, "mix_master_edge", "Master strip, edge", G_MIXER, rgba(255, 255, 255, 60)) \
    X(MIX_MASTER_HDR, "mix_master_hdr", "Master strip, header", G_MIXER, rgba(95, 95, 105, 255)) \
    X(MIX_HDR_TEXT, "mix_hdr_text", "Strip header text", G_MIXER, rgba(255, 255, 255, 255)) \
    X(MIX_PEAK_DIM, "mix_peak_dim", "Peak text, quiet", G_MIXER, rgba(150, 150, 160, 255)) \
    X(MIX_DB_TEXT, "mix_db_text", "Volume text (dB)", G_MIXER, rgba(200, 200, 210, 255)) \
    X(MIX_STRIP, "mix_strip", "Strip", G_MIXER, rgba(255, 255, 255, 10)) \
    X(MIX_STRIP_SEL, "mix_strip_sel", "Strip, the selected channel", G_MIXER, rgba(255, 255, 255, 22)) \
    X(MIX_STRIP_FRAME, "mix_strip_frame", "Strip, frame of the selected channel", G_MIXER, rgba(120, 200, 255, 255)) \
    X(MIX_NAME, "mix_name", "Instrument name, under the mouse", G_MIXER, rgba(255, 255, 255, 255)) \
    X(MIX_NAME_DIM, "mix_name_dim", "Instrument name", G_MIXER, rgba(190, 190, 200, 170)) \
    X(MIX_ARROW, "mix_arrow", "Instrument name arrow", G_MIXER, rgba(150, 150, 165, 200)) \
    X(FX_REVERB, "fx_reverb", "Reverb send", G_MIXER, rgba(90, 150, 240, 255)) \
    X(FX_CHORUS, "fx_chorus", "Chorus send", G_MIXER, rgba(170, 120, 240, 255)) \
    X(FX_DELAY, "fx_delay", "Delay send", G_MIXER, rgba(240, 170, 80, 255)) \
    X(FX_OTHER, "fx_other", "Send of the other effects (flanger, phaser, ...)", G_MIXER, rgba(110, 200, 190, 255)) \
    X(FX_AUX_OFF, "fx_aux_off", "Send of an aux that is off", G_MIXER, rgba(130, 130, 145, 255)) \
    X(FX_EQ_ON, "fx_eq_on", "EQ button, on", G_MIXER, rgba(60, 170, 110, 190)) \
    X(MIX_SUSTAIN, "mix_sustain", "Sustain button, on", G_MIXER, rgba(170, 125, 240, 255)) \
    X(MIX_MONO, "mix_mono", "Mono button, on", G_MIXER, rgba(80, 185, 245, 255)) \
    X(MIX_RANGE, "mix_range", "Bend range, on", G_MIXER, rgba(230, 170, 70, 255)) \
    X(RACK_ROW, "rack_row", "Row background", G_RACK, rgba(255, 255, 255, 255)) \
    X(RACK_NAME, "rack_name", "Instrument name", G_RACK, rgba(215, 215, 225, 255)) \
    X(RACK_NAME_ARROW, "rack_name_arrow", "Instrument name arrow", G_RACK, rgba(150, 155, 170, 255)) \
    X(RACK_ARROW, "rack_arrow", "Channel arrow", G_RACK, rgba(190, 190, 200, 255)) \
    X(RACK_PITCH_BG, "rack_pitch_bg", "Pitch box", G_RACK, rgba(8, 8, 12, 150)) \
    X(RACK_PITCH_HOVER, "rack_pitch_hover", "Pitch box, under the mouse", G_RACK, rgba(60, 64, 80, 255)) \
    X(RACK_PITCH_TEXT, "rack_pitch_text", "Pitch box text", G_RACK, rgba(230, 230, 240, 255)) \
    X(RACK_LABEL, "rack_label", "Row label", G_RACK, rgba(200, 200, 212, 255)) \
    X(RACK_LABEL_MISSING, "rack_label_missing", "Row label, missing sample", G_RACK, rgba(150, 150, 160, 255)) \
    X(RACK_LABEL_NUM, "rack_label_num", "Row number", G_RACK, rgba(130, 130, 145, 255)) \
    X(RACK_X, "rack_x", "Remove cross", G_RACK, rgba(170, 170, 182, 255)) \
    X(RACK_X_USED, "rack_x_used", "Remove cross, row has notes", G_RACK, rgba(110, 110, 120, 255)) \
    X(RACK_X_HOT, "rack_x_hot", "Remove cross, under the mouse", G_RACK, rgba(255, 120, 110, 255)) \
    X(RACK_CELL_A, "rack_cell_a", "Step cell, odd group", G_RACK, rgba(46, 48, 56, 255)) \
    X(RACK_CELL_B, "rack_cell_b", "Step cell, even group", G_RACK, rgba(60, 62, 72, 255)) \
    X(RACK_CELL_OTHER, "rack_cell_other", "Step cell, note of another row", G_RACK, rgba(190, 190, 200, 150)) \
    X(PAD_NOTE, "pad_note", "Note pad", G_RACK, rgba(150, 80, 45, 255)) \
    X(PAD_ACTION, "pad_action", "Action pad", G_RACK, rgba(50, 100, 165, 255)) \
    X(PAD_SAMPLE, "pad_sample", "Sample pad", G_RACK, rgba(40, 70, 64, 255)) \
    X(PAD_SAMPLE_OK, "pad_sample_ok", "Sample pad, loaded", G_RACK, rgba(32, 108, 88, 255)) \
    X(PAD_SAMPLE_ERR, "pad_sample_err", "Sample pad, file missing", G_RACK, rgba(120, 40, 40, 255)) \
    X(PAD_EMPTY, "pad_empty", "Empty pad", G_RACK, rgba(48, 48, 56, 255)) \
    X(PAD_NOTE_DOWN, "pad_note_down", "Note pad, pressed", G_RACK, rgba(255, 175, 100, 255)) \
    X(PAD_ACTION_DOWN, "pad_action_down", "Action pad, pressed", G_RACK, rgba(110, 170, 240, 255)) \
    X(PAD_SAMPLE_DOWN, "pad_sample_down", "Sample pad, pressed", G_RACK, rgba(90, 220, 180, 255)) \
    X(PAD_PLAYING, "pad_playing", "Sample pad, playing", G_RACK, rgba(48, 150, 120, 255)) \
    X(PAD_ARMED, "pad_armed", "Sample pad, waiting for the beat", G_RACK, rgba(200, 160, 60, 255)) \
    X(PAD_TEXT, "pad_text", "Pad text and edge", G_RACK, rgba(255, 255, 255, 255)) \
    X(PAD_TEXT_DOWN, "pad_text_down", "Pad text, pressed", G_RACK, rgba(20, 20, 22, 255)) \
    X(PAD_WAVE_DARK, "pad_wave_dark", "Pad wave and tag on a bright pad", G_RACK, rgba(10, 40, 30, 255)) \
    X(PAD_WARN, "pad_warn", "Warning text", G_RACK, rgba(255, 199, 89, 255)) \
    X(PAD_ERR, "pad_err", "Error text", G_RACK, rgba(255, 115, 102, 255)) \
    X(FXEQ_BG, "fxeq_bg", "EQ graph background", G_RACK, rgba(18, 20, 26, 255)) \
    X(FXEQ_SPEC, "fxeq_spec", "EQ graph, live spectrum", G_RACK, rgba(90, 150, 230, 70)) \
    X(FXEQ_GRID, "fxeq_grid", "EQ graph, grid and frame", G_RACK, rgba(255, 255, 255, 255)) \
    X(FXEQ_CURVE, "fxeq_curve", "EQ curve", G_RACK, rgba(150, 215, 255, 255)) \
    X(FXEQ_CURVE_FILL, "fxeq_curve_fill", "EQ curve, fill", G_RACK, rgba(120, 200, 255, 255)) \
    X(FXEQ_LABEL, "fxeq_label", "EQ graph, labels", G_RACK, rgba(150, 155, 170, 255)) \
    X(FXEQ_NODE_SEL, "fxeq_node_sel", "EQ node, selected edge", G_RACK, rgba(255, 255, 255, 255)) \
    X(FXEQ_NODE_EDGE, "fxeq_node_edge", "EQ node, edge", G_RACK, rgba(0, 0, 0, 160)) \
    X(FXEQ_NODE_NUM, "fxeq_node_num", "EQ node, number", G_RACK, rgba(20, 20, 24, 255)) \
    X(FX_PANEL, "fx_panel", "Effect panel", G_RACK, rgba(255, 255, 255, 11)) \
    X(FXEQ_B0, "fxeq_b0", "EQ band 1", G_RACK, rgba(255, 110, 110, 255)) \
    X(FXEQ_B1, "fxeq_b1", "EQ band 2", G_RACK, rgba(255, 175, 80, 255)) \
    X(FXEQ_B2, "fxeq_b2", "EQ band 3", G_RACK, rgba(240, 220, 90, 255)) \
    X(FXEQ_B3, "fxeq_b3", "EQ band 4", G_RACK, rgba(130, 220, 110, 255)) \
    X(FXEQ_B4, "fxeq_b4", "EQ band 5", G_RACK, rgba(90, 210, 200, 255)) \
    X(FXEQ_B5, "fxeq_b5", "EQ band 6", G_RACK, rgba(100, 160, 255, 255)) \
    X(FXEQ_B6, "fxeq_b6", "EQ band 7", G_RACK, rgba(170, 130, 255, 255)) \
    X(FXEQ_B7, "fxeq_b7", "EQ band 8", G_RACK, rgba(240, 130, 220, 255)) \
    X(VIS_BG, "vis_bg", "Panel background", G_VISUAL, rgba(18, 20, 26, 255)) \
    X(VIS_GRID, "vis_grid", "Grid lines", G_VISUAL, rgba(60, 64, 76, 160)) \
    X(VIS_LABEL, "vis_label", "Labels", G_VISUAL, rgba(150, 155, 170, 255)) \
    X(VIS_TEXT, "vis_text", "Text and centre lines", G_VISUAL, rgba(220, 222, 232, 255)) \
    X(VIS_PEAK_LINE, "vis_peak_line", "Spectrum, peak line", G_VISUAL, rgba(255, 190, 90, 200)) \
    X(VIS_GOOD, "vis_good", "Good value, waveform, integrated loudness", G_VISUAL, rgba(120, 230, 170, 255)) \
    X(VIS_WARN, "vis_warn", "Warning value", G_VISUAL, rgba(255, 205, 100, 255)) \
    X(VIS_HOT, "vis_hot", "Too loud, clipping", G_VISUAL, rgba(235, 90, 80, 255)) \
    X(VIS_BAR_OK, "vis_bar_ok", "Level bar", G_VISUAL, rgba(90, 170, 240, 255)) \
    X(VIS_BAR_WARN, "vis_bar_warn", "Level bar, loud", G_VISUAL, rgba(230, 200, 70, 255)) \
    X(VIS_SPEC_LOW,    "vis_spec_low",       "Spectrum bars, quiet",      G_VISUAL,    rgba(64, 191, 242, 217)) \
    X(VIS_SPEC_HIGH,   "vis_spec_high",      "Spectrum bars, loud",       G_VISUAL,    rgba(230, 102, 89, 217)) \
    X(VIS_SPEC_BG, "vis_spec_bg", "Spectrogram background", G_VISUAL, rgba(0, 0, 4, 255)) \
    X(VIS_SPEC_LINE, "vis_spec_line", "Spectrogram grid and cursor", G_VISUAL, rgba(255, 255, 255, 255)) \
    X(VIS_SPEC_LABEL_BG, "vis_spec_label_bg", "Spectrogram label backing", G_VISUAL, rgba(0, 0, 0, 120)) \
    X(VIS_MOMENTARY, "vis_momentary", "Momentary loudness", G_VISUAL, rgba(120, 175, 255, 255)) \
    X(VIS_SHORT, "vis_short", "Short-term loudness", G_VISUAL, rgba(255, 195, 100, 255)) \
    X(VIS_TARGET, "vis_target", "Loudness target line", G_VISUAL, rgba(120, 200, 130, 255)) \
    X(VIS_SCOPE, "vis_scope", "Vectorscope trace", G_VISUAL, rgba(110, 200, 255, 255)) \
    X(VIS_CORR_LINE, "vis_corr_line", "Correlation history", G_VISUAL, rgba(120, 200, 255, 255)) \
    X(VIS_METER_BG, "vis_meter_bg", "Correlation and balance bar", G_VISUAL, rgba(32, 35, 44, 255)) \
    X(HELP_BG, "help_bg", "Help window background", G_VISUAL, rgba(19, 20, 26, 255)) \
    X(HELP_KEY, "help_key", "Keyboard map, unused key", G_VISUAL, rgba(52, 55, 68, 255)) \
    X(HELP_KEY_DIM, "help_key_dim", "Keyboard map, key with no action here", G_VISUAL, rgba(48, 62, 56, 255)) \
    X(HELP_KEY_TEXT, "help_key_text", "Keyboard map, unused key text", G_VISUAL, rgba(190, 194, 208, 255)) \
    X(HELP_KEY_BOUND_TEXT, "help_key_bound_text", "Keyboard map, bound key text", G_VISUAL, rgba(255, 255, 255, 255)) \
    X(HELP_KEY_DOWN_TEXT, "help_key_down_text", "Keyboard map, key being pressed, text", G_VISUAL, rgba(15, 15, 20, 255)) \
    X(HELP_KEY_DOWN_EDGE, "help_key_down_edge", "Keyboard map, key being pressed, edge", G_VISUAL, rgba(255, 225, 90, 255)) \
    X(HELP_LEGEND_KEYS, "help_legend_keys", "Legend, keys", G_VISUAL, rgba(245, 246, 250, 255)) \
    X(HELP_LEGEND, "help_legend", "Legend, text", G_VISUAL, rgba(180, 185, 205, 255)) \
    X(HELP_CAT_00, "help_cat_00", "Keyboard map: Piano keys (white notes)", G_VISUAL, rgba(70, 150, 100, 255)) \
    X(HELP_CAT_01, "help_cat_01", "Keyboard map: Piano keys (sharps and flats)", G_VISUAL, rgba(35, 95, 65, 255)) \
    X(HELP_CAT_02, "help_cat_02", "Keyboard map: Octave down / up", G_VISUAL, rgba(60, 105, 180, 255)) \
    X(HELP_CAT_03, "help_cat_03", "Keyboard map: Previous / next instrument", G_VISUAL, rgba(200, 125, 45, 255)) \
    X(HELP_CAT_04, "help_cat_04", "Keyboard map: Next / previous soundfont", G_VISUAL, rgba(150, 85, 165, 255)) \
    X(HELP_CAT_05, "help_cat_05", "Keyboard map: Previous / next channel", G_VISUAL, rgba(60, 160, 200, 255)) \
    X(HELP_CAT_06, "help_cat_06", "Keyboard map: Master volume down / up (1 dB)", G_VISUAL, rgba(170, 150, 45, 255)) \
    X(HELP_CAT_07, "help_cat_07", "Keyboard map: Master mute", G_VISUAL, rgba(170, 70, 90, 255)) \
    X(HELP_CAT_08, "help_cat_08", "Keyboard map: Sustain pedal (hold)", G_VISUAL, rgba(120, 95, 210, 255)) \
    X(HELP_CAT_09, "help_cat_09", "Keyboard map: Panic: stop all sound", G_VISUAL, rgba(210, 50, 45, 255)) \
    X(HELP_CAT_10, "help_cat_10", "Keyboard map: Play / Pause, Stop, Record", G_VISUAL, rgba(55, 160, 90, 255)) \
    X(HELP_CAT_11, "help_cat_11", "Keyboard map: Piano keys on / off", G_VISUAL, rgba(45, 150, 160, 255)) \
    X(HELP_CAT_12, "help_cat_12", "Keyboard map: This help window", G_VISUAL, rgba(110, 120, 150, 255)) \
    X(HELP_CAT_13, "help_cat_13", "Keyboard map: Fullscreen on / off", G_VISUAL, rgba(90, 130, 200, 255)) \
    X(HELP_CAT_14, "help_cat_14", "Keyboard map: Hold Ctrl: piano roll shortcuts", G_VISUAL, rgba(205, 95, 140, 255)) \
    X(HELP_CAT_15, "help_cat_15", "Keyboard map: Performance pads (Numpad 1-9; 0 = next bank)", G_VISUAL, rgba(215, 110, 65, 255)) \
    X(VIS_SG_0, "vis_sg_0", "Spectrogram colour 1 of 8, quietest", G_VISUAL, rgba(0, 0, 4, 255)) \
    X(VIS_SG_1, "vis_sg_1", "Spectrogram colour 2 of 8", G_VISUAL, rgba(40, 11, 84, 255)) \
    X(VIS_SG_2, "vis_sg_2", "Spectrogram colour 3 of 8", G_VISUAL, rgba(101, 21, 110, 255)) \
    X(VIS_SG_3, "vis_sg_3", "Spectrogram colour 4 of 8", G_VISUAL, rgba(159, 42, 99, 255)) \
    X(VIS_SG_4, "vis_sg_4", "Spectrogram colour 5 of 8", G_VISUAL, rgba(212, 72, 66, 255)) \
    X(VIS_SG_5, "vis_sg_5", "Spectrogram colour 6 of 8", G_VISUAL, rgba(245, 125, 21, 255)) \
    X(VIS_SG_6, "vis_sg_6", "Spectrogram colour 7 of 8", G_VISUAL, rgba(250, 193, 39, 255)) \
    X(VIS_SG_7, "vis_sg_7", "Spectrogram colour 8 of 8, loudest", G_VISUAL, rgba(252, 255, 164, 255)) \
    X(TOGGLE_OFF,      "toggle_off",         "On / off dot, off",         G_UI,        rgba(85, 85, 92, 255)) \
    X(TOGGLE_OFF_TEXT, "toggle_off_text",    "On / off label, off",       G_UI,        rgba(140, 140, 150, 255)) \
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
    X(CTL_BRIGHT,      "ctl_bright",         "Brightness lane",           G_CONTROL,   rgba(255, 225, 110, 255)) \
    X(CTL_RESONANCE,   "ctl_resonance",      "Resonance lane",            G_CONTROL,   rgba(120, 220, 210, 255)) \
    X(CTL_RELEASE,     "ctl_release",        "Release lane",              G_CONTROL,   rgba(240, 150, 120, 255)) \
    X(CTL_ATTACK,      "ctl_attack",         "Attack lane",               G_CONTROL,   rgba(170, 200, 110, 255)) \
    X(CTL_PRESSURE,    "ctl_pressure",       "Pressure lane",             G_CONTROL,   rgba(200, 160, 240, 255)) \
    X(CTL_EXPRESSION,  "ctl_expression",     "Expression lane",           G_CONTROL,   rgba(130, 190, 120, 255)) \
    X(CTL_BREATH,      "ctl_breath",         "Breath lane",               G_CONTROL,   rgba(120, 200, 200, 255)) \
    X(CTL_PORTA,       "ctl_porta",          "Portamento lane",           G_CONTROL,   rgba(210, 150, 110, 255)) \
    X(CTL_PORTATIME,   "ctl_portatime",      "Portamento time lane",      G_CONTROL,   rgba(190, 130, 150, 255)) \
    X(CTL_LEGATO,      "ctl_legato",         "Legato lane",               G_CONTROL,   rgba(170, 140, 200, 255)) \
    X(CTL_CUSTOM,      "ctl_custom",         "Custom lanes",              G_CONTROL,   rgba(150, 200, 170, 255)) \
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
    std::string font;                                // the interface font: a file name (a .ttf in the program's fonts folder or in the system's), "" = automatic
    int  font_px = 13;                               // the text size in pixels at 100% UI scale (9..22; 13 = the original)
    bool light = false;                              // the ImGui colours the table does not name start from ImGui's Light (else Dark) colours
    uint32_t c[COUNT];
    Theme() { for (int i = 0; i < COUNT; ++i) c[i] = defs()[i].def; }
    bool operator==(const Theme& o) const { return light == o.light && font == o.font && font_px == o.font_px && std::equal(c, c + COUNT, o.c); }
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
    o << "# Average Synth Software theme\ntheme 1\nbase " << (t.light ? "light" : "dark") << "\nfont " << t.font << "\nfont_px " << t.font_px << "\n";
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
        if (key == "font") {                                                  // a file name: the rest of the line (may hold spaces; empty = automatic)
            std::string v;  std::getline(ls, v);
            const size_t a = v.find_first_not_of(' ');  v = a == std::string::npos ? "" : v.substr(a);
            if (v.size() > 120 || v.find('/') != std::string::npos || v.find('\\') != std::string::npos) v.clear();   // a name, never a path
            t.font = v;  continue;
        }
        if (key == "font_px") { int v = 13;  ls >> v;  t.font_px = std::clamp(v, 9, 22);  continue; }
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
