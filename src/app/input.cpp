#include "midi_in.h"
#include "input.h"

#include "synth.h"
#include "frame.h"

#include <cstdlib>
#include <string>
#include <unordered_map>

// Keyboard mapping: SDL scancode (physical key, layout independent) -> semitone offset from C
static const std::unordered_map<int, int> key_to_semitone = {
    {SDL_SCANCODE_A, 0},  {SDL_SCANCODE_W, 1},  {SDL_SCANCODE_S, 2},  {SDL_SCANCODE_E, 3},
    {SDL_SCANCODE_D, 4},  {SDL_SCANCODE_F, 5},  {SDL_SCANCODE_T, 6},  {SDL_SCANCODE_G, 7},
    {SDL_SCANCODE_Y, 8},  {SDL_SCANCODE_H, 9},  {SDL_SCANCODE_U, 10}, {SDL_SCANCODE_J, 11},
    {SDL_SCANCODE_K, 12}, {SDL_SCANCODE_O, 13}, {SDL_SCANCODE_L, 14}, {SDL_SCANCODE_P, 15},
    {SDL_SCANCODE_SEMICOLON, 16},
};

int key_piano_semitone(int scancode) {
    auto it = key_to_semitone.find(scancode);
    return it == key_to_semitone.end() ? -1 : it->second;
}

// Fullscreen: the window takes the whole screen (no bar, no panels); again gives it back as it was
// On a tiling window manager the fullscreen of the window is the manager's own (the one its fullscreen key uses): asked from the program with
// SDL, leaving fullscreen on sway left the window at the old size inside its tile. The manager's command acts on the focused window, ours.
static const char* tiling_fullscreen_command() {
    if (g_tiling_wm_name == "sway")     return "swaymsg fullscreen toggle";
    if (g_tiling_wm_name == "i3")       return "i3-msg fullscreen toggle";
    if (g_tiling_wm_name == "bspwm")    return "bspc node -t ~fullscreen";
    if (g_tiling_wm_name == "hyprland") return "hyprctl dispatch fullscreen 0";
    if (g_tiling_wm_name == "niri")     return "niri msg action fullscreen-window";
    return nullptr;
}

void toggle_fullscreen(Synth& s) {
    if (!g_window) return;
    if (const char* cmd = g_tiling_wm ? tiling_fullscreen_command() : nullptr) {
        const std::string tool = std::string(cmd).substr(0, std::string(cmd).find(' '));
        const std::string line = "command -v " + tool + " >/dev/null 2>&1 && { " + cmd + " >/dev/null 2>&1 & }";      // only when the tool exists
        if (std::system(line.c_str()) == 0) { s.status = "Fullscreen: done by " + g_tiling_wm_name;  return; }
    }
    const bool full = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP;
    SDL_GetGlobalMouseState(&g_fs_mouse_x, &g_fs_mouse_y);  g_fs_mouse_valid = true;
    if (SDL_SetWindowFullscreen(g_window, full ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP) == 0) s.status = full ? "Window mode" : "Fullscreen (F11 to leave)";
    else { g_fs_mouse_valid = false;  s.status = std::string("Fullscreen is not available here: ") + SDL_GetError(); }
}

// Input handling: returns false when the app should quit
bool handle_key(Synth& s, const SDL_KeyboardEvent& k) {
    const int sc = k.keysym.scancode;
    const bool down = (k.type == SDL_KEYDOWN);

    // Ctrl + key is a shortcut for the GUI (undo, copy, ...), never a piano key or an octave change.
    // Key releases still go through below, so a note that is already sounding can end.
    if (down && (k.keysym.mod & KMOD_CTRL)) return true;

    // Performance pads: Numpad 1-9 (a release always goes through), Numpad 0 = next bank
    if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9) {
        const int idx = sc - SDL_SCANCODE_KP_1;
        if (!down) s.pad_press(idx, false);
        else if (!k.repeat && s.pads.enabled) s.pad_press(idx, true);
        return true;
    }
    if (sc == SDL_SCANCODE_KP_0) {
        if (down && !k.repeat && s.pads.enabled) s.pad_next_bank();
        return true;
    }

    // Piano keys: releases must always go through, even if ImGui grabbed the keyboard meanwhile
    auto it = key_to_semitone.find(sc);
    if (it != key_to_semitone.end()) {
        if (down) { if (!k.repeat && s.keys_enabled) s.note_on(sc, it->second); }
        else s.note_off(sc);
        return true;
    }

    // Space is the sustain pedal: held = sustain on. Like the piano keys, its release always goes through.
    if (sc == SDL_SCANCODE_SPACE) {
        if (!k.repeat) s.pedal(down);
        return true;
    }

    if (!down || k.repeat) return true;

    switch (sc) {
        case SDL_SCANCODE_Z:     s.change_octave(-1);     break;
        case SDL_SCANCODE_X:     s.change_octave(+1);     break;
        case SDL_SCANCODE_LEFT:  s.change_preset(-1);     break;
        case SDL_SCANCODE_RIGHT: s.change_preset(+1);     break;
        case SDL_SCANCODE_UP:    s.change_soundfont(+1);  break;
        case SDL_SCANCODE_DOWN:  s.change_soundfont(-1);  break;
        case SDL_SCANCODE_LEFTBRACKET:  s.select_channel((s.channel + Synth::NUM_CHANNELS - 1) % Synth::NUM_CHANNELS);  break;   // previous channel (1 wraps to 16)
        case SDL_SCANCODE_RIGHTBRACKET: s.select_channel((s.channel + 1) % Synth::NUM_CHANNELS);                         break;   // next channel
        case SDL_SCANCODE_MINUS: s.change_master_db(-1);   break;
        case SDL_SCANCODE_EQUALS:s.change_master_db(+1);   break;
        case SDL_SCANCODE_M:     s.toggle_mute();         break;
        case SDL_SCANCODE_ESCAPE:s.panic();               break;
        // transport: the same as the Play / Stop / Rec buttons (while recording only Rec stops, as with the buttons)
        // Enter / F5 = Play / Pause, Backspace / F6 = Stop, R / F7 = Rec / Rec stop
        case SDL_SCANCODE_RETURN:
        case SDL_SCANCODE_KP_ENTER:
        case SDL_SCANCODE_F5:    if (!s.recording) s.toggle_play();                         break;
        case SDL_SCANCODE_BACKSPACE:
        case SDL_SCANCODE_F6:    if (!s.recording && (g_transport_running.load() || s.paused())) s.stop_button();  break;
        case SDL_SCANCODE_R:
        case SDL_SCANCODE_F7:    if (s.recording) s.stop_transport(); else s.start_recording();  break;
        case SDL_SCANCODE_F1:    s.show_help = !s.show_help; break;
        case SDL_SCANCODE_F8:    tap_request();           break;                    // tap tempo, like the Tap button (taken in the top bar; stopped only)
        case SDL_SCANCODE_F11:   toggle_fullscreen(s);    break;
        case SDL_SCANCODE_TAB:
            s.keys_enabled = !s.keys_enabled;
            if (!s.keys_enabled) s.release_keyboard_notes();
            s.status = s.keys_enabled ? "Keyboard piano keys on" : "Keyboard piano keys off (Tab to turn them on)";
            break;
        default: break;
    }
    return true;
}

void Synth::release_keyboard_notes() {
    for (const auto& kv : key_to_semitone) note_off(kv.first);
}
