// The window frame: the program can draw its own title bar (borderless window) instead of the window manager's.
// synth_gui.cpp owns the window and the hit test that makes the bar draggable; ui.cpp draws the bar and fills in its size.
#pragma once

#include <atomic>
#include <string>

struct SDL_Window;

extern SDL_Window*       g_window;        // the program's window
extern int  g_fs_mouse_x, g_fs_mouse_y;  // the pointer (screen pixels) when fullscreen was switched; SDL moves the pointer then, it is put back
extern bool g_fs_mouse_valid;
extern std::string g_tiling_wm_name;      // which one ("sway", "i3", ...)
extern bool g_tiling_wm;                 // a tiling window manager (sway, i3, ...) was found: the window always keeps the manager's own frame
extern std::atomic<bool> g_custom_frame;  // our own title bar is in use (the window has no frame of its own)
extern std::atomic<int>  g_tb_h;          // height of the title bar in window pixels (what can be dragged)
extern std::atomic<int>  g_tb_nodrag_x;   // the bar can be dragged left of this x (window pixels); the buttons are to the right
extern float             g_tb_logical_h;  // height of the title bar in UI units (0 = no custom bar), so other full-window views start below it
