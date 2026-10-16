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
//   ui.*, piano.*   the Dear ImGui tabs (Channels, Notes, Piano Roll, Tempo, Project, Settings) and the piano
//   project.*       .asproj save/load, .mid export, unsaved-changes tracking, autosave and recovery
//   prefs.*         saved settings (~/.config/average-synth-software/settings.conf)
//   instance.*      single-instance guard (a second copy shows a message and exits)
//   stats.h         CPU / memory / FPS readout
//
// SoundFonts
//   Searched in the system folders first, then in an "sf2" folder next to these files; all are listed in the dropdown.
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
//   - / =          volume down / up
//   M              mute          Space   panic (stop all sound)          Esc   quit (asks if unsaved)
//   Piano roll:    Ctrl+Z undo, Ctrl+Shift+Z / Ctrl+Y redo, Ctrl+C/X/V copy/cut/paste, Ctrl+A/D select all/none, Delete
//
// Mouse
//   Click or drag on the piano to play; the wheel scrolls it. With "By height" on, lower on a key = harder.
//   Channel list: 16 channels, each with its own instrument, volume, pan, velocity and mono/stereo setting.
//   Piano roll / drum grid: click and drag to add, move and resize notes (snap size is set in the roll).
//   Double-click a slider to reset it; Ctrl+click to type a value.
//
// CPU: the window is only redrawn when something happens (input, or 10 times a second for the readouts), so the
// FPS counter shows how often it was really drawn. A minimised window is not drawn at all.
//
// Note: SDL only receives keys while the window is focused (unlike evdev), so no "input" group is needed.
//
// License: free to use for any purpose, no warranty (see README.md).

#include <iostream>
#include <string>

#include <SDL.h>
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
#include "ui.h"
#include "prefs.h"
#include "project.h"
#include "instance.h"

int main(int argc, char* argv[]) {
    // One copy at a time: a second start asks the first to come to the front, tells the user, and ends
    if (!instance_acquire()) {
        std::cout << "Average Synth Software is already running.\n";
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Average Synth Software",
                                 "Average Synth Software is already open.\nThe open window is being brought to the front.", nullptr);
        return 0;
    }

    std::cout << "Initializing Average Synth Software...\n";
    prefs_load();

    // SoundFont: everything found on the system is listed in the GUI dropdown
    Synth synth;
    synth.fonts = find_soundfonts();          // system folders, then the local sf2 folder
    if (synth.fonts.empty()) {
        fs::path fallback = find_default_soundfont();
        if (!fallback.empty()) {
            std::cout << "No soundfonts found, using bundled " << fallback.string() << "\n";
            synth.fonts.push_back(fallback);
        }
    }
    std::string sf_path = pick_startup_soundfont(argc, argv, synth.fonts);
    if (sf_path.empty()) {
        std::cerr << "No .sf2 files found in the usual soundfont folders "
                     "(/usr/share/sounds/sf2, /usr/share/soundfonts, ~/.local/share/soundfonts, ~/.soundfonts)\n"
                     "or in an sf2 folder next to synth_gui.cpp, and the bundled TimGM6mb.sf2 "
                     "(also next to synth_gui.cpp) is missing.\n"
                     "You can also pass a path: ./AverageSynthSoftwareGUI /path/to/font.sf2\n";
        return 1;
    }
    if (!switch_soundfont(sf_path)) {
        std::cerr << "Could not load SoundFont (or it has no presets): " << sf_path << "\n";
        return 1;
    }

    for (size_t i = 0; i < synth.fonts.size(); ++i) {
        std::error_code ec;
        if (fs::equivalent(synth.fonts[i], sf_path, ec)) { synth.font_index = (int)i; break; }
    }
    synth.on_font_loaded();                   // instruments, channel state, name lists

    // SDL + window
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << "\n";
        unload_soundfont();
        return 1;
    }
    SDL_Window* window = SDL_CreateWindow("Average Synth Software",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 640, 600,
        SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED) : nullptr;
    if (!window || !renderer) {
        std::cerr << "SDL window/renderer failed: " << SDL_GetError() << "\n";
        if (renderer) SDL_DestroyRenderer(renderer);
        if (window) SDL_DestroyWindow(window);
        SDL_Quit();
        unload_soundfont();
        return 1;
    }
    SDL_SetWindowMinimumSize(window, 600, 500);

    // Dear ImGui
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;                 // don't write imgui.ini next to the binary
    ImGui::StyleColorsDark();
    ImGui_ImplSDL2_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer2_Init(renderer);

    // miniaudio playback
    if (!audio_open()) {
        std::cerr << "Failed to initialize audio output device.\n";
        ImGui_ImplSDLRenderer2_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        unload_soundfont();
        return 1;
    }
    prefs_apply(synth);                       // saved volume, metronome, latency, keyboard toggle
    synth.apply_volume();
    audio_start();

    // The audio thread already exists and keeps its priority. Make this (GUI) thread a little less important,
    // so when the CPU is busy the audio callback is served first. nice is per thread on Linux.
    (void)setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 5);

    std::cout << "Average Synth Software is running...\n";

    Stats stats;

    // Main loop, drawn on demand: at full speed (about 60 fps) while something is happening, otherwise only every
    // IDLE_WAIT_MS so the DSP/CPU readouts stay alive. The thread sleeps inside SDL_WaitEventTimeout in between.
    constexpr Uint32 IDLE_WAIT_MS = 100;      // idle redraw interval (10 per second)
    constexpr Uint32 ACTIVE_MS    = 300;      // keep drawing at full speed this long after any event
    Uint32 active_until = SDL_GetTicks() + ACTIVE_MS;

    project_mark_clean(synth);                // what is loaded now counts as saved
    synth.recover_file = project_find_autosave();   // a leftover autosave: the UI offers to recover it

    bool running = true;
    // Closing the window or pressing Esc: ask first when there are unsaved changes
    auto request_quit = [&]() { project_tick(synth, true);  if (synth.dirty) synth.ask_quit = true; else running = false; };
    std::string last_title;

    constexpr Uint32 FRAME_MS = 16;           // while busy: draw at most ~60 frames per second
    Uint32 last_draw = 0;
    Uint32 last_raise_check = 0;
    while (running) {
        if (SDL_GetTicks() - last_raise_check > 250) {                   // a second copy was started: show this window
            last_raise_check = SDL_GetTicks();
            if (instance_raise_requested()) { SDL_ShowWindow(window);  SDL_RestoreWindow(window);  SDL_RaiseWindow(window); }
        }

        const bool minimized = (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0;
        const bool busy = !minimized &&
                          (!SDL_TICKS_PASSED(SDL_GetTicks(), active_until) ||
                           ImGui::IsAnyMouseDown() ||          // dragging a slider or playing the piano
                           (synth.show_piano && synth.piano_recenter > 0) ||
                           meters_active() ||                  // bars still moving
                           g_transport_running.load());

        SDL_Event e;
        bool got = SDL_WaitEventTimeout(&e, busy ? 1 : IDLE_WAIT_MS) != 0;
        while (got) {
            active_until = SDL_GetTicks() + ACTIVE_MS;
            // Tab belongs to the program (piano keys on/off). Keep it from ImGui, which would use it to jump to the next
            // slider and open that as a text box. While a text box is already open ImGui still gets it.
            const bool tab_key = (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) && e.key.keysym.scancode == SDL_SCANCODE_TAB;
            if (!tab_key || io.WantTextInput) ImGui_ImplSDL2_ProcessEvent(&e);

            switch (e.type) {
                case SDL_QUIT:
                    request_quit();
                    break;
                case SDL_KEYDOWN:
                    if (e.type == SDL_KEYDOWN &&
                        (io.WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))) break;
                case SDL_KEYUP:
                    // Let ImGui keep keystrokes when a text field is active (key-ups still pass, see handle_key)
                    if (e.type == SDL_KEYDOWN && io.WantTextInput) break;
                    if (!handle_key(synth, e.key)) request_quit();
                    break;
                case SDL_WINDOWEVENT:
                    // Key-up events never arrive after focus is lost: release the notes being played live (and close the
                    // ones being recorded) so nothing sticks. Playback is not touched.
                    if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) synth.release_held_notes();
                    break;
                default:
                    break;
            }
            got = SDL_PollEvent(&e) != 0;
        }
        if (synth.quit_now) running = false;  // the UI's "Save" / "Don't save"
        if (!running) break;
        if (minimized) continue;              // nothing to see, just keep waiting for events
        if (busy && SDL_GetTicks() - last_draw < FRAME_MS) continue;     // between frames: go back to listening for keys
        last_draw = SDL_GetTicks();

        stats.update();
        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        draw_ui(synth, stats);
        ImGui::Render();
        {   // window title: "* name - Average Synth Software" while there are unsaved changes
            const std::string title = std::string(synth.dirty ? "* " : "") +
                (synth.project_path.empty() ? std::string("untitled") : synth.project_path.filename().string()) + " - Average Synth Software";
            if (title != last_title) { SDL_SetWindowTitle(window, title.c_str());  last_title = title; }
        }

        SDL_SetRenderDrawColor(renderer, 20, 20, 24, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), renderer);
        SDL_RenderPresent(renderer);          // paced by FRAME_MS, not vsync
        stats.frame_drawn();
    }

    // Cleanup
    std::cout << "\nClosing...\n";
    project_autosave_discard();               // a normal exit leaves no autosave behind
    prefs_save(synth);
    audio_close();                            // stop audio before freeing the soundfont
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
