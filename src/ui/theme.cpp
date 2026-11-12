#include "theme.h"
#include "imgui.h"

namespace theme {

static ImVec4 V(uint32_t c) { return ImGui::ColorConvertU32ToFloat4(c); }

// A colour that is nearly grey (the surfaces and lines of the dark theme: they turn over in the light theme, the coloured ones stay).
static bool grey(uint32_t c) {
    const int r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255;
    return std::max(r, std::max(g, b)) - std::min(r, std::min(g, b)) < 28;
}
static uint32_t flip(uint32_t c) {                 // 255 - x, a little softer at the bright end
    auto f = [](int x) { return std::clamp((int)std::lround(251.0 - 0.92 * x), 0, 255); };
    return rgba(f(c & 255), f((c >> 8) & 255), f((c >> 16) & 255), (int)(c >> 24));
}

// What the light theme keeps from the dark one: the piano's keys, the keyboard at the roll's left, and the text and outlines of the notes.
static bool keeps_in_light(int id) {
    switch (id) {
        case ROLL_KEY_WHITE: case ROLL_KEY_BLACK: case ROLL_KEY_DRUM_A: case ROLL_KEY_DRUM_B: case ROLL_KEY_LINE: case ROLL_KEY_LABEL: case ROLL_KEY_LABEL_DIM:
        case ROLL_KEY_OCTAVE: case ROLL_KEY_ON_LIT: case NOTE_TEXT_LIGHT: case NOTE_TEXT_DARK: case NOTE_OUTLINE: case NOTE_SEL_OUTLINE: case NOTE_PASTE_OUTLINE:
        case NOTE_PASTE_FILL: case CH_NUMBER: case PLAYHEAD: case ICON_BTN_HOVER: case MIX_HDR_TEXT: case PAD_TEXT: case PAD_TEXT_DOWN: case PAD_WAVE_DARK: case FXEQ_NODE_NUM:
        case FXEQ_NODE_SEL: case FXEQ_NODE_EDGE: return true;
        default: return false;
    }
}

// The accent colours of the interface (blue by default): a preset gives them another hue.
static bool accent_id(int id) {
    switch (id) {
        case UI_FRAME: case UI_FRAME_HOVER: case UI_FRAME_ACTIVE: case UI_BUTTON: case UI_BUTTON_HOVER: case UI_BUTTON_ACTIVE: case UI_HEADER: case UI_HEADER_HOVER:
        case UI_HEADER_ACTIVE: case UI_TAB: case UI_TAB_HOVER: case UI_TAB_ACTIVE: case UI_SLIDER_GRAB: case UI_SLIDER_GRAB_ACTIVE: case UI_CHECK: case UI_TITLE_ACTIVE:
        case CH_SELECT_BAR: case ROLL_SELECT_FILL: case ROLL_SELECT_LINE: case RULER_START:
        case BEND_KNOB: case BEND_KNOB_LIT: case ICON_BTN_ACTIVE: case XY_BG: case XY_GRID: case KNOB_TRACK: case KNOB_BODY: case KNOB_BODY_LIT: case KNOB_VALUE: case KNOB_VALUE_LIT: case MIX_STRIP_FRAME: case FXEQ_SPEC: case FXEQ_CURVE: case FXEQ_CURVE_FILL: case VIS_BAR_OK: case VIS_SPEC_LOW:
        case VIS_MOMENTARY: case VIS_SCOPE: case VIS_CORR_LINE: case PAD_ACTION: case PAD_ACTION_DOWN: case VIEWBAR_WIN: case VIEWBAR_WIN_EDGE: return true;
        default: return false;
    }
}

static Theme make_light() {
    Theme t;
    t.name = "Light";  t.light = true;
    for (int i = 0; i < COUNT; ++i) {
        const int g = defs()[i].group;
        if (g == G_UI || g == G_PIANO || g == G_CHCOL || g == G_VISUAL) continue;
        if (keeps_in_light(i) || !grey(t.c[i])) continue;
        t.c[i] = flip(t.c[i]);
    }
    auto set = [&](Id i, uint32_t c) { t.c[i] = c; };
    set(UI_TEXT, rgba(0, 0, 0)); set(UI_TEXT_DIM, rgba(153, 153, 153)); set(UI_WINDOW_BG, rgba(240, 240, 240)); set(UI_POPUP_BG, rgba(255, 255, 255, 250));
    set(UI_BORDER, rgba(0, 0, 0, 77)); set(UI_FRAME, rgba(255, 255, 255)); set(UI_TAB, rgba(195, 203, 213, 237)); set(UI_TAB_ACTIVE, rgba(152, 186, 225));
    set(UI_SCROLL_BG, rgba(250, 250, 250, 135)); set(UI_SCROLL_GRAB, rgba(176, 176, 176, 204)); set(UI_SLIDER_GRAB, rgba(66, 150, 250, 199));
    set(UI_SEPARATOR, rgba(99, 99, 99, 158)); set(KNOB_TEXT, rgba(0, 0, 0)); set(KNOB_BODY, rgba(196, 204, 218)); set(KNOB_BODY_LIT, rgba(222, 229, 241)); set(TOGGLE_OFF, rgba(165, 165, 172)); set(TOGGLE_OFF_TEXT, rgba(105, 105, 116)); set(UI_TITLE, rgba(245, 245, 245)); set(UI_TITLE_ACTIVE, rgba(209, 209, 209)); set(UI_DIM, rgba(51, 51, 51, 89)); set(UI_ICON, rgba(80, 86, 100)); set(UI_ICON_HOVER, rgba(0, 0, 0));
    set(TITLE_ICON, rgba(90, 95, 110)); set(TITLE_ICON_HOVER, rgba(0, 0, 0)); set(TITLE_GLYPH, rgba(50, 54, 66)); set(TITLE_BTN_HOVER, rgba(0, 0, 0, 28));
    set(PIANO_NAME_BLACK, rgba(210, 210, 216));
    set(TOAST_OK_TEXT, rgba(20, 90, 40)); set(TOAST_ERR_TEXT, rgba(140, 30, 25));
    set(LANE_GUIDE, rgba(0, 0, 0, 22));
    set(ROLL_SCALE, rgba(40, 150, 100, 26)); set(ROLL_TONIC, rgba(40, 150, 100, 60));
    return t;
}

// A dark theme from the default one: the accent colours get the hue `accent`, the grey surfaces a faint tint of the hue `surface`.
static Theme make_tinted(const char* name, float accent, float surface, float surf_sat, float surf_val) {
    Theme t;
    t.name = name;
    for (int i = 0; i < COUNT; ++i) {
        const int g = defs()[i].group;
        if (g == G_CHCOL) continue;
        if (accent_id(i)) t.c[i] = with_hue(t.c[i], accent);
        else if (g != G_PIANO && grey(t.c[i]) && (t.c[i] & 0xFFFFFF) != 0xFFFFFF && (t.c[i] & 0xFFFFFF) != 0) {
            float h, s, v;  rgb_to_hsv(t.c[i], h, s, v);
            t.c[i] = (hsv_to_rgba(surface, surf_sat, std::clamp(v * surf_val, 0.0f, 1.0f)) & 0x00FFFFFFu) | (t.c[i] & 0xFF000000u);
        }
    }
    return t;
}

std::vector<std::string> builtin_names() { return { "Dark", "Light", "Midnight", "Forest", "Amber" }; }
bool is_builtin(const std::string& name) { for (const auto& n : builtin_names()) if (n == name) return true;  return false; }
bool builtin(const std::string& name, Theme& out) {
    if (name == "Dark")     { out = Theme();  out.name = "Dark";  return true; }
    if (name == "Light")    { out = make_light();  return true; }
    if (name == "Midnight") { out = make_tinted("Midnight", 0.72f, 0.66f, 0.38f, 0.82f);  return true; }
    if (name == "Forest")   { out = make_tinted("Forest", 0.40f, 0.36f, 0.22f, 0.95f);  return true; }
    if (name == "Amber")    { out = make_tinted("Amber", 0.09f, 0.07f, 0.16f, 0.98f);  return true; }
    return false;
}

void apply() {
    const Theme& t = g_theme;
    ImGuiStyle& st = ImGui::GetStyle();
    if (t.light) ImGui::StyleColorsLight(&st); else ImGui::StyleColorsDark(&st);       // what the table does not name
    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = V(t.c[UI_TEXT]);                     c[ImGuiCol_TextDisabled] = V(t.c[UI_TEXT_DIM]);
    c[ImGuiCol_WindowBg] = V(t.c[UI_WINDOW_BG]);            c[ImGuiCol_PopupBg] = V(t.c[UI_POPUP_BG]);
    c[ImGuiCol_Border] = V(t.c[UI_BORDER]);
    c[ImGuiCol_FrameBg] = V(t.c[UI_FRAME]);                 c[ImGuiCol_FrameBgHovered] = V(t.c[UI_FRAME_HOVER]);   c[ImGuiCol_FrameBgActive] = V(t.c[UI_FRAME_ACTIVE]);
    c[ImGuiCol_Button] = V(t.c[UI_BUTTON]);                 c[ImGuiCol_ButtonHovered] = V(t.c[UI_BUTTON_HOVER]);   c[ImGuiCol_ButtonActive] = V(t.c[UI_BUTTON_ACTIVE]);
    c[ImGuiCol_Header] = V(t.c[UI_HEADER]);                 c[ImGuiCol_HeaderHovered] = V(t.c[UI_HEADER_HOVER]);   c[ImGuiCol_HeaderActive] = V(t.c[UI_HEADER_ACTIVE]);
    c[ImGuiCol_Tab] = V(t.c[UI_TAB]);                       c[ImGuiCol_TabHovered] = V(t.c[UI_TAB_HOVER]);         c[ImGuiCol_TabSelected] = V(t.c[UI_TAB_ACTIVE]);
    c[ImGuiCol_ScrollbarBg] = V(t.c[UI_SCROLL_BG]);         c[ImGuiCol_ScrollbarGrab] = V(t.c[UI_SCROLL_GRAB]);
    c[ImGuiCol_SliderGrab] = V(t.c[UI_SLIDER_GRAB]);        c[ImGuiCol_SliderGrabActive] = V(t.c[UI_SLIDER_GRAB_ACTIVE]);
    c[ImGuiCol_TitleBg] = V(t.c[UI_TITLE]);                 c[ImGuiCol_TitleBgActive] = V(t.c[UI_TITLE_ACTIVE]);   c[ImGuiCol_ModalWindowDimBg] = V(t.c[UI_DIM]);
    c[ImGuiCol_TitleBgCollapsed] = ImVec4(c[ImGuiCol_TitleBg].x, c[ImGuiCol_TitleBg].y, c[ImGuiCol_TitleBg].z, 0.51f);
    c[ImGuiCol_CheckMark] = V(t.c[UI_CHECK]);               c[ImGuiCol_Separator] = V(t.c[UI_SEPARATOR]);
    // the ones that follow the named colours
    auto mix = [](ImVec4 a, ImVec4 b, float k) { return ImVec4(a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k, a.w + (b.w - a.w) * k); };
    const ImVec4 white = t.light ? ImVec4(0, 0, 0, 1) : ImVec4(1, 1, 1, 1);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrabHovered] = mix(c[ImGuiCol_ScrollbarGrab], white, 0.18f);
    c[ImGuiCol_ScrollbarGrabActive] = mix(c[ImGuiCol_ScrollbarGrab], white, 0.34f);
    c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_ButtonHovered];       c[ImGuiCol_SeparatorActive] = c[ImGuiCol_ButtonActive];
    c[ImGuiCol_ResizeGrip] = c[ImGuiCol_Button];                    c[ImGuiCol_ResizeGripHovered] = c[ImGuiCol_ButtonHovered];   c[ImGuiCol_ResizeGripActive] = c[ImGuiCol_ButtonActive];
    c[ImGuiCol_TabDimmed] = mix(c[ImGuiCol_Tab], c[ImGuiCol_WindowBg], 0.6f);
    c[ImGuiCol_TabDimmedSelected] = mix(c[ImGuiCol_TabSelected], c[ImGuiCol_WindowBg], 0.4f);
    c[ImGuiCol_TextSelectedBg] = ImVec4(c[ImGuiCol_FrameBgHovered].x, c[ImGuiCol_FrameBgHovered].y, c[ImGuiCol_FrameBgHovered].z, 0.45f);
    c[ImGuiCol_NavCursor] = c[ImGuiCol_ButtonHovered];
    c[ImGuiCol_TableHeaderBg] = mix(c[ImGuiCol_WindowBg], c[ImGuiCol_Tab], 0.5f);
    c[ImGuiCol_TableBorderStrong] = c[ImGuiCol_Border];             c[ImGuiCol_TableBorderLight] = mix(c[ImGuiCol_Border], c[ImGuiCol_WindowBg], 0.6f);
    refresh();
}

void touch() { apply(); }

static fs::path working_path() { return dir() / ".working.theme"; }

bool select(const std::string& name) {
    Theme t;
    bool ok = builtin(name, t);
    if (!ok) {
        std::string text;
        const std::string n = clean_name(name);
        if (!n.empty() && read_file(dir() / (n + EXT), text)) {
            Theme probe;  std::string b;
            if (from_text(text, probe, &b)) {
                Theme loaded;  builtin(b == "light" ? "Light" : "Dark", loaded);                    // the colours the file does not name come from its base theme
                from_text(text, loaded);
                loaded.name = n;  t = loaded;  ok = true;
            }
        }
    }
    if (!ok) { builtin("Dark", t);  g_current = "Dark"; } else g_current = t.name;
    g_theme = t;  g_saved = t;
    apply();
    return ok;
}

void startup() {
    select(g_prefs.theme);
    std::string text;
    if (g_prefs.theme_working && read_file(working_path(), text)) {     // the edits that were not saved last time
        Theme w = g_theme;
        if (from_text(text, w)) { w.name = g_theme.name;  g_theme = w;  apply(); }
    }
}

void shutdown() {
    g_prefs.theme = g_current;
    g_prefs.theme_working = g_theme != g_saved;
    std::error_code ec;
    if (g_prefs.theme_working) write_file(working_path(), g_theme); else fs::remove(working_path(), ec);
}

}   // namespace theme
