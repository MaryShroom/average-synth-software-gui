// Average Synth Software (GUI)
// SDL2 (window + input) + Dear ImGui (UI) + TinySoundFont (SoundFonts) + miniaudio (audio output)
// A Linux synth and note recorder: play, record into 16 channels, edit in a piano roll / drum grid, save projects.
//
// Build:  mkdir -p build && cd build && cmake .. && make      (see CMakeLists.txt)
// Needs:  libsdl2-dev  (miniaudio, TinySoundFont and ImGui are fetched by CMake)
// Run:    ./build/AverageSynthSoftwareGUI [soundfont path or name fragment]
//
// Files
//   synth_gui.cpp   this file: start-up, the window, the main loop and quit handling
//   synth.h/.cpp    Synth: channels, notes, instruments, volume, recording and playback state
//   audio.h/.cpp    TinySoundFont instances + miniaudio output device + audio callback + soundfont key/sample names
//   soundfonts.*    finding .sf2 files
//   input.*         computer keyboard -> notes and shortcuts
//   ui.*, piano.*   the Dear ImGui tabs (Channels, Piano Roll, Control, Notes, Tempo, Project, Settings) and the piano
//   ctl_edit.h      editing controller lanes (the Control tab): erase, put, replace, on/off bars, shapes
//   limiter.h       the safety limiter on the master output (look-ahead, header-only)
//   resample.h      sample-rate conversion for the .wav export (header-only)
//   underrun.h      real-underrun detection for the stalls counter (header-only)
//   export_audio.*  Export .wav: renders the song offline on a background thread
//   help.*          the keyboard help window (F1)
//   project.*       .asproj save/load, .mid export, unsaved-changes tracking, autosave and recovery
//   prefs.*         saved settings (~/.config/average-synth-software/settings.conf)
//   instance.*      single-instance guard (a second copy shows a message and exits)
//   stats.h         CPU / memory / FPS readout
//   knob.h, toggle.h, xypad.h   custom ImGui widgets (knob, on/off switch, bend/mod pad)
//
// SoundFonts
//   Searched in the system folders first, then in a "soundfonts" folder next to these files; all are listed in the dropdown.
//   With no argument the first one found is loaded. If none is found, the bundled TimGM6mb.sf2 is used.
//
// Projects
//   Projects (.asproj) live in ~/AverageSynthSoftware by default. While there are unsaved changes a hidden
//   .unsaved.autosave is written there (at most every 30 s, never while playing or recording) and offered for
//   recovery at the next start. A project whose soundfont is missing opens with the current one, marked unsaved.
//
// Keyboard (the window must be focused)
//   A W S E D F T G Y H U J K O L P ;   piano keys (C4 upward at octave 0)
//   Z / X          octave down / up (-5 .. +5)
//   Left / Right   previous / next instrument (on the selected channel)
//   Up / Down      next / previous soundfont
//   - / =          master volume down / up (1 dB)
//   M              master mute   Space   sustain pedal (hold)          Esc   panic (stop all sound)
//   Tab            computer-keyboard piano keys on / off          F1   keyboard help
//   Piano roll:    Ctrl+Z undo, Ctrl+Shift+Z / Ctrl+Y redo, Ctrl+C/X/V copy/cut/paste, Ctrl+A/D select all/none, Delete
//   Control tab:   Ctrl+Z undo, Ctrl+Shift+Z / Ctrl+Y redo (controller edits only)
//
// Mouse
//   Click or drag on the piano to play; the wheel scrolls it. With "By height" on, lower on a key = harder.
//   Channel list: 16 channels, each with its own instrument, volume, pan, velocity, transpose, tune, mute, solo,
//   sustain and mono/stereo setting. Bend / Mod pad: bend (left/right, springs back) and vibrato (up), live only.
//   Piano roll / drum grid: click and drag to add, move and resize notes (snap size is set in the roll).
//   Double-click a slider or knob to reset it; Ctrl+click a slider to type a value.
//
// CPU: the window is only redrawn when something happens (input, or 10 times a second for the readouts), so the
// FPS counter shows how often it was really drawn. A minimised window is not drawn at all.
//
// Note: SDL only receives keys while the window is focused (unlike evdev), so no "input" group is needed.
//
// License: free to use for any purpose, no warranty (see README.md).

#include <cstring>
#include <functional>
#include <iostream>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <ctime>
#include <cstdio>
#include <string>

#include <SDL.h>
#include <SDL_syswm.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"

#include "audio.h"
#include "input.h"
#include "soundfonts.h"
#include "stats.h"
#include "synth.h"
#include "theme.h"
#include "ui.h"
#include "prefs.h"
#include "uifont.h"
#include "icons.h"
#include "draw_data.h"
#include "cpu_awake.h"
#include "project.h"
#include "export_audio.h"
#include "instance.h"
#include "midi_in.h"
#include "clap_host.h"
#include "audiorec.h"
#include "version.h"
#include "frame.h"

SDL_Window*       g_window = nullptr;
int               g_fs_mouse_x = 0, g_fs_mouse_y = 0;
bool              g_fs_mouse_valid = false;
bool              g_tiling_wm = false;
std::string       g_tiling_wm_name;
std::atomic<bool> g_custom_frame{false};

// Tiling window managers draw (or hide) the title bars themselves and ignore minimize / maximize, so our own title bar has nothing to do there
// (on i3 the window ended up with no bar at all and could not be moved). Found from the session's environment.
static const char* const TILING_WMS[] = { "sway", "i3", "bspwm", "hyprland", "niri", "dwm", "awesome", "qtile", "xmonad", "herbstluftwm", "river", "leftwm", "spectrwm" };
static std::string detect_tiling_wm() {          // the name of the tiling window manager, or "" when there is none
    for (const auto& v : { std::make_pair("SWAYSOCK", "sway"), std::make_pair("I3SOCK", "i3"), std::make_pair("HYPRLAND_INSTANCE_SIGNATURE", "hyprland"),
                           std::make_pair("NIRI_SOCKET", "niri"), std::make_pair("BSPWM_SOCKET", "bspwm") })
        if (std::getenv(v.first)) return v.second;
    {   // the environment may say nothing (a session started by hand, or by a display manager): look for the running window manager itself
        std::error_code ec;
        for (const auto& de : std::filesystem::directory_iterator("/proc", ec)) {
            const std::string n = de.path().filename().string();
            if (n.empty() || !std::isdigit((unsigned char)n[0])) continue;
            std::ifstream f(de.path() / "comm");
            std::string comm;
            if (!std::getline(f, comm)) continue;
            for (char& c : comm) c = (char)std::tolower((unsigned char)c);
            for (const char* w : TILING_WMS) if (comm == w) return w;
        }
    }
    std::string d;
    for (const char* v : { "XDG_CURRENT_DESKTOP", "XDG_SESSION_DESKTOP", "DESKTOP_SESSION" }) if (const char* e = std::getenv(v)) { d += e;  d += ':'; }
    for (char& c : d) c = (char)std::tolower((unsigned char)c);
    for (const char* w : TILING_WMS) if (d.find(w) != std::string::npos) return w;
    return "";
}
static bool want_custom_frame() { return !g_prefs.native_frame && !g_tiling_wm; }
std::atomic<int>  g_tb_h{0};
std::atomic<int>  g_tb_nodrag_x{0};
float             g_tb_logical_h = 0.0f;

// With our own title bar the window has no frame, so the window manager asks us what each spot is: the bar moves the window,
// the outer few pixels resize it. The bar's size is published by ui.cpp every frame (window pixels).
static SDL_HitTestResult titlebar_region(SDL_Window* win, const SDL_Point* a) {
    if (!g_custom_frame.load()) return SDL_HITTEST_NORMAL;
    int w = 0, h = 0;
    SDL_GetWindowSize(win, &w, &h);
    const Uint32 fl = SDL_GetWindowFlags(win);
    if (!(fl & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP))) {
        const int e = 5, c = 12;                                          // edge width, corner size
        const bool l = a->x < e, r = a->x >= w - e, t = a->y < e, b = a->y >= h - e;
        if ((l && a->y < c) || (t && a->x < c))          return SDL_HITTEST_RESIZE_TOPLEFT;
        if ((r && a->y < c) || (t && a->x >= w - c))     return SDL_HITTEST_RESIZE_TOPRIGHT;
        if ((l && a->y >= h - c) || (b && a->x < c))     return SDL_HITTEST_RESIZE_BOTTOMLEFT;
        if ((r && a->y >= h - c) || (b && a->x >= w - c)) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
        if (l) return SDL_HITTEST_RESIZE_LEFT;
        if (r) return SDL_HITTEST_RESIZE_RIGHT;
        if (t) return SDL_HITTEST_RESIZE_TOP;
        if (b) return SDL_HITTEST_RESIZE_BOTTOM;
    }
    if (a->y < g_tb_h.load() && a->x < g_tb_nodrag_x.load()) return SDL_HITTEST_DRAGGABLE;
    return SDL_HITTEST_NORMAL;
}

// SDL asks this when the left button goes down, and a press answered "draggable" is taken by the window manager: the program never sees it,
// so a double-click on the bar can't be seen as a double-click. It is spotted here instead. Some SDL versions (and SDL 3 behind the SDL 2
// compatibility layer) also ask on plain mouse movement, so a call counts as a press only when it is one: on X11 the button is read from
// the server; elsewhere a press is a call at the same spot as the call before (the mouse did not move) or after a pause. Two presses on the
// bar within 0.4 s, in the same place (2 pixels), are a double-click: the second is answered "normal" (no move starts) and the main loop
// maximizes / restores.
static std::atomic<bool> g_tb_double{false};
static SDL_HitTestResult titlebar_hit_test(SDL_Window* win, const SDL_Point* a, void*) {
    static SDL_Point prev_call = { -1000, -1000 };
    static Uint32 prev_call_t = 0, press_t = 0;
    static SDL_Point press_p = { -1000, -1000 };
    const SDL_HitTestResult r = titlebar_region(win, a);
    const Uint32 now = SDL_GetTicks();
    const bool same_spot = a->x == prev_call.x && a->y == prev_call.y;
    const bool paused = now - prev_call_t >= 150;
    prev_call = *a;  prev_call_t = now;
    if (r != SDL_HITTEST_DRAGGABLE) return r;
    const char* drv = SDL_GetCurrentVideoDriver();
    const bool is_press = drv && std::strcmp(drv, "x11") == 0 ? (SDL_GetGlobalMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK) != 0
                                                              : (same_spot || paused);
    if (!is_press) return r;
    const bool dbl = press_t != 0 && now - press_t <= 400 && std::abs(a->x - press_p.x) <= 2 && std::abs(a->y - press_p.y) <= 2;
    press_t = dbl ? 0 : now;                                                 // a triple click is a new first click
    press_p = *a;
    if (!dbl) return r;
    g_tb_double = true;
    return SDL_HITTEST_NORMAL;
}

// A frameless window gets no resize cursors from the window manager: show them over the edges and corners ourselves.
static void titlebar_edge_cursor(SDL_Window* win) {
    if (!g_custom_frame.load() || SDL_GetMouseFocus() != win || ImGui::IsAnyMouseDown()) return;
    SDL_Point p;
    SDL_GetMouseState(&p.x, &p.y);
    switch (titlebar_region(win, &p)) {
        case SDL_HITTEST_RESIZE_TOPLEFT:     case SDL_HITTEST_RESIZE_BOTTOMRIGHT: ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNWSE); break;
        case SDL_HITTEST_RESIZE_TOPRIGHT:    case SDL_HITTEST_RESIZE_BOTTOMLEFT:  ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNESW); break;
        case SDL_HITTEST_RESIZE_LEFT:        case SDL_HITTEST_RESIZE_RIGHT:       ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);   break;
        case SDL_HITTEST_RESIZE_TOP:         case SDL_HITTEST_RESIZE_BOTTOM:      ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);   break;
        default: break;
    }
}

int main(int argc, char* argv[]) {
    if (argc == 3 && std::strcmp(argv[1], "--clap-scan-file") == 0) return clap_scan_file_main(argv[2]);     // the plugin scan's helper (no window, no second-copy check)
    // One copy at a time: a second start asks the first to come to the front, tells the user, and ends
    if (!instance_acquire()) {
        std::cout << "Average Synth Software is already running.\n";
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Average Synth Software",
                                 "Average Synth Software is already open.\nThe open window is being brought to the front.", nullptr);
        return 0;
    }

    std::cout << "Initializing " << APP_NAME << "...\n";
    prefs_load();

    // SoundFont: everything found on the system is listed in the GUI dropdown
    Synth synth;
    synth.fonts = find_soundfonts();          // the folders in Settings > SoundFonts (by default the system folders, then the local soundfonts folder)
    if (synth.fonts.empty()) {
        fs::path fallback = find_default_soundfont();
        if (!fallback.empty()) {
            std::cout << "No soundfonts found, using bundled " << fallback.string() << "\n";
            synth.fonts.push_back(fallback);
        }
    }
    std::string sf_path = pick_startup_soundfont(argc, argv, synth.fonts);
    if (sf_path.empty()) {
        const char* msg = "No .sf2 / .sf3 files found in the usual soundfont folders\n"
                          "(/usr/share/sounds/sf2, /usr/share/soundfonts, ~/.local/share/soundfonts, ~/.soundfonts)\n"
                          "or in a soundfonts folder next to synth_gui.cpp, and the bundled TimGM6mb.sf2\n"
                          "(also next to synth_gui.cpp) is missing.\n"
                          "You can also pass a path: ./AverageSynthSoftwareGUI /path/to/font.sf2";
        std::cerr << msg << "\n";
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, APP_NAME, msg, nullptr);
        return 1;
    }

    // SDL + window (created before the soundfont is read, so the splash screen can show while it loads)
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << "\n";
        return 1;
    }
    midi_init();                              // the MIDI input (closed; the saved device is opened by midi_pump)
    g_tiling_wm_name = detect_tiling_wm();
    g_tiling_wm = !g_tiling_wm_name.empty();
    // The window opens at the size it had when the program was closed last time (and maximised again if it was).
    const bool have_saved_size = g_prefs.win_w >= 320 && g_prefs.win_h >= 320;
    SDL_SetHint("SDL_VIDEO_X11_WMCLASS", "average-synth-software");         // the window class / app id a launcher (.desktop file) matches to show its icon
    SDL_SetHint("SDL_APP_ID", "average-synth-software");
    SDL_Window* window = SDL_CreateWindow(APP_NAME,
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        have_saved_size ? g_prefs.win_w : 640, have_saved_size ? g_prefs.win_h : 640,
        SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | (want_custom_frame() ? SDL_WINDOW_BORDERLESS : 0));
    g_window = window;
    if (window) {                                                          // plugin windows (CLAP) stay above this one: its X11 id (on Wayland SDL runs on XWayland, which has one)
        SDL_SysWMinfo wm;  SDL_VERSION(&wm.version);
        if (SDL_GetWindowWMInfo(window, &wm) && wm.subsystem == SDL_SYSWM_X11) clap_set_transient_x11((unsigned long)wm.info.x11.window);
    }
    if (window) icons_set_window_icon(window);                            // the taskbar / title bar icon (icons/app.svg)
    g_custom_frame = window && want_custom_frame();
    if (window) SDL_SetWindowHitTest(window, titlebar_hit_test, nullptr);   // answers "normal" while the window has its own frame
    if (window && g_prefs.win_max) SDL_MaximizeWindow(window);
    // Render driver: the one chosen in Settings (default "auto" = a GPU driver). If that one can't start, fall back to
    // auto, then to the software renderer, so a saved choice can never keep the program from opening.
    for (int i = 0, n = SDL_GetNumRenderDrivers(); i < n; ++i) {
        SDL_RendererInfo di;
        if (SDL_GetRenderDriverInfo(i, &di) == 0) g_render_drivers.push_back(di.name);
    }
    SDL_Renderer* renderer = nullptr;
    std::string render_note;                  // what happened, as a toast once the UI is up
    if (window) {
        const std::string want = g_prefs.render_driver;
        if (want != "auto") {
            SDL_SetHint(SDL_HINT_RENDER_DRIVER, want.c_str());
            renderer = SDL_CreateRenderer(window, -1, want == "software" ? SDL_RENDERER_SOFTWARE : SDL_RENDERER_ACCELERATED);
            if (!renderer) render_note = "Render driver \"" + want + "\" did not start (" + SDL_GetError() + "), using Auto instead";
        }
        if (!renderer) {
            SDL_SetHint(SDL_HINT_RENDER_DRIVER, "");
            renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
        }
        if (!renderer) {
            SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
            renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
            if (renderer) render_note = "No GPU render driver could start, using the software renderer (slower)";
        }
        if (renderer && !render_note.empty()) g_prefs.render_driver = "auto";   // a choice that failed is not tried again
        SDL_RendererInfo ri;
        if (renderer && SDL_GetRendererInfo(renderer, &ri) == 0) {
            g_render_active = ri.name;
            g_render_accel = (ri.flags & SDL_RENDERER_ACCELERATED) != 0;
            g_render_vsync = (ri.flags & SDL_RENDERER_PRESENTVSYNC) != 0;
            g_render_maxtex = std::min(ri.max_texture_width, ri.max_texture_height);
            if (g_render_active.compare(0, 6, "opengl") == 0) {                          // the OpenGL renderer names its GPU: llvmpipe & co. mean "OpenGL on the CPU"
                typedef const unsigned char* (*GetStringFn)(unsigned int);
                GetStringFn gs = (GetStringFn)SDL_GL_GetProcAddress("glGetString");
                const char* r = gs ? (const char*)gs(0x1F01) : nullptr;                 // GL_RENDERER
                if (r) {
                    g_render_gpu = r;
                    std::string low = r;  for (char& ch : low) ch = (char)std::tolower((unsigned char)ch);
                    g_render_cpu_gl = low.find("llvmpipe") != std::string::npos || low.find("softpipe") != std::string::npos ||
                                      low.find("swrast") != std::string::npos || low.find("software") != std::string::npos;
                }
            }
        } else if (renderer) g_render_active = "unknown";
    }
    if (!window || !renderer) {
        std::cerr << "SDL window/renderer failed: " << SDL_GetError() << "\n";
        if (renderer) SDL_DestroyRenderer(renderer);
        if (window) SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    g_ui_renderer = renderer;                                          // the Visual tab makes a texture with it

    // Dear ImGui
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;                 // don't write imgui.ini next to the binary
    ImGui::StyleColorsDark();
    theme::startup();                         // the theme of the settings (and colours that were edited and not saved)
    ImGui_ImplSDL2_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer2_Init(renderer);

    // UI scale: the whole interface is drawn through the renderer's scale, with the font rebuilt at the scaled size so the
    // text stays sharp. Everything the UI measures is in "logical" pixels (window size / scale), so no layout code changes.
    float ui_scale = 1.0f;                    // the scale in use now
    int norm_w = have_saved_size ? g_prefs.win_w : 640, norm_h = have_saved_size ? g_prefs.win_h : 640;   // the window size when not maximised / minimised
    auto wanted_scale = [&]() {
        int pct = g_prefs.ui_scale;
        if (pct == 0) {                                                  // Auto: the display's DPI, in steps of 25%
            float dpi = 0.0f;
            pct = 100;
            if (SDL_GetDisplayDPI(std::max(0, SDL_GetWindowDisplayIndex(window)), &dpi, nullptr, nullptr) == 0 && dpi > 0.0f)
                pct = (int)std::lround(dpi / 96.0f * 4.0f) * 25;
        }
        return (float)std::clamp(pct, 75, 200) / 100.0f;
    };
    std::string font_key;                     // Smooth text, the theme's font and the text size the fonts were last built for
    auto make_font_key = [&]() { return std::string(g_prefs.smooth_text ? "1" : "0") + '|' + std::to_string(theme::g_theme.font_px) + '|' + theme::g_theme.font; };
    auto build_fonts = [&](float s) {
        ImGuiIO& fio = ImGui::GetIO();
        font_key = make_font_key();
        ui_fonts_build(fio.Fonts, s, g_prefs.smooth_text, theme::g_theme.font, (float)theme::g_theme.font_px);   // the theme's font or a system one (Smooth text), or the built-in one, at the scaled size
        fio.FontGlobalScale = 1.0f / s;
        ImGui_ImplSDLRenderer2_DestroyDeviceObjects();                    // the font texture is made again in the next NewFrame
        icons_upload(renderer, s);                                        // the icons are drawn again at this size (none: the buttons show text)
    };
    auto apply_scale = [&](float s) {
        build_fonts(s);
        SDL_RenderSetScale(renderer, s, s);
        SDL_Rect usable{0, 0, 100000, 100000};                            // the minimum window size grows with the scale, but never past the screen
        SDL_GetDisplayUsableBounds(std::max(0, SDL_GetWindowDisplayIndex(window)), &usable);
        SDL_SetWindowMinimumSize(window, std::min((int)std::lround(640 * s), usable.w), std::min((int)std::lround(620 * s), usable.h));
        ui_scale = s;
    };
    {
        const float s0 = wanted_scale();
        if (s0 != 1.0f) apply_scale(s0);
        else { build_fonts(1.0f);  SDL_SetWindowMinimumSize(window, 640, 620); }
        if (!have_saved_size && s0 != 1.0f) SDL_SetWindowSize(window, (int)std::lround(640 * s0), (int)std::lround(640 * s0));
    }
    // One frame start for every frame (splash and main loop): backend frames, then the scale corrections.
    auto begin_frame = [&]() {
        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        if (ui_scale != 1.0f) {
            ImGuiIO& fio = ImGui::GetIO();
            int w, h;
            SDL_GetWindowSize(window, &w, &h);
            if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) w = h = 0;
            fio.DisplaySize = ImVec2((float)w / ui_scale, (float)h / ui_scale);
            fio.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);             // the renderer's own scale does the work
            // The backend reports the pointer in window pixels (and, while the window has the keyboard focus and no button is
            // down, re-reads it from the desktop every frame): put the same position in logical pixels after it, so ours wins.
            // This must not depend on which window "has the mouse": after a resize by the window frame that can be stale.
            const char* drv = SDL_GetCurrentVideoDriver();
            const bool global_ok = drv && (!strcmp(drv, "x11") || !strcmp(drv, "windows") || !strcmp(drv, "cocoa") ||
                                           !strcmp(drv, "DIVE") || !strcmp(drv, "VMAN"));    // the drivers the backend itself uses it on
            const bool any_down = ImGui::IsAnyMouseDown();
            int px = 0, py = 0;
            bool have = false;
            if (global_ok && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) && !any_down && SDL_GetRelativeMouseMode() == SDL_FALSE) {
                int gx, gy, wx, wy;
                SDL_GetGlobalMouseState(&gx, &gy);
                SDL_GetWindowPosition(window, &wx, &wy);
                px = gx - wx;  py = gy - wy;  have = true;
            } else if (SDL_GetMouseFocus() == window || any_down) {
                SDL_GetMouseState(&px, &py);
                have = true;
            }
            if (have) fio.AddMousePosEvent((float)px / ui_scale, (float)py / ui_scale);
        }
        ImGui::NewFrame();
    };

    // Undo everything above when start-up fails (also shows the reason in a message box: there may be no terminal)
    auto fail = [&](const std::string& why) {
        std::cerr << why << "\n";
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, APP_NAME, why.c_str(), window);
        icons_shutdown();
        ImGui_ImplSDLRenderer2_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        unload_soundfont();
        return 1;
    };

    // Splash screen: name and version at the top, what the program is doing in the middle. Call splash("...") before
    // every slow start-up step (a later feature only has to add one more call).
    auto splash_frame = [&](const std::string& line) {
        SDL_PumpEvents();                     // lets the window system show the window
        begin_frame();
        draw_splash(line);
        ImGui::Render();
        SDL_RenderSetScale(renderer, ui_scale, ui_scale);   // some drivers drop the scale when the window is resized: set it every frame
        SDL_SetRenderDrawColor(renderer, 20, 20, 24, 255);
        SDL_RenderClear(renderer);
        ui_render_draw_data(ImGui::GetDrawData(), renderer);
        SDL_RenderPresent(renderer);
    };
    auto splash = [&](const std::string& line) {
        splash_frame(line);
        SDL_Delay(30);
        splash_frame(line);                   // the first frame may only map the window; the second one is sure to show
    };
    constexpr Uint32 SPLASH_MIN_MS = 800;     // keep the splash at least this long, so a fast start doesn't just flash (0 = off)
    const Uint32 splash_t0 = SDL_GetTicks();
    std::string splash_last;

    splash_last = "Loading " + fs::path(sf_path).filename().string() + " ...";
    splash(splash_last);
    g_sf_lowmem.store(g_prefs.sf_lowmem);
    g_compact_samples.store(g_prefs.compact_samples);
    if (!switch_soundfont(sf_path))
        return fail("Could not load SoundFont (or it has no presets):\n" + sf_path);

    for (size_t i = 0; i < synth.fonts.size(); ++i) {
        std::error_code ec;
        if (fs::equivalent(synth.fonts[i], sf_path, ec)) { synth.font_index = (int)i; break; }
    }
    synth.on_font_loaded();                   // instruments, channel state, name lists

    // miniaudio playback
    splash_last = "Starting audio ...";
    splash(splash_last);
    if (!audio_open())
        return fail("Failed to initialize audio output device.");
    synth.install_audio_hooks();              // before the audio runs: the loop jump asks the synth for controller states
    prefs_apply(synth);                       // saved volume, metronome, latency, keyboard toggle
    synth.apply_volume();
    audio_start();

    // Hold the splash until SPLASH_MIN_MS have passed since it first appeared
    while (SDL_GetTicks() - splash_t0 < SPLASH_MIN_MS) {
        splash_frame("Ready");
        SDL_Delay(30);
    }

    // The audio thread already exists and keeps its priority. Make this (GUI) thread a little less important,
    // so when the CPU is busy the audio callback is served first. nice is per thread on Linux.
    (void)setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 5);

    std::cout << APP_NAME << " is running (render driver: " << g_render_active << ")...\n";
    if (!render_note.empty()) { std::cerr << render_note << "\n";  ui_toast(render_note, true); }

    Stats stats;

    // Main loop, drawn on demand: at the frame rate limit (Settings, 60 fps by default) while something is happening, otherwise only every
    // IDLE_WAIT_MS (2 per second) so the DSP/CPU readouts stay alive. The thread sleeps inside SDL_WaitEventTimeout in between.
    constexpr Uint32 IDLE_WAIT_MS = 500;      // idle redraw interval (2 per second: the DSP/CPU readouts only change slowly; a full frame of the Mixer is costly)
    constexpr Uint32 ACTIVE_MS    = 300;      // keep drawing at full speed this long after any event
    Uint32 active_until = SDL_GetTicks() + ACTIVE_MS;

    project_mark_clean(synth);                // what is loaded now counts as saved
    synth.recover_file = project_find_autosave();   // a leftover autosave: the UI offers to recover it
    if (g_prefs.reopen_last && synth.recover_file.empty() && !g_prefs.last_project.empty()) {   // Settings > Reopen the last project
        std::error_code ec;
        const fs::path lp = g_prefs.last_project;
        if (fs::is_regular_file(lp, ec)) {
            const int idx = project_font_index(synth, lp);          // another soundfont is slow to load: the "Loading ..." box first, like Open
            if (idx >= 0) { synth.pending_project = lp;  synth.pending_font = idx;  synth.pending_font_shown = false; }
            else { project_open(synth, lp);  project_mark_clean(synth); }
        }
    }

    bool running = true;
    // Closing the window or pressing Esc: ask first when there are unsaved changes
    auto request_quit = [&]() { project_tick(synth, true);  if (synth.dirty) synth.ask_quit = true; else running = false; };
    std::string last_title;

    Uint32 last_draw = 0;
    Uint32 resize_until = 0;                  // the window size is changing: the frame rate cap does not hold the redraw back
    bool   vsync_on = false, vsync_failed = false;
    const bool resize_vsync = std::getenv("ASS_RESIZE_VSYNC") != nullptr;
    Uint32 last_raise_check = 0;
    // One whole frame: state, UI, draw, present. Also called from the event watch below while the window is being resized.
    bool in_frame = false;
    double pf_ui = 0, pf_rend = 0, pf_pres = 0, pf_clear = 0;  int pf_n = 0;     // ASS_DEBUG_BUSY: milliseconds spent per phase, summed over the frames of one second
    const double pf_ms = 1000.0 / (double)SDL_GetPerformanceFrequency();
    auto draw_frame = [&]() {
        if (in_frame) return;
        in_frame = true;
        stats.update();
        if (const bool custom = want_custom_frame(); custom != g_custom_frame.load()) {      // Settings > Native window frame
            g_custom_frame = custom;
            SDL_SetWindowBordered(window, custom ? SDL_FALSE : SDL_TRUE);
            if (!custom) { g_tb_h = 0;  g_tb_nodrag_x = 0;  g_tb_logical_h = 0.0f; }
        }
        if (const float want = wanted_scale(); std::fabs(want - ui_scale) > 0.001f) apply_scale(want);   // Settings > UI scale (or the DPI changed)
        else if (make_font_key() != font_key) build_fonts(ui_scale);                                     // Settings > Smooth text / Text size / the theme's font
        {
            const Uint32 wf = SDL_GetWindowFlags(window);
            if (!(wf & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)))
                SDL_GetWindowSize(window, &norm_w, &norm_h);              // remembered for the next start
        }
        {   static int ks_last = -1;                                      // the knob image is drawn again when the knob size setting changes
            if (g_prefs.knob_scale != ks_last) { ks_last = g_prefs.knob_scale;  icons_knob_upload(renderer, ui_scale, g_prefs.knob_scale); }
        }
        const Uint64 pf0 = SDL_GetPerformanceCounter();
        begin_frame();
        draw_ui(synth, stats);
        titlebar_edge_cursor(window);         // resize arrows on the edges of a frameless window
        ImGui::Render();
        const Uint64 pf1 = SDL_GetPerformanceCounter();
        {   // window title: "* name - Average Synth Software" while there are unsaved changes
            const std::string title = std::string(synth.dirty ? "* " : "") +
                (synth.project_path.empty() ? std::string("untitled") : synth.project_path.filename().string()) + " - Average Synth Software";
            if (title != last_title) { SDL_SetWindowTitle(window, title.c_str());  last_title = title; }
        }

        SDL_RenderSetScale(renderer, ui_scale, ui_scale);   // some drivers drop the scale when the window is resized: set it every frame
        SDL_SetRenderDrawColor(renderer, 20, 20, 24, 255);
        SDL_RenderClear(renderer);
        pf_clear += (double)(SDL_GetPerformanceCounter() - pf1) * pf_ms;
        ui_render_draw_data(ImGui::GetDrawData(), renderer);
        const Uint64 pf2 = SDL_GetPerformanceCounter();
        SDL_RenderPresent(renderer);          // paced by FRAME_MS (while the window is resized: by vsync)
        const Uint64 pf3 = SDL_GetPerformanceCounter();
        pf_ui += (pf1 - pf0) * pf_ms;  pf_rend += (pf2 - pf1) * pf_ms;  pf_pres += (pf3 - pf2) * pf_ms;  ++pf_n;
        stats.frame_drawn();
        in_frame = false;
    };
    std::function<void()> resize_draw = [&]() {   // the window just changed size: paint it at the new size at once, so the new area is never left unpainted
        if (in_frame || !running || (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)) return;
        last_draw = SDL_GetTicks();
        draw_frame();
    };
    SDL_AddEventWatch([](void* ud, SDL_Event* ev) -> int {
        if (ev->type == SDL_WINDOWEVENT && ev->window.event == SDL_WINDOWEVENT_SIZE_CHANGED) (*static_cast<std::function<void()>*>(ud))();
        return 0;
    }, &resize_draw);

    const bool wm_debug = std::getenv("ASS_DEBUG_WM") != nullptr;      // ASS_DEBUG_WM=1 ./program 2> wm.log: every window and click event, for a bug report
    bool was_full = false;
    const bool busy_debug = std::getenv("ASS_DEBUG_BUSY") != nullptr;
    std::clock_t clock_last = std::clock();
    int busy_count[11] = {}, busy_loops = 0, busy_frames = 0;  Uint32 busy_t0 = SDL_GetTicks();
    while (running) {
        if (SDL_GetTicks() - last_raise_check > 250) {                   // a second copy was started: show this window
            last_raise_check = SDL_GetTicks();
            if (instance_raise_requested()) { SDL_ShowWindow(window);  SDL_RestoreWindow(window);  SDL_RaiseWindow(window); }
        }

        const bool minimized = (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0;
        const bool r_active = !SDL_TICKS_PASSED(SDL_GetTicks(), active_until), r_mouse = ImGui::IsAnyMouseDown(),
                   r_piano = synth.show_piano && synth.piano_recenter > 0, r_meters = meters_active(),
                   r_arec = arec::loading() || arec::input_active(), r_peak = ui_peak_holds_active(), r_psave = !g_prefs.power_save,
                   r_mute = synth.muted, r_export = audio_export_running() || ui_toast_active(), r_pad = audio_sample_any_active(),
                   r_trans = g_transport_running.load();
        const bool busy = !minimized && (r_active || r_mouse || r_piano || r_meters || r_arec || r_peak || r_psave || r_mute || r_export || r_pad || r_trans);
        if (busy_debug) {                      // ASS_DEBUG_BUSY=1: once a second, which reasons kept the loop at full rate, and the frames drawn
            const bool rs[10] = { r_active, r_mouse, r_piano, r_meters, r_arec, r_peak, r_psave, r_mute, r_export, r_pad };
            for (int i = 0; i < 10; ++i) busy_count[i] += rs[i];
            busy_count[10] += r_trans;  ++busy_loops;
            if (SDL_GetTicks() - busy_t0 >= 1000) {
                std::fprintf(stderr, "busy: active %d mouse %d piano %d meters %d arec %d peakhold %d nopowersave %d mute %d export/toast %d pad %d transport %d | loops %d frames %d\n",
                             busy_count[0], busy_count[1], busy_count[2], busy_count[3], busy_count[4], busy_count[5], busy_count[6], busy_count[7], busy_count[8], busy_count[9], busy_count[10], busy_loops, busy_frames);
                if (pf_n) std::fprintf(stderr, "frame ms (average of %d): UI %.2f  draw %.2f  present %.2f  | process CPU %.0f ms in the last second\n", pf_n, pf_ui / pf_n, pf_rend / pf_n, pf_pres / pf_n, 1000.0 * (double)(std::clock() - clock_last) / CLOCKS_PER_SEC);
                if (pf_n) std::fprintf(stderr, "draw split (ms per frame, %d ImGui commands -> %d SDL geometry calls per frame): setup %.2f  clip %.2f  scan %.2f  geometry %.2f  | clear+scale %.2f\n", g_render_split.cmds / pf_n, g_render_split.calls / pf_n, g_render_split.setup / pf_n, g_render_split.clip / pf_n, g_render_split.scan / pf_n, g_render_split.geom / pf_n, pf_clear / pf_n);
                g_render_split = RenderSplit();  pf_clear = 0;
                pf_ui = pf_rend = pf_pres = 0;  pf_n = 0;  clock_last = std::clock();
                for (int& c : busy_count) c = 0;
                busy_loops = busy_frames = 0;  busy_t0 = SDL_GetTicks();
            }
        }

        SDL_Event e;
        cpu_awake_update(g_prefs.keep_awake, g_prefs.keep_awake_duty, g_prefs.keep_awake_cores);
        const bool plug_fast = !busy && clap_wants_fast_poll();       // a plugin window is open: look at its timers / sockets every 15 ms, but do not redraw this window more often than usual
        bool got = SDL_WaitEventTimeout(&e, busy ? 1 : plug_fast ? 15 : IDLE_WAIT_MS) != 0;
        const bool had_event = got;
        while (got) {
            active_until = SDL_GetTicks() + ACTIVE_MS;
            // Tab belongs to the program (piano keys on/off). Keep it from ImGui, which would use it to jump to the next
            // slider and open that as a text box. While a text box is already open ImGui still gets it.
            const bool tab_key = (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) && e.key.keysym.scancode == SDL_SCANCODE_TAB;
            if (ui_scale != 1.0f && e.type == SDL_MOUSEMOTION) {            // pointer positions arrive in window pixels
                e.motion.x = (Sint32)std::lround(e.motion.x / ui_scale);
                e.motion.y = (Sint32)std::lround(e.motion.y / ui_scale);
            }
            if (!tab_key || io.WantTextInput) ImGui_ImplSDL2_ProcessEvent(&e);

            switch (e.type) {
                case SDL_QUIT:
                    request_quit();
                    break;
                case SDL_MOUSEBUTTONDOWN:
                    if (wm_debug) std::fprintf(stderr, "[%u ms] click at %d,%d (focus %d, flags 0x%x)\n", SDL_GetTicks(), e.button.x, e.button.y, SDL_GetKeyboardFocus() == window, SDL_GetWindowFlags(window));
                    break;
                case SDL_KEYDOWN:
                    if (io.WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) break;
                    if (visual_key_sequence(synth, e.key)) break;       // a hidden tab
                    if (!handle_key(synth, e.key)) request_quit();
                    break;
                case SDL_KEYUP:                                   // releases always go through, so a sounding note can end
                    if (!handle_key(synth, e.key)) request_quit();
                    break;
                case SDL_DROPFILE: {                               // a file dragged onto the window: the Pads tab loads it as a sample
                    int mx = 0, my = 0, gx = 0, gy = 0, wx = 0, wy = 0;
                    SDL_GetMouseState(&mx, &my);
                    SDL_GetGlobalMouseState(&gx, &gy);             // the pointer during an outside drag (the window gets no motion events then)
                    SDL_GetWindowPosition(window, &wx, &wy);
                    int ww = 0, wh = 0;  SDL_GetWindowSize(window, &ww, &wh);
                    if (gx - wx >= 0 && gy - wy >= 0 && gx - wx < ww && gy - wy < wh && (gx != 0 || gy != 0)) { mx = gx - wx;  my = gy - wy; }
                    if (e.drop.file) { ui_file_dropped(e.drop.file, (int)std::lround(mx / ui_scale), (int)std::lround(my / ui_scale));  SDL_free(e.drop.file); }
                    break;
                }
                case SDL_WINDOWEVENT:
                    if (wm_debug) {
                        int ww = 0, wh = 0, ow = 0, oh = 0;  SDL_GetWindowSize(window, &ww, &wh);  SDL_GetRendererOutputSize(renderer, &ow, &oh);
                        std::fprintf(stderr, "[%u ms] window event %d data %d,%d (flags 0x%x, window %dx%d, drawing %dx%d)\n", SDL_GetTicks(), (int)e.window.event, e.window.data1, e.window.data2, SDL_GetWindowFlags(window), ww, wh, ow, oh);
                    }
                    // Key-up events never arrive after focus is lost: release the notes being played live (and close the
                    // ones being recorded) so nothing sticks. Playback is not touched.
                    if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) synth.release_held_notes();
                    if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_RESIZED) resize_until = SDL_GetTicks() + 150;
                    break;
                default:
                    break;
            }
            got = SDL_PollEvent(&e) != 0;
        }
        {   // Leaving fullscreen: ask for the keyboard / pointer focus back and draw a while longer. Some window managers leave the window unfocused
            // (the first click on its buttons only focused it: two clicks), and on a tiling one (sway) the size that follows came after the last frame.
            const bool full_now = (SDL_GetWindowFlags(window) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0;
            if (was_full && !full_now) {
                SDL_RaiseWindow(window);  SDL_SetWindowInputFocus(window);
                SDL_RenderSetViewport(renderer, nullptr);
                active_until = SDL_GetTicks() + 1500;  resize_until = SDL_GetTicks() + 400;
            }
            if (was_full != full_now && g_fs_mouse_valid) {      // SDL keeps the pointer at the same place in the window, which moves it on the screen
                SDL_WarpMouseGlobal(g_fs_mouse_x, g_fs_mouse_y);  // (not possible on Wayland: the call just fails)
                g_fs_mouse_valid = false;
            }
            was_full = full_now;
        }
        // A mouse capture (SDL grabs the pointer while a button is held) that outlived the click: the Fullscreen button acts on the press, the window
        // changes while the button is still down, and the release never arrives. The capture then keeps the next click away from the window manager
        // (it landed on the program, 27 px above the window) and ImGui still thinks the button is down, so the next press is no press: two clicks.
        if ((SDL_GetWindowFlags(window) & SDL_WINDOW_MOUSE_CAPTURE) && !(SDL_GetGlobalMouseState(nullptr, nullptr) & (SDL_BUTTON_LMASK | SDL_BUTTON_MMASK | SDL_BUTTON_RMASK))) {
            SDL_CaptureMouse(SDL_FALSE);
            for (int b = 0; b < 3; ++b) if (io.MouseDown[b]) io.AddMouseButtonEvent(b, false);
            if (wm_debug) std::fprintf(stderr, "[%u ms] stuck mouse capture released\n", SDL_GetTicks());
        }
        if (g_tb_double.exchange(false)) {    // double-click on the custom title bar: maximize / restore, like a normal window's bar
            if (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) SDL_RestoreWindow(window); else SDL_MaximizeWindow(window);
        }
        {   // a finished audio take is added and starts to play with the song
            bool took = false;
            const std::string m = arec::poll(took);
            if (!m.empty()) { synth.status = m;  active_until = SDL_GetTicks() + ACTIVE_MS; }
        }
        clap_poll((double)g_sample_rate);      // CLAP plugins: their callbacks, and a new start when the device's rate changed
        midi_pump(synth);                     // MIDI keyboard messages that arrived (and the saved device, when it appears)
        {   // a controller that went away or came back by itself
            bool err = false;  const std::string n = midi_take_notice(err);
            if (!n.empty()) { ui_toast(n, err);  active_until = SDL_GetTicks() + ACTIVE_MS; }
        }
        if (synth.quit_now) running = false;  // the UI's "Save" / "Don't save"
        if (!running) break;
        if (minimized) continue;              // nothing to see, just keep waiting for events
        if (plug_fast && !had_event && SDL_GetTicks() - last_draw < IDLE_WAIT_MS) continue;     // (woken early for a plugin window only)
        {   // While the window is being resized, Present waits for the display's refresh (vsync): a new frame per refresh, no more, no busy loop.
            const bool resizing = !SDL_TICKS_PASSED(SDL_GetTicks(), resize_until);
#if SDL_VERSION_ATLEAST(2, 0, 18)
            const bool want_vsync = (resizing && resize_vsync) || g_prefs.vsync;  // the V-sync setting (turning it on just for a resize made the redraw late on XFCE / GNOME X11: off now; ASS_RESIZE_VSYNC=1 brings it back for testing)
            if (want_vsync && !vsync_on && !vsync_failed) { if (SDL_RenderSetVSync(renderer, 1) == 0) vsync_on = true; else vsync_failed = true; }
            else if (!want_vsync && vsync_on)             { SDL_RenderSetVSync(renderer, 0);  vsync_on = false; }
#endif
            const Uint32 frame_ms = g_prefs.fps_mode == 0 ? 33 : g_prefs.fps_mode == 1 ? 16 : 0;   // the frame rate limit: 30 fps, 60 fps, unlimited
            // Only the pointer moving (hover highlights) is no reason for 60 fps: 30 fps looks the same and costs half. Dragging, meters, playing keep the chosen rate.
            const bool hover_only = !(r_mouse || r_piano || r_meters || r_arec || r_peak || r_psave || r_mute || r_export || r_pad || r_trans);
            const Uint32 cap_ms = hover_only ? std::max<Uint32>(frame_ms, 33) : frame_ms;
            if (busy && SDL_GetTicks() - last_draw < cap_ms && !(resizing && vsync_on)) continue;   // the cap (also when vsync is not available)
        }     // between frames: go back to listening for keys
        last_draw = SDL_GetTicks();

        draw_frame();  ++busy_frames;

        if (synth.pending_font >= 0 && synth.pending_font_shown) {      // the "Loading ..." box is on screen: do the slow load now
            const int next = synth.pending_font;
            const fs::path proj = synth.pending_project;                 // set when a project is being opened
            synth.pending_font = -1;
            synth.pending_font_shown = false;
            synth.pending_project.clear();
            if (!proj.empty()) project_open(synth, proj);
            else               synth.select_soundfont(next);
            active_until = SDL_GetTicks() + ACTIVE_MS;                  // draw the result straight away
        }
    }

    // Cleanup
    std::cout << "\nClosing...\n";
    project_autosave_discard();               // a normal exit leaves no autosave behind
    g_prefs.win_w = norm_w;  g_prefs.win_h = norm_h;                 // window size for the next start
    g_prefs.win_max = (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) != 0;
    theme::shutdown();
    prefs_save(synth);
    midi_shutdown();
    project_copy_font_shutdown();  ui_sample_copy_shutdown();             // a soundfont copy that is running is finished first (a few seconds at most)
    cpu_awake_stop();
    audio_export_shutdown();                  // a running export is cancelled (its half-written file is removed)
    audio_close();                            // stop audio before freeing the soundfont
    icons_shutdown();
    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    unload_soundfont();

    std::cout << "Closed.\n";
    return 0;
}
