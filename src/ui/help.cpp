#include "help.h"

#include "input.h"
#include "frame.h"
#include "synth.h"
#include "notenames.h"
#include "theme.h"

#include <SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <vector>

// ---------------------------------------------------------------- what the keys do
enum Cat { C_PIANO_W, C_PIANO_B, C_OCTAVE, C_INSTR, C_FONT, C_CHANNEL, C_VOLUME, C_MUTE, C_SUSTAIN, C_PANIC, C_TRANSPORT, C_KEYS, C_HELP, C_WINDOW, C_ROLL, C_PADS, C_COUNT };

struct CatInfo { const char* legend; };
static ImU32 cat_color(int cat) { return theme::col((theme::Id)(theme::HELP_CAT_00 + cat)); }
static const CatInfo CATS[C_COUNT] = {
    { "Piano keys (white notes)" },
    { "Piano keys (sharps and flats)" },
    { "Octave down / up" },
    { "Previous / next instrument" },
    { "Next / previous soundfont" },
    { "Previous / next channel" },
    { "Master volume down / up (1 dB)" },
    { "Master mute" },
    { "Sustain pedal (hold)" },
    { "Panic: stop all sound" },
    { "Play / Pause, Stop, Record" },
    { "Piano keys on / off" },
    { "This help window" },
    { "Fullscreen on / off" },
    { "Hold Ctrl: piano roll shortcuts" },
    { "Performance pads (Numpad 1-9; 0 = next bank)" },
};

struct Bind { Cat cat; char label[16]; const char* desc; };

// What the synth does with a key (input.cpp has the real handling), or false for a key it does not use.
// With Ctrl held a key is never a piano key or a program shortcut: it is a piano roll shortcut (or nothing).
static bool binding(const Synth& s, int sc, bool ctrl, bool shift, Bind& b) {
    if (ctrl) {
        auto roll = [&b](const char* label, const char* desc) { b.cat = C_ROLL; std::snprintf(b.label, sizeof(b.label), "%s", label); b.desc = desc; return true; };
        switch (sc) {
            case SDL_SCANCODE_Z:         return shift ? roll("Redo", "Ctrl+Shift+Z: redo (piano roll: notes; Control tab and the Control strip: controller data)")
                                                      : roll("Undo", "Ctrl+Z: undo (piano roll: notes; Control tab and the Control strip: controller data)");
            case SDL_SCANCODE_Y:         return roll("Redo", "Ctrl+Y: redo");
            case SDL_SCANCODE_C:         return roll("Copy", "Ctrl+C: copy the selected notes");
            case SDL_SCANCODE_X:         return roll("Cut", "Ctrl+X: copy the selected notes and remove them");
            case SDL_SCANCODE_V:         return roll("Paste", "Ctrl+V: paste the copied notes");
            case SDL_SCANCODE_A:         return roll("All", "Ctrl+A: select every note in the channel");
            case SDL_SCANCODE_D:         return roll("None", "Ctrl+D: clear the selection");
            case SDL_SCANCODE_DELETE:    return roll("Delete", "Delete the selected notes");
            case SDL_SCANCODE_BACKSPACE: return roll("Delete", "Delete the selected notes");
            default: return false;
        }
    }
    if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9) {                  // performance pads
        static char desc[192];
        const Pad& p = s.pads.pad[s.pads.bank][sc - SDL_SCANCODE_KP_1];
        b.cat = C_PADS;
        std::snprintf(b.label, sizeof(b.label), "%.15s", pad_label(p));
        std::snprintf(desc, sizeof desc, "Performance pad %d, bank %c: %s%s", sc - SDL_SCANCODE_KP_1 + 1, 'A' + s.pads.bank, pad_label(p), s.pads.enabled ? "" : " (pads are switched off in the Pads tab)");
        b.desc = desc;
        return true;
    }
    if (sc == SDL_SCANCODE_KP_0) {
        static char desc[64];
        b.cat = C_PADS;
        std::snprintf(b.label, sizeof(b.label), "Bank %c", 'A' + s.pads.bank);
        std::snprintf(desc, sizeof desc, "Switch the pad bank (now %c, next %c)", 'A' + s.pads.bank, 'A' + (s.pads.bank + 1) % PAD_BANKS);
        b.desc = desc;
        return true;
    }
    const int semi = key_piano_semitone(sc);
    if (semi >= 0) {
        const int note = 60 + 12 * s.octave_shift + semi;                       // base note 60 is C4 (middle C)
        std::snprintf(b.label, sizeof(b.label), "%s", notenames::name(note));
        const int pc = note % 12;
        b.cat  = (pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10) ? C_PIANO_B : C_PIANO_W;
        b.desc = s.keys_enabled ? "Piano key" : "Piano key (switched off: press Tab to turn the piano keys on)";
        return true;
    }
    auto set = [&b](Cat c, const char* label, const char* desc) { b.cat = c; std::snprintf(b.label, sizeof(b.label), "%s", label); b.desc = desc; return true; };
    switch (sc) {
        case SDL_SCANCODE_Z:      return set(C_OCTAVE, "Oct-", "Octave down");
        case SDL_SCANCODE_X:      return set(C_OCTAVE, "Oct+", "Octave up");
        case SDL_SCANCODE_LEFT:   return set(C_INSTR,  "Inst-", "Previous instrument on the selected channel");
        case SDL_SCANCODE_RIGHT:  return set(C_INSTR,  "Inst+", "Next instrument on the selected channel");
        case SDL_SCANCODE_UP:     return set(C_FONT,   "SF+", "Next soundfont");
        case SDL_SCANCODE_DOWN:   return set(C_FONT,   "SF-", "Previous soundfont");
        case SDL_SCANCODE_LEFTBRACKET:  return set(C_CHANNEL, "Ch-", "Previous channel (1 goes round to 16)");
        case SDL_SCANCODE_RIGHTBRACKET: return set(C_CHANNEL, "Ch+", "Next channel (16 goes round to 1)");
        case SDL_SCANCODE_MINUS:  return set(C_VOLUME, "Vol-", "Master volume down");
        case SDL_SCANCODE_EQUALS: return set(C_VOLUME, "Vol+", "Master volume up");
        case SDL_SCANCODE_M:      return set(C_MUTE,   "Mute", "Master mute / unmute");
        case SDL_SCANCODE_SPACE:  return set(C_SUSTAIN, "Sustain", "Sustain pedal: hold it and released keys keep ringing");
        case SDL_SCANCODE_ESCAPE: return set(C_PANIC,  "Panic", "Panic: stop all sound at once");
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_F5: return set(C_TRANSPORT, "Play", "Play / Pause (the Play button): Enter or F5");
        case SDL_SCANCODE_BACKSPACE: case SDL_SCANCODE_F6: return set(C_TRANSPORT, "Stop", "Stop: back to the start position (the Stop button): Backspace or F6");
        case SDL_SCANCODE_R: case SDL_SCANCODE_F7: return set(C_TRANSPORT, "Rec", "Record into the current channel / stop recording (the Rec button): R or F7");
        case SDL_SCANCODE_TAB:    return set(C_KEYS,   "Keys", "Turn the computer-keyboard piano keys on / off");
        case SDL_SCANCODE_F8:     return set(C_TRANSPORT, "Tap", "Tap tempo (the Tap button): F8, in the rhythm you want; the tempo shows on the Use button, and changes (stopped: the starting tempo, playing: from the next beat) when you click it");
        case SDL_SCANCODE_F1:     return set(C_HELP,   "Help", "Show / hide this window");
        case SDL_SCANCODE_F11:    return set(C_WINDOW, "Full", "Fullscreen: the window takes the whole screen; press again to go back");
        default: return false;
    }
}

// ---------------------------------------------------------------- the keyboard (standard full-size ANSI, 104 keys)
struct KeyDef { int sc; const char* label; float x, y, w, h; };      // in key units

static const std::vector<KeyDef>& keyboard() {
    static std::vector<KeyDef> k;
    if (!k.empty()) return k;
    auto add = [](int sc, const char* l, float x, float y, float w = 1.0f, float h = 1.0f) { k.push_back({ sc, l, x, y, w, h }); };
    // function row
    add(SDL_SCANCODE_ESCAPE, "Esc", 0, 0);
    static const char* FN[12] = { "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12" };
    for (int i = 0; i < 12; ++i) add(SDL_SCANCODE_F1 + i, FN[i], 2.0f + i + 0.5f * (i / 4) , 0);
    add(SDL_SCANCODE_PRINTSCREEN, "PrtSc", 15.25f, 0);  add(SDL_SCANCODE_SCROLLLOCK, "ScrLk", 16.25f, 0);  add(SDL_SCANCODE_PAUSE, "Pause", 17.25f, 0);
    // number row
    float y = 1.5f;
    add(SDL_SCANCODE_GRAVE, "`", 0, y);
    static const char* NUM[10] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0" };
    for (int i = 0; i < 10; ++i) add(SDL_SCANCODE_1 + i, NUM[i], 1.0f + i, y);
    add(SDL_SCANCODE_MINUS, "-", 11, y);  add(SDL_SCANCODE_EQUALS, "=", 12, y);  add(SDL_SCANCODE_BACKSPACE, "Bksp", 13, y, 2.0f);
    add(SDL_SCANCODE_INSERT, "Ins", 15.25f, y);  add(SDL_SCANCODE_HOME, "Home", 16.25f, y);  add(SDL_SCANCODE_PAGEUP, "PgUp", 17.25f, y);
    add(SDL_SCANCODE_NUMLOCKCLEAR, "Num", 18.5f, y);  add(SDL_SCANCODE_KP_DIVIDE, "/", 19.5f, y);  add(SDL_SCANCODE_KP_MULTIPLY, "*", 20.5f, y);  add(SDL_SCANCODE_KP_MINUS, "-", 21.5f, y);
    // Q row
    y = 2.5f;
    add(SDL_SCANCODE_TAB, "Tab", 0, y, 1.5f);
    static const int QROW[10] = { SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_E, SDL_SCANCODE_R, SDL_SCANCODE_T, SDL_SCANCODE_Y, SDL_SCANCODE_U, SDL_SCANCODE_I, SDL_SCANCODE_O, SDL_SCANCODE_P };
    static const char* QL[10] = { "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" };
    for (int i = 0; i < 10; ++i) add(QROW[i], QL[i], 1.5f + i, y);
    add(SDL_SCANCODE_LEFTBRACKET, "[", 11.5f, y);  add(SDL_SCANCODE_RIGHTBRACKET, "]", 12.5f, y);  add(SDL_SCANCODE_BACKSLASH, "\\", 13.5f, y, 1.5f);
    add(SDL_SCANCODE_DELETE, "Del", 15.25f, y);  add(SDL_SCANCODE_END, "End", 16.25f, y);  add(SDL_SCANCODE_PAGEDOWN, "PgDn", 17.25f, y);
    add(SDL_SCANCODE_KP_7, "7", 18.5f, y);  add(SDL_SCANCODE_KP_8, "8", 19.5f, y);  add(SDL_SCANCODE_KP_9, "9", 20.5f, y);  add(SDL_SCANCODE_KP_PLUS, "+", 21.5f, y, 1.0f, 2.0f);
    // A row
    y = 3.5f;
    add(SDL_SCANCODE_CAPSLOCK, "Caps", 0, y, 1.75f);
    static const int AROW[9] = { SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F, SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_L };
    static const char* AL[9] = { "A", "S", "D", "F", "G", "H", "J", "K", "L" };
    for (int i = 0; i < 9; ++i) add(AROW[i], AL[i], 1.75f + i, y);
    add(SDL_SCANCODE_SEMICOLON, ";", 10.75f, y);  add(SDL_SCANCODE_APOSTROPHE, "'", 11.75f, y);  add(SDL_SCANCODE_RETURN, "Enter", 12.75f, y, 2.25f);
    add(SDL_SCANCODE_KP_4, "4", 18.5f, y);  add(SDL_SCANCODE_KP_5, "5", 19.5f, y);  add(SDL_SCANCODE_KP_6, "6", 20.5f, y);
    // Z row
    y = 4.5f;
    add(SDL_SCANCODE_LSHIFT, "Shift", 0, y, 2.25f);
    static const int ZROW[7] = { SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_C, SDL_SCANCODE_V, SDL_SCANCODE_B, SDL_SCANCODE_N, SDL_SCANCODE_M };
    static const char* ZL[7] = { "Z", "X", "C", "V", "B", "N", "M" };
    for (int i = 0; i < 7; ++i) add(ZROW[i], ZL[i], 2.25f + i, y);
    add(SDL_SCANCODE_COMMA, ",", 9.25f, y);  add(SDL_SCANCODE_PERIOD, ".", 10.25f, y);  add(SDL_SCANCODE_SLASH, "/", 11.25f, y);  add(SDL_SCANCODE_RSHIFT, "Shift", 12.25f, y, 2.75f);
    add(SDL_SCANCODE_UP, "Up", 16.25f, y);
    add(SDL_SCANCODE_KP_1, "1", 18.5f, y);  add(SDL_SCANCODE_KP_2, "2", 19.5f, y);  add(SDL_SCANCODE_KP_3, "3", 20.5f, y);  add(SDL_SCANCODE_KP_ENTER, "Ent", 21.5f, y, 1.0f, 2.0f);
    // bottom row
    y = 5.5f;
    add(SDL_SCANCODE_LCTRL, "Ctrl", 0, y, 1.25f);  add(SDL_SCANCODE_LGUI, "Win", 1.25f, y, 1.25f);  add(SDL_SCANCODE_LALT, "Alt", 2.5f, y, 1.25f);
    add(SDL_SCANCODE_SPACE, "Space", 3.75f, y, 6.25f);
    add(SDL_SCANCODE_RALT, "Alt", 10.0f, y, 1.25f);  add(SDL_SCANCODE_RGUI, "Win", 11.25f, y, 1.25f);  add(SDL_SCANCODE_APPLICATION, "Menu", 12.5f, y, 1.25f);  add(SDL_SCANCODE_RCTRL, "Ctrl", 13.75f, y, 1.25f);
    add(SDL_SCANCODE_LEFT, "Left", 15.25f, y);  add(SDL_SCANCODE_DOWN, "Down", 16.25f, y);  add(SDL_SCANCODE_RIGHT, "Right", 17.25f, y);
    add(SDL_SCANCODE_KP_0, "0", 18.5f, y, 2.0f);  add(SDL_SCANCODE_KP_PERIOD, ".", 20.5f, y);
    return k;
}

// ---------------------------------------------------------------- drawing
static ImU32 mix_white(ImU32 c, float t) {                                // lighter version of a colour, for pressed keys
    const int r = (c >> IM_COL32_R_SHIFT) & 255, g = (c >> IM_COL32_G_SHIFT) & 255, b = (c >> IM_COL32_B_SHIFT) & 255;
    return IM_COL32((int)(r + (255 - r) * t), (int)(g + (255 - g) * t), (int)(b + (255 - b) * t), 255);
}

// Text no wider than `max_w`: the font shrinks for long labels. Returns the size used.
static void text_fit(ImDrawList* dl, const char* text, ImVec2 center, float max_w, float max_size, ImU32 col) {
    ImFont* font = ImGui::GetFont();
    const float base = ImGui::GetFontSize();
    const ImVec2 full = font->CalcTextSizeA(base, FLT_MAX, 0.0f, text);
    float size = std::min(max_size, base);
    if (full.x * (size / base) > max_w) size = std::max(7.0f, base * max_w / full.x);
    const ImVec2 sz = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    dl->AddText(font, size, ImVec2(center.x - sz.x * 0.5f, center.y - sz.y * 0.5f), col, text);
}

static bool ctrl_held_now() {
    const Uint8* k = SDL_GetKeyboardState(nullptr);
    return k && (k[SDL_SCANCODE_LCTRL] || k[SDL_SCANCODE_RCTRL]);
}

void draw_help(Synth& s) {
    static bool was_open = false;
    if (!s.show_help) { was_open = false; return; }

    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, g_tb_logical_h));                   // below our own title bar, when there is one
    ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, std::max(1.0f, io.DisplaySize.y - g_tb_logical_h)));
    if (!was_open) ImGui::SetNextWindowFocus();                           // on top of the main window from the first frame
    was_open = true;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::ColorConvertU32ToFloat4(TC(HELP_BG)));
    ImGui::Begin("Keyboard help", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleColor();

    // header: title on the left, Close on the right
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Keyboard help");
    ImGui::SameLine();
    ImGui::TextDisabled(ctrl_held_now() ? "(Ctrl held: piano roll shortcuts)" : "(keys light up while you press them)");
    {
        const float pad = ImGui::GetStyle().FramePadding.x * 2;
        const float bw = ImGui::CalcTextSize("Close (F1)").x + pad, aw = ImGui::CalcTextSize("About").x + pad;
        ImGui::SameLine(ImGui::GetWindowWidth() - bw - aw - ImGui::GetStyle().ItemSpacing.x - ImGui::GetStyle().WindowPadding.x);
        if (ImGui::Button("About", ImVec2(aw, 0))) s.show_about = !s.show_about;
        ImGui::SameLine();
        if (ImGui::Button("Close (F1)", ImVec2(bw, 0))) s.show_help = false;
    }
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0, 2));

    // keyboard
    const std::vector<KeyDef>& keys = keyboard();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float total_units = 22.5f;
    const float u = std::floor(ImGui::GetContentRegionAvail().x / total_units * 2.0f) / 2.0f;   // key size in px
    const float gap = 2.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Uint8* down = SDL_GetKeyboardState(nullptr);
    const bool ctrl  = down && (down[SDL_SCANCODE_LCTRL]  || down[SDL_SCANCODE_RCTRL]);
    const bool shift = down && (down[SDL_SCANCODE_LSHIFT] || down[SDL_SCANCODE_RSHIFT]);

    const KeyDef* hover = nullptr;
    Bind hover_bind{};  bool hover_bound = false;
    for (const KeyDef& kd : keys) {
        const ImVec2 a(origin.x + kd.x * u, origin.y + kd.y * u);
        const ImVec2 b(origin.x + (kd.x + kd.w) * u - gap, origin.y + (kd.y + kd.h) * u - gap);
        const bool pressed = down && down[kd.sc];
        Bind bd{};
        const bool bound = binding(s, kd.sc, ctrl, shift, bd);
        const bool dim = bound && !s.keys_enabled && (bd.cat == C_PIANO_W || bd.cat == C_PIANO_B);

        ImU32 fill = bound ? cat_color(bd.cat) : TC(HELP_KEY);
        if (dim) fill = TC(HELP_KEY_DIM);
        ImU32 text = bound ? TC(HELP_KEY_BOUND_TEXT) : TC(HELP_KEY_TEXT);
        if (pressed) { fill = mix_white(fill, 0.72f); text = TC(HELP_KEY_DOWN_TEXT); }
        dl->AddRectFilled(a, b, fill);
        if (pressed) dl->AddRect(a, b, TC(HELP_KEY_DOWN_EDGE), 0.0f, 0, 2.0f);
        else         dl->AddRect(a, b, TCA(HELP_KEY_DOWN_TEXT, 90));

        const float kw = b.x - a.x, kh = b.y - a.y;
        if (bound && kw < 40.0f * 2) {
            // cap name small in the corner, what it does in the middle
            ImFont* font = ImGui::GetFont();
            dl->AddText(font, 8.0f, ImVec2(a.x + 2.5f, a.y + 1.0f), pressed ? TCA(HELP_KEY_DOWN_TEXT, 200) : TCA(HELP_KEY_BOUND_TEXT, 170), kd.label);
            text_fit(dl, bd.label, ImVec2((a.x + b.x) * 0.5f, a.y + kh * 0.64f), kw - 3.0f, 11.0f, text);
        } else if (bound) {                                               // wide key (Space): name and action side by side
            char both[32];
            std::snprintf(both, sizeof(both), "%s", bd.label);
            text_fit(dl, both, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), kw - 6.0f, 12.0f, text);
        } else {
            text_fit(dl, kd.label, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), kw - 4.0f, 12.0f, text);
        }

        if (ImGui::IsMouseHoveringRect(a, b) && ImGui::IsWindowHovered()) { hover = &kd;  hover_bind = bd;  hover_bound = bound; }
    }
    ImGui::Dummy(ImVec2(total_units * u, 6.5f * u));
    if (hover && hover_bound) ImGui::SetTooltip("%s: %s", hover->label, hover_bind.desc);

    // legend
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::Separator();
    ImGui::Text("What the keys do");
    ImGui::Spacing();
    static const char* KEYS_TEXT[C_COUNT] = { "A S D F G H J K L ;", "W E T Y U O P", "Z / X", "Left / Right", "Up / Down", "[ / ]", "-  /  =", "M", "Space", "Esc", "Enter / Bksp / R", "Tab", "F1", "F11", "Ctrl + C X V Z Y A D" };
    const float line_h = ImGui::GetTextLineHeightWithSpacing();
    const float keys_x = ImGui::GetTextLineHeight() + 8.0f;                        // keys column, after the colour swatch
    const float desc_x = keys_x + ImGui::CalcTextSize("Ctrl + C X V Z Y A D").x + 16.0f;
    const ImVec2 lstart = ImGui::GetCursorScreenPos();
    for (int i = 0; i < C_COUNT; ++i) {
        const ImVec2 p(lstart.x, lstart.y + i * line_h);
        const float sq = ImGui::GetTextLineHeight() - 2.0f;
        dl->AddRectFilled(ImVec2(p.x, p.y + 1), ImVec2(p.x + sq, p.y + 1 + sq), cat_color(i));
        dl->AddText(ImVec2(p.x + keys_x, p.y), TC(HELP_LEGEND_KEYS), KEYS_TEXT[i]);
        dl->AddText(ImVec2(p.x + desc_x, p.y), TC(HELP_LEGEND), CATS[i].legend);
    }
    ImGui::Dummy(ImVec2(0, C_COUNT * line_h));

    ImGui::Separator();
    ImGui::TextDisabled("Piano roll (when it has focus)");
    ImGui::Text("Ctrl+Z undo     Ctrl+Shift+Z or Ctrl+Y redo     Ctrl+C / X / V copy, cut, paste");
    ImGui::Text("Ctrl+A / D select all / none     Delete or Backspace delete the selected notes");
    ImGui::TextDisabled("Control tab");
    ImGui::Text("Ctrl+Z undo     Ctrl+Shift+Z or Ctrl+Y redo     (controller edits only)");
    ImGui::Text("Left-drag draw     Right-drag erase     Wheel scroll     Ctrl+wheel zoom");
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Text("Mouse");
    ImGui::TextDisabled("(the line at the bottom of the window also explains whatever the pointer is over)");
    {
        static const char* ROWS[][2] = {
            { "Piano roll, pencil",      "Click: add a note (drag sideways for its length). Drag a note to move it, its right end to resize. Right-click: delete." },
            { "Piano roll, cursor",      "Drag a box to select (Ctrl adds to the selection). Drag a note to move it. Right-click: delete. Shift switches pencil / cursor." },
            { "Drum grid",               "Click to add or remove a hit; drag to paint a row." },
            { "Ruler",                   "Click or drag to set the start position; it also jumps while playing. Right-drag marks the loop region (beat-snapped), right-click clears it." },
            { "Marker row",              "The purple flags under the bar numbers. Double-click an empty spot (or right-click) to add one, click a flag to jump there, right-click it to rename or delete. They are written to an exported .mid and read back on import." },
            { "Key",                     "Key in the Piano Roll toolbar: the notes of that scale are tinted in the roll. It never changes a note; it is saved in the project and as the key signature of an exported .mid." },
            { "Piano roll and Control",  "Wheel: scroll up/down. Shift+wheel: scroll sideways. Ctrl+wheel: zoom." },
            { "Control tab",             "Drag to draw (or stamp the chosen shape). Drag a point to move it. Right-drag erases. Sustain: drag draws an On bar." },
            { "Channel previews",        "Click selects a channel. Drag scrolls them while stopped. Shift+wheel scrolls sideways." },
            { "Knobs and sliders",       "Drag (Shift = fine), wheel, double-click or right-click on a slider to reset." },
            { "Pitch / mod pad",         "Drag left-right: pitch bend (springs back). Up: modulation (stays). Double-click: centre both." },
            { "On-screen piano",         "Hold a key to play it; drag across keys to glide. Lower on a key plays harder when 'By height' is on." },
        };
        if (ImGui::BeginTable("##mouse", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("##where", ImGuiTableColumnFlags_WidthFixed, 190.0f);
            ImGui::TableSetupColumn("##what", ImGuiTableColumnFlags_WidthStretch);
            for (const auto& r : ROWS) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(r[0]);
                ImGui::TableSetColumnIndex(1); ImGui::TextWrapped("%s", r[1]);
            }
            ImGui::EndTable();
        }
    }
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("Piano keys start at C%d (octave %+d). Keys are the physical positions, so other keyboard layouts play the same notes.", 4 + s.octave_shift, s.octave_shift);
    ImGui::PopStyleColor();

    ImGui::End();
}
