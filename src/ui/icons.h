// Icons for the buttons: the single-colour SVG files in icons/ are compiled into the program (CMake writes icons_data.cpp from them), drawn with
// nanosvg into one atlas texture at the size the interface needs (so they are sharp at every UI scale), and tinted by the UI (white on the atlas).
// A button whose icon is missing or has nothing drawable in it (an SVG that still holds <text>: use Path > Object to Path) shows its text instead.
#pragma once

#include <vector>
#include "imgui.h"

struct SDL_Renderer;

enum Icon {
    IC_CLEAR_LOOP, IC_COPY, IC_CURSOR, IC_CUT, IC_DELETE, IC_DRUM_GRID, IC_LOOP, IC_MARK_END, IC_MARK_START, IC_METRONOME,
    IC_MUTE, IC_UNMUTE, IC_OCT_DOWN, IC_OCT_UP, IC_PIANO, IC_PANIC, IC_PASTE, IC_PENCIL, IC_PLAY, IC_PAUSE, IC_REC, IC_REC_STOP, IC_REDO, IC_STOP, IC_UNDO,
    IC_CH_MUTE, IC_CH_SOLO, IC_CONTROL, IC_DESELECT, IC_SELECT_ALL, IC_DRUM, IC_GHOST, IC_QUANTIZE, IC_REPEAT, IC_LOOP_IT,
    IC_FOLLOW_OFF, IC_FOLLOW_PAGE, IC_FOLLOW_PAUSE, IC_FOLLOW_SMOOTH, IC_HIDE_SETTINGS, IC_SHOW_SETTINGS,
    IC_TIME_SIG, IC_PROJECT_FILE, IC_NEXT, IC_PREV, IC_SUSTAIN, IC_MONO, IC_PORTA, IC_LEGATO, IC_CLEAR, IC_MID_FILE, IC_WAV_FILE,
    IC_BANK_A, IC_BANK_B, IC_BANK_C, IC_CLOSE, IC_DOWN, IC_UP, IC_HELP, IC_LINE, IC_MAXIMIZE, IC_MINIMIZE, IC_RESTORE, IC_RAMP, IC_RANDOM, IC_RESET_PADS,
    IC_SAW, IC_SINE, IC_SQUARE, IC_TRIANGLE, IC_HEIGHT, IC_ZOOM, IC_SNAP, IC_RESOLUTION, IC_ADD, IC_REMOVE, IC_TEMPO_POINTS, IC_NUMPAD, IC_KEYBOARD, IC_VELOCITY, IC_ARM1, IC_ARM2, IC_CHECK,
    IC_TAB_CHANNELS, IC_TAB_MIXER, IC_TAB_EFFECTS, IC_TAB_EQ, IC_TAB_RACK, IC_TAB_PIANOROLL, IC_TAB_CONTROL, IC_TAB_AUDIO, IC_TAB_SAMPLER, IC_TAB_NOTES, IC_TAB_PADS, IC_TAB_PROJECT, IC_TAB_SETTINGS, IC_TAB_VISUAL,
    IC_COUNT
};

struct IconSource { const char* name; const char* svg; };          // one entry per icons/*.svg (generated), ends with { nullptr, nullptr }
extern const IconSource ICON_SOURCES[];

constexpr int ICON_LOGICAL_PX = 24;                                 // the size icons are drawn at, in the interface's own pixels

// The atlas: ICON_COLS icons per row, every cell `cell` pixels (physical) with a 1 px clear border around it.
struct IconAtlas {
    int cell = 0, cols = 8, w = 0, h = 0;
    std::vector<unsigned char> rgba;                                // w * h * 4, straight alpha, white
    bool ok[IC_COUNT] = {};                                         // the icon exists and drew something
};

bool icons_rasterize(float scale, IconAtlas& out);                  // for a UI scale (1.0 = 100%); false when there is no icon at all

// The knob body (icons/knob.svg) is not in the atlas: it is drawn turned and larger than an icon, so it has a texture of its own, rasterized about twice the
// size it is drawn at (a smaller one looked soft). icons_knob_upload(): again whenever the UI scale or the knob size changes.
extern ImTextureID g_knob_tex;                                      // 0 = no knob.svg: the knob is drawn as a ring
bool icons_knob_upload(SDL_Renderer* r, float ui_scale, int knob_scale_percent);

// What the UI draws with. g_icon_tex is set by whoever uploaded the atlas (icons_upload, or a test harness): 0 = no icons, the buttons use text.
extern ImTextureID g_icon_tex;
extern IconAtlas   g_icons;
bool icon_available(Icon ic);
void icon_uv(Icon ic, ImVec2& uv0, ImVec2& uv1);

struct SDL_Window;
bool icons_set_window_icon(SDL_Window* w);                           // icons/app.svg, in its own colours, as the window / taskbar icon (false: no app.svg)
bool icons_app_rgba(int px, std::vector<unsigned char>& rgba);       // the same picture as px x px straight-alpha RGBA bytes
bool icons_upload(SDL_Renderer* r, float scale);                    // GUI thread: (re)build the atlas for this UI scale and make the texture
void icons_shutdown();
