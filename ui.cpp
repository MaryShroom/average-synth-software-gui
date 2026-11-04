#include "ui.h"
#include "midi_in.h"

#include "audio.h"
#include "piano.h"
#include "synth.h"
#include "imgui.h"
#include "imfilebrowser.h"
#include "project.h"
#include "export_audio.h"
#include "lossy.h"
#include "notenames.h"
#include "prefs.h"
#include "uifont.h"
#include "version.h"
#include "knob.h"
#include "toggle.h"
#include "xypad.h"
#include "bendmod.h"
#include "eqpreset.h"
#include "samplefolder.h"
#include "package.h"
#include "padpreset.h"
#include "help.h"
#include "ctl_edit.h"
#include "hint.h"
#include "icons.h"
#include "frame.h"
#include "input.h"
#include <SDL.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cassert>
#include <cstdint>
#include <iterator>
#include <string>
#include <cmath>
#include <vector>

static float meter_pos(float peak) {                  // linear peak -> 0..1 on a -60..0 dB scale
    if (peak <= 0.001f) return 0.0f;
    return std::clamp((20.0f * std::log10(peak) + 60.0f) / 60.0f, 0.0f, 1.0f);
}

constexpr float BAR_W = 6.0f, BAR_GAP = 2.0f;
constexpr float BARS_W = 2 * BAR_W + BAR_GAP;

// Two vertical bars (left, right), top-left corner at p, h tall. Draws only, doesn't move the cursor.
static bool g_peak_holds_busy = false;                                  // set while any peak line is above the floor (checked once per frame)
static bool g_sample_copy_busy = false;                                 // a sample is being copied: frames are needed for the progress bar
bool ui_peak_holds_active() { const bool b = g_peak_holds_busy;  g_peak_holds_busy = false;  return b || g_sample_copy_busy; }

// The two level bars. A thin peak line sits at the highest recent level of each bar, stays for a moment, then falls slowly (like Audacity's
// meter); it is kept per bar in the window's state storage, keyed by the ID stack, so every strip has its own.
static void draw_level_bars(ImVec2 p, float l, float r, float h) {
    const float pad = 3.0f, bh = h - 2 * pad;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiStorage* st = ImGui::GetStateStorage();
    const ImGuiID k0 = ImGui::GetID("##peakhold");
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
    const float v[2] = { meter_pos(l), meter_pos(r) };
    for (int i = 0; i < 2; ++i) {
        const ImVec2 a(p.x + i * (BAR_W + BAR_GAP), p.y + pad), b(a.x + BAR_W, a.y + bh);
        dl->AddRectFilled(a, b, IM_COL32(15, 15, 18, 255));
        const ImU32 col = v[i] > 0.9f ? IM_COL32(230, 70, 60, 255)
        : v[i] > 0.7f ? IM_COL32(230, 200, 60, 255) : IM_COL32(70, 200, 110, 255);
        dl->AddRectFilled(ImVec2(a.x, b.y - bh * v[i]), b, col);

        const ImGuiID kh = k0 + (ImGuiID)(2 * i), ka = kh + 1;           // the held level, and how long it has been held
        float hold = st->GetFloat(kh, 0.0f), age = st->GetFloat(ka, 0.0f) + dt;
        if (v[i] >= hold) { hold = v[i];  age = 0.0f; }
        else if (age > 1.2f) hold = std::max(v[i], hold - 0.35f * dt);   // after 1.2 s it falls about 21 dB per second
        if (hold < 0.01f) hold = 0.0f;
        st->SetFloat(kh, hold);  st->SetFloat(ka, age);
        if (hold > 0.0f) {
            g_peak_holds_busy = true;
            const float y = std::clamp(b.y - bh * hold, a.y, b.y - 1.0f);
            const ImU32 pc = hold > 0.9f ? IM_COL32(255, 120, 110, 255) : hold > 0.7f ? IM_COL32(255, 235, 120, 255) : IM_COL32(150, 255, 190, 255);
            dl->AddRectFilled(ImVec2(a.x, y), ImVec2(b.x, y + 1.5f), pc);
        }
    }
}

// Draws txt inside the Selectable that was just submitted: pad_l from its left edge, centred vertically.
static void item_text(const char* txt, float pad_l = 10.0f) {
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    const float y = mn.y + (mx.y - mn.y - ImGui::GetTextLineHeight()) * 0.5f;
    ImGui::GetWindowDrawList()->AddText(ImVec2(mn.x + pad_l, y), ImGui::GetColorU32(ImGuiCol_Text), txt);
}

// Channel names where a channel is mentioned: ch_text for sentences ("Channel 3" or "Channel 3 (Lead)"), ch_item for list rows ("3  Lead  - Piano 1",
// or "3  Piano 1" when the channel has no name).
static std::string ch_text(const Synth& s, int c) {
    std::string t = "Channel " + std::to_string(c + 1);
    if (!s.ch[c].name.empty()) t += " (" + s.ch[c].name + ")";
    return t;
}
static std::string ch_item(const Synth& s, int c, const std::string& rest) {
    char n[16];  std::snprintf(n, sizeof n, "%2d", c + 1);
    std::string t = std::string(n) + "  ";
    if (s.ch[c].name.empty()) return t + rest;
    return t + s.ch[c].name + (rest.empty() ? std::string() : "  - " + rest);
}

// The channel name box: a small popup that opens on a double-click or right-click on a channel's label.
// Call it every frame right after the label item (same ID stack); open = true on the frame that asks for it.
// Enter applies, Esc / a click elsewhere cancels, an empty name goes back to "Channel N".
static void channel_rename_popup(Synth& s, int c, bool open) {
    static char buf[40];
    if (open) { std::snprintf(buf, sizeof buf, "%s", s.ch[c].name.c_str());  ImGui::OpenPopup("##chrename"); }
    if (ImGui::BeginPopup("##chrename")) {
        ImGui::Text("Name of channel %d", c + 1);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(220.0f);
        bool apply = ImGui::InputTextWithHint("##chname", "Channel N (the default)", buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        if (ImGui::Button("OK")) apply = true;
        ImGui::SameLine();
        if (ImGui::Button("Default name")) { buf[0] = 0;  apply = true; }
        if (apply) { s.ch[c].name = clean_channel_name(buf);  ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
}

// ---- playhead follow (Channels previews, piano roll, Control tab) ----
// Page: when the playhead reaches the right edge, the view jumps so it sits at follow_pos % again.
// Smooth: the view scrolls continuously once the playhead is past follow_pos %. Off: the view stays where it is.
// Both start the view over when the playhead is left of it (a restart or a new start position).
// start = first tick shown, width = ticks shown, returns the new first tick.
// Scrolling by hand while the song plays pauses following (until Play / Stop, a click on the ruler or on the Follow button).
static bool  g_follow_paused = false;
static void follow_user_scrolled() { if (g_transport_running.load()) g_follow_paused = true; }   // the user scrolled by hand while the song plays
static float g_follow_expect = -1.0f;          // the scroll position the program set last frame in the roll / Control tab (< 0: none)

// How many ticks from the left edge of the time area the playhead sits, for "playhead at N%". `lane_w` is the time area in pixels; `key_w` the fixed
// column left of it (the piano keys, the drum names; 0 for the previews). The percentage is measured over the whole view, that column included, so 50% is
// the middle of the window, not of the lane (which would look pushed to the right by half the key column).
static int64_t follow_lead_ticks(float lane_w, float key_w, float tick_px) {
    float px = (lane_w + key_w) * (float)(g_prefs.follow_pos / 100.0) - key_w;
    px = std::clamp(px, 0.0f, lane_w * 0.99f);                          // 0% = the left edge, 100% = the right edge
    return (int64_t)(px / tick_px);
}

static int64_t follow_view_start(int64_t start, int64_t width, int64_t cur_tick, int64_t lead) {
    const int mode = g_prefs.follow_mode;
    if (mode == 2 || g_follow_paused || width <= 0) return start;
    if (cur_tick < start) return std::max<int64_t>(0, cur_tick - lead);
    const int64_t at = cur_tick - start;
    if (mode == 1) return at > lead ? cur_tick - lead : start;
    return at >= width - width / 32 ? std::max<int64_t>(0, cur_tick - lead) : start;
}

// Where to draw the playhead in the piano roll / Control tab. The scroll position set this frame only takes effect next frame,
// so a playhead drawn at its true tick wobbles against the window while the view follows it smoothly (the clock moves in
// audio-buffer steps). While Smooth is locked on, draw it at the fixed spot instead, the way the previews do.
static float playhead_x(float x_tick0, float x_l, float tick_px, int64_t cur_tick, float scroll_x, float visible_w, float key_w) {
    const float true_x = x_tick0 + cur_tick * tick_px;
    if (g_prefs.follow_mode != 1 || g_follow_paused) return true_x;
    const int64_t first = (int64_t)std::floor(scroll_x / tick_px);
    const int64_t lead  = follow_lead_ticks(visible_w, key_w, tick_px);
    return cur_tick - first >= lead ? std::floor(x_l + lead * tick_px) : true_x;
}

// Width in pixels of the part of the roll / Control tab where time is drawn: inside the border and the vertical scroll bar, right of the keys.
// (The window width is wider than that, and the playhead position in per cent would be measured against the wrong width.) Call inside the child.
static float view_lane_w(float key_w) {
    return std::max(1.0f, ImGui::GetContentRegionAvail().x - key_w);
}

// The roll's / Control tab's part of following: scrolls the view, and notices when somebody else did (the wheel, the scroll bar).
static void follow_scroll(float tick_px, float key_w, int64_t cur_tick) {
    const float sx = ImGui::GetScrollX();
    // Following only stops on purpose (follow_user_scrolled: the wheel, the view bar, a drag at the edge). A scroll that just differs from what was
    // asked for (the window clamps it while the canvas grows) must not stop it, so it is not taken for a hand: the position is re-read instead.
    if (g_follow_expect >= 0.0f && std::fabs(sx - g_follow_expect) > 2.0f) g_follow_expect = -1.0f;
    if (g_follow_paused) { g_follow_expect = -1.0f; return; }
    const float vw = view_lane_w(key_w);
    const int64_t first  = (int64_t)std::floor(sx / tick_px);
    const int64_t nfirst = follow_view_start(first, (int64_t)(vw / tick_px), cur_tick, follow_lead_ticks(vw, key_w, tick_px));
    if (nfirst != first) {
        g_follow_expect = std::max(0.0f, (float)nfirst * tick_px);
        ImGui::SetScrollX(g_follow_expect);
    } else {
        g_follow_expect = sx;
    }
}

static bool  IconButton(const char* id, Icon ic, const char* fallback, bool active = false, ImU32 active_col = IM_COL32(120, 200, 255, 255));
static float icon_btn_w(Icon ic, const char* fallback);

// page_only: the Rack shows one bar at a time, so it has no Smooth: Smooth counts as Page there, and the button toggles Page <-> Off.
static Icon follow_icon(bool page_only = false) {
    static const Icon IC[3] = { IC_FOLLOW_PAGE, IC_FOLLOW_SMOOTH, IC_FOLLOW_OFF };
    const bool paused = g_follow_paused && g_prefs.follow_mode != 2 && g_transport_running.load();
    const int mode = std::clamp(g_prefs.follow_mode, 0, 2);
    return paused ? IC_FOLLOW_PAUSE : IC[page_only && mode == 1 ? 0 : mode];
}
static float follow_btn_w() {
    return icon_available(follow_icon()) ? icon_btn_w(follow_icon(), "") : ImGui::CalcTextSize("Follow: Smooth", nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
}

// The small "Follow: Page" button: click cycles Page -> Smooth -> Off. Same setting everywhere.
static void follow_button(const char* id, bool page_only = false) {
    static const char* NAMES[] = { "Page", "Smooth", "Off" };
    char b[32];
    const bool paused = g_follow_paused && g_prefs.follow_mode != 2 && g_transport_running.load();
    const int shown = page_only && g_prefs.follow_mode == 1 ? 0 : std::clamp(g_prefs.follow_mode, 0, 2);
    std::snprintf(b, sizeof b, "Follow: %s", paused ? "paused" : NAMES[shown]);
    std::string bid = std::string(id[0] == '#' && id[1] == '#' ? id + 2 : id);
    if (IconButton(bid.c_str(), follow_icon(page_only), b, paused)) {
        if (paused) g_follow_paused = false;
        else if (page_only) g_prefs.follow_mode = shown == 2 ? 0 : 2;
        else g_prefs.follow_mode = (g_prefs.follow_mode + 1) % 3;
    }
    if (ImGui::IsItemHovered() && paused)
        ImGui::SetTooltip("You scrolled, so the view stays where it is.\nClick to follow the playhead again (Play, Stop and a click on the ruler do too).");
    else if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s: what the view does while playing (click to change):\n"
                          "Page: jumps when the playhead reaches the right edge\n"
                          "%s"
                          "Off: stays where it is\n"
                          "The playhead position is in the Settings tab.", b, page_only ? "" : "Smooth: scrolls steadily\n");
}

// A toolbar that wraps: an item that would not fit on the line starts a new one. Make one where the toolbar starts (the cursor at a line start),
// call next(w) just before each item that would otherwise follow SameLine() (w = the item's width) and sep(w) for a "|" separator with the item
// after it (the "|" is dropped at a line end). Pass `prev` (the right edge of the item before) when a popup or a combo list was submitted in between.
struct TbWrap {
    float right;
    TbWrap() : right(ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x) {}
    bool fits(float w, float prev = -1.0f) const {
        if (prev < 0.0f) prev = ImGui::GetItemRectMax().x;
        return prev + ImGui::GetStyle().ItemSpacing.x + w <= right + 0.5f;
    }
    void next(float w, float prev = -1.0f) const { if (fits(w, prev)) ImGui::SameLine(); }
    void sep(float w, float prev = -1.0f) const {
        if (fits(ImGui::CalcTextSize("|").x + ImGui::GetStyle().ItemSpacing.x + w, prev)) { ImGui::SameLine();  bar();  ImGui::SameLine(); }
    }
    // the "|" between groups: a thin line centred on the row's buttons (a text "|" sits on the text baseline, high above the icons' middle)
    static void bar() {
        const float h = ImGui::GetFrameHeight(), w = ImGui::CalcTextSize("|").x;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(w, h));
        const float x = std::floor(p.x + w * 0.5f) + 0.5f, m = h * 0.22f;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(x, p.y + m), ImVec2(x, p.y + h - m), ImGui::GetColorU32(ImGuiCol_TextDisabled), 1.0f);
    }
    static float btn(const char* l) { return ImGui::CalcTextSize(l, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f; }
    static float chk(const char* l) { return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(l, nullptr, true).x; }
    static float txt(const char* l) { return ImGui::CalcTextSize(l).x; }
};

// ---------------------------------------------------------------- icon buttons
// No background: the icon alone, grey, white under the mouse, in `active_col` while the button is switched on. Disabled ones fade with BeginDisabled like every button. When the icon is missing the button is the usual text button, so the program
// works without the icons/ folder. Put the explanation in a tooltip (tip) after the call: the icon has no label.
static float icon_btn_w(Icon ic, const char* fallback) {
    return icon_available(ic) ? ImGui::GetFrameHeight() * 1.25f : TbWrap::btn(fallback);
}

static bool IconButton(const char* id, Icon ic, const char* fallback, bool active, ImU32 active_col) {
    char lab[96];
    std::snprintf(lab, sizeof lab, "%s###%s", fallback, id);
    if (!icon_available(ic)) {
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        const bool c = ImGui::Button(lab);
        if (active) ImGui::PopStyleColor();
        return c;
    }
    const float h = ImGui::GetFrameHeight();
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), sz(icon_btn_w(ic, fallback), h);
    const bool clicked = ImGui::InvisibleButton(id, sz);
    const bool hov = ImGui::IsItemHovered(), down = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 col = active ? active_col : (hov || down) ? IM_COL32(255, 255, 255, 255) : IM_COL32(176, 180, 190, 255);   // only the icon lights up
    col = ImGui::GetColorU32(ImGui::ColorConvertU32ToFloat4(col));       // the style alpha (disabled)
    const float is = std::min((float)ICON_LOGICAL_PX, h - 2.0f);
    const ImVec2 c(std::floor(p0.x + sz.x * 0.5f), std::floor(p0.y + sz.y * 0.5f));
    ImVec2 uv0, uv1;  icon_uv(ic, uv0, uv1);
    dl->AddImage(g_icon_tex, ImVec2(c.x - is * 0.5f, c.y - is * 0.5f), ImVec2(c.x + is * 0.5f, c.y + is * 0.5f), uv0, uv1, col);
    return clicked;
}

// The icon alone in a box of the given size (Mixer, Rack and Channels switches). The caller checks icon_available first.
static bool IconSized(const char* id, Icon ic, ImVec2 sz, bool active, ImU32 active_col) {
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, sz);
    const bool hov = ImGui::IsItemHovered(), down = ImGui::IsItemActive();
    ImU32 col = active ? active_col : (hov || down) ? IM_COL32(255, 255, 255, 255) : IM_COL32(150, 154, 164, 255);
    col = ImGui::GetColorU32(ImGui::ColorConvertU32ToFloat4(col));
    const float is = std::min({ (float)ICON_LOGICAL_PX, sz.y - 2.0f, sz.x - 2.0f });
    const ImVec2 c(std::floor(p0.x + sz.x * 0.5f), std::floor(p0.y + sz.y * 0.5f));
    ImVec2 uv0, uv1;  icon_uv(ic, uv0, uv1);
    ImGui::GetWindowDrawList()->AddImage(g_icon_tex, ImVec2(c.x - is * 0.5f, c.y - is * 0.5f), ImVec2(c.x + is * 0.5f, c.y + is * 0.5f), uv0, uv1, col);
    return clicked;
}

// An icon with its label beside it (no background), for places with room such as the Project tab. Without the icon: the usual text button.
static bool IconLabelButton(Icon ic, const char* label) {
    if (!icon_available(ic)) return ImGui::Button(label);
    const ImGuiStyle& gs = ImGui::GetStyle();
    const float h = ImGui::GetFrameHeight(), is = std::min((float)ICON_LOGICAL_PX, h - 2.0f);
    const char* shown_end = std::strstr(label, "##");
    const ImVec2 ts = ImGui::CalcTextSize(label, shown_end);
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), sz(gs.FramePadding.x + is + 4.0f + ts.x + gs.FramePadding.x, h);
    const bool clicked = ImGui::InvisibleButton(label, sz);
    const bool hov = ImGui::IsItemHovered(), down = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 col = ImGui::GetColorU32((hov || down) ? ImVec4(1, 1, 1, 1) : ImVec4(0.69f, 0.71f, 0.75f, 1));
    ImVec2 uv0, uv1;  icon_uv(ic, uv0, uv1);
    const float iy = std::floor(p0.y + (h - is) * 0.5f), ix = p0.x + gs.FramePadding.x;
    dl->AddImage(g_icon_tex, ImVec2(ix, iy), ImVec2(ix + is, iy + is), uv0, uv1, col);
    dl->AddText(ImVec2(ix + is + 4.0f, p0.y + (h - ts.y) * 0.5f), col, label, shown_end);
    return clicked;
}

// A button that is only its text: grey, white under the mouse, blue with a thin line under it while it is the one switched on (the lane buttons of
// the Control tab). Same width as a normal button (TbWrap::btn), so the toolbar wrapping works unchanged.
static bool TextButton(const char* label, bool active) {
    const ImGuiStyle& gs = ImGui::GetStyle();
    const float h = ImGui::GetFrameHeight();
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), sz(ts.x + gs.FramePadding.x * 2.0f, h);
    const bool clicked = ImGui::InvisibleButton(label, sz);
    const bool hov = ImGui::IsItemHovered(), down = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec4 c = active ? ImVec4(0.47f, 0.75f, 1.0f, 1.0f) : (hov || down) ? ImVec4(1, 1, 1, 1) : ImVec4(0.69f, 0.71f, 0.75f, 1.0f);
    const ImU32 col = ImGui::GetColorU32(c);
    dl->AddText(ImVec2(p0.x + gs.FramePadding.x, std::floor(p0.y + (h - ts.y) * 0.5f)), col, label, nullptr);
    if (active) dl->AddLine(ImVec2(p0.x + gs.FramePadding.x, p0.y + h - 3.0f), ImVec2(p0.x + sz.x - gs.FramePadding.x, p0.y + h - 3.0f), col, 1.0f);
    return clicked;
}

// The icon that stands for a label ("Snap:", "Zoom:", ...) in front of a control: not clickable, grey, with `tip` as its tooltip. Without the
// icon it is the text label. label_icon_w is its width.
static float label_icon_w(Icon ic, const char* text) {
    return icon_available(ic) ? ImGui::GetFrameHeight() : ImGui::CalcTextSize(text).x;
}
static void LabelIcon(Icon ic, const char* text, const char* tip) {
    if (!icon_available(ic)) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(text);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
        return;
    }
    const float h = ImGui::GetFrameHeight(), is = std::min((float)ICON_LOGICAL_PX, h - 2.0f);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(h, h));
    const bool hov = ImGui::IsItemHovered();
    if (hov) ImGui::SetTooltip("%s", tip);
    ImVec2 uv0, uv1;  icon_uv(ic, uv0, uv1);
    const ImVec2 c(std::floor(p0.x + h * 0.5f), std::floor(p0.y + h * 0.5f));
    ImGui::GetWindowDrawList()->AddImage(g_icon_tex, ImVec2(c.x - is * 0.5f, c.y - is * 0.5f), ImVec2(c.x + is * 0.5f, c.y + is * 0.5f), uv0, uv1,
                                         ImGui::GetColorU32(hov ? ImVec4(1, 1, 1, 1) : ImVec4(0.69f, 0.71f, 0.75f, 1.0f)));
}

// A tooltip for long texts: its lines wrap at the window's width (SetTooltip never wraps, so a long line ran off the edge of a small window).
static void WrappedTooltip(const char* fmt, ...) IM_FMTARGS(1);
static void WrappedTooltip(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(std::min(ImGui::GetFontSize() * 36.0f, ImGui::GetIO().DisplaySize.x - 40.0f));
    ImGui::TextV(fmt, args);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
    va_end(args);
}

// A pill: a rounded plate in `colour` with a white icon (Play / Stop, Rec / Stop). `fallback` is the text button's label when there is no icon.
static float pill_h() { return std::floor(ImGui::GetFrameHeight() * 1.5f); }      // taller than a normal button; the icon keeps its size
static float pill_btn_w(Icon ic, const char* fallback) {
    return icon_available(ic) ? ImGui::GetFrameHeight() * 1.9f : TbWrap::btn(fallback);
}

static bool PillButton(const char* id, Icon ic, const char* fallback, ImVec4 colour, int side) {   // side: 0 = left end of the pill, 1 = right end, 2 = middle (square)
    char lab[96];
    std::snprintf(lab, sizeof lab, "%s###%s", fallback, id);
    if (!icon_available(ic)) {
        ImGui::PushStyleColor(ImGuiCol_Button, colour);
        const bool c = ImGui::Button(lab);
        ImGui::PopStyleColor();
        return c;
    }
    const float h = pill_h();
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), sz(pill_btn_w(ic, fallback), h);
    const bool clicked = ImGui::InvisibleButton(id, sz);
    const bool hov = ImGui::IsItemHovered(), down = ImGui::IsItemActive();
    ImVec4 f = colour;
    if (down)     { f.x *= 0.8f;  f.y *= 0.8f;  f.z *= 0.8f; }
    else if (hov) { f.x = std::min(1.0f, f.x * 1.25f + 0.04f);  f.y = std::min(1.0f, f.y * 1.25f + 0.04f);  f.z = std::min(1.0f, f.z * 1.25f + 0.04f); }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + sz.x, p0.y + sz.y), ImGui::GetColorU32(f), side == 2 ? 0.0f : h * 0.5f, side == 0 ? ImDrawFlags_RoundCornersLeft : side == 1 ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersNone);
    const float is = std::min((float)ICON_LOGICAL_PX, ImGui::GetFrameHeight() - 4.0f);   // the icon keeps the size it had in the shorter pill
    const ImVec2 c(std::floor(p0.x + sz.x * 0.5f), std::floor(p0.y + sz.y * 0.5f));
    ImVec2 uv0, uv1;  icon_uv(ic, uv0, uv1);
    dl->AddImage(g_icon_tex, ImVec2(c.x - is * 0.5f, c.y - is * 0.5f), ImVec2(c.x + is * 0.5f, c.y + is * 0.5f), uv0, uv1, ImGui::GetColorU32(ImVec4(1, 1, 1, 1)));
    return clicked;
}

// ---------------------------------------------------------------- view bar
// An overview strip of the whole song with a box for the part that is on screen (the same bar under the channel previews, the Piano Roll and the
// Control tab). The box is as wide as the view is: a wider window or a lower zoom gives a wider box. Drag the box to scroll, click elsewhere on the
// strip to centre the box there, drag an edge of the box to zoom. The red line is the playhead (grey when stopped), the yellow band the loop.
struct ViewBarInfo {
    int64_t total = 0;                 // length of the strip in ticks (the song, or the scrolling canvas)
    int64_t start = 0, visible = 0;    // the first tick on screen and how many ticks are on screen
    int64_t vmin = 1, vmax = 1;        // the fewest and the most ticks the view may show (zoom limits)
    int64_t cur = -1;                  // playhead tick (< 0: none)
    int64_t loop_s = 0, loop_e = 0;    // the loop (loop_e <= loop_s: none)
    int64_t lead = -1;                 // ticks from the left edge of the box where Follow keeps the playhead (< 0: no marker)
    bool    enabled = true;
};

// Draws the bar across the free width of the row. Returns true while the user is changing the view (every frame of a drag): out_start / out_vis
// are then the new first tick and number of ticks on screen (out_vis differs from info.visible only when an edge is dragged).
static bool view_bar(const char* id, const ViewBarInfo& v, int64_t& out_start, int64_t& out_vis) {
    static ImGuiID s_id = 0;
    static int     s_mode = 0;                                             // 1 left edge, 2 right edge, 3 move the box
    static int64_t s_off = 0, s_end = 0, s_start = 0;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = ImGui::GetFrameHeight();
    const float w = std::max(40.0f, ImGui::GetContentRegionAvail().x);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(w, h));
    const ImGuiID bid = ImGui::GetItemID();
    out_start = v.start;  out_vis = v.visible;

    const int64_t total = std::max<int64_t>({ v.total, v.start + v.visible, 1 });
    const float   k = w / (float)total;                                    // pixels per tick
    const float   mx = ImGui::GetIO().MousePos.x - p0.x;
    auto box_edges = [&](int64_t st, int64_t vis, float& a, float& b) {
        a = st * k;  b = a + std::max(12.0f, vis * k);
        if (b > w) { b = w;  a = std::max(0.0f, b - std::max(12.0f, vis * k)); }
    };
    float a, b;  box_edges(v.start, v.visible, a, b);
    const float edge = std::min(6.0f, (b - a) / 3.0f);

    bool changed = false;
    if (v.enabled) {
        if (ImGui::IsItemActivated()) {                                    // pressed: what was grabbed?
            s_id = bid;  s_start = v.start;  s_end = v.start + v.visible;
            if (mx >= a - 2.0f && mx <= a + edge)       s_mode = 1;
            else if (mx >= b - edge && mx <= b + 2.0f)  s_mode = 2;
            else if (mx > a && mx < b)                  { s_mode = 3;  s_off = (int64_t)(mx / k) - v.start; }
            else                                        { s_mode = 3;  s_off = v.visible / 2; }   // outside the box: centre it on the click
        }
        if (ImGui::IsItemActive() && s_id == bid) {
            const int64_t t = (int64_t)std::llround(mx / k);
            if (s_mode == 3) {
                out_start = std::clamp<int64_t>(t - s_off, 0, std::max<int64_t>(0, total - v.visible));
            } else if (s_mode == 1) {                                      // left edge: the right end stays
                out_start = std::clamp<int64_t>(t, std::max<int64_t>(0, s_end - v.vmax), s_end - v.vmin);
                out_vis   = s_end - out_start;
            } else {                                                       // right edge: the left end stays
                out_vis = std::clamp<int64_t>(t - s_start, v.vmin, v.vmax);
                out_start = s_start;
            }
            changed = true;
            if (s_mode != 3) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            box_edges(out_start, out_vis, a, b);
        } else if (ImGui::IsItemHovered() && (std::fabs(mx - a) <= edge || std::fabs(mx - b) <= edge)) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        }
    }

    const float y0 = p0.y + 3.0f, y1 = p0.y + h - 3.0f;
    const int   dim = v.enabled ? 255 : 90;
    auto col = [&](int r, int g, int bl, int al) { return IM_COL32(r, g, bl, al * dim / 255); };
    dl->AddRectFilled(ImVec2(p0.x, y0), ImVec2(p0.x + w, y1), col(24, 24, 30, 255), 3.0f);
    if (v.loop_e > v.loop_s)
        dl->AddRectFilled(ImVec2(p0.x + v.loop_s * k, y0), ImVec2(p0.x + std::max(v.loop_s * k + 2.0f, v.loop_e * k), y1), col(255, 200, 60, 70));
    const bool on = changed;
    dl->AddRectFilled(ImVec2(p0.x + a, y0), ImVec2(p0.x + b, y1), col(120, 160, 255, on ? 120 : 80), 3.0f);
    dl->AddRect(ImVec2(p0.x + a, y0), ImVec2(p0.x + b, y1), col(150, 190, 255, 220), 3.0f);
    if (v.lead >= 0 && g_prefs.follow_mode != 2) {                         // grey: where Follow keeps the playhead ("playhead at N%")
        const float fx = std::floor(p0.x + std::clamp((a + v.lead * k), a, b - 1.0f));
        dl->AddLine(ImVec2(fx, y0), ImVec2(fx, y1), col(170, 175, 190, 200), 1.0f);
    }
    if (v.cur >= 0) {
        const float x = std::floor(p0.x + std::min((float)v.cur * k, w - 1.0f));
        const bool playing = g_transport_running.load();                   // red while playing, grey for the parked playhead
        dl->AddLine(ImVec2(x, y0 - 2.0f), ImVec2(x, y1 + 2.0f), playing ? col(230, 70, 60, 255) : col(150, 150, 160, 255), 2.0f);
    }
    return changed;
}

// ---- the ruler shared by the Channels tab, the Piano Roll and the Control tab (defined further down) ----
constexpr float ROLL_RULER_H = 38.0f;     // bar ruler (stays fixed on top): bar numbers and tempo, a row of markers, the loop strip
constexpr float MARK_Y0 = 17.0f, MARK_Y1 = 31.0f;   // the marker row inside it
static int64_t g_ts_edit_bar = -1;      // a double-click on a ruler asks the time-signature menu to open at this bar (0-based; -1 = no request)
static void draw_bar_numbers(ImDrawList* dl, int64_t t_first, int64_t t_last, float tick_px, float x_tick0, float y_top);
static float tempo_label_dx(int64_t tick);
static void loop_ruler_mouse(Synth& s, bool in_ruler, int64_t m_tick);
static void draw_loop_band(ImDrawList* dl, const Synth& s, bool ruler, float x_tick0, float tick_px, float x_l, float x_r, float y0, float y1);
static void draw_marker_lines(ImDrawList* dl, const Synth& s, float x_tick0, float tick_px, float x_l, float x_r, float y0, float y1);
static void draw_marker_flags(ImDrawList* dl, const Synth& s, float x_tick0, float tick_px, float x_l, float x_r, float ruler_top);
static bool in_marker_row(ImVec2 mp, float ruler_top, float x_l, bool hovered);
static void fmt_time(char* buf, size_t n, int64_t ticks);
static void fmt_pos(char* buf, size_t n, int64_t ticks);
// Hovering a ruler: the time (following the tempo map) and the bar and beat under the mouse.
static void ruler_hover_tip(int64_t tick, int step) {
    tick = g_tsmap.snap_round(std::max<int64_t>(0, tick), step);          // where a click would put the start position
    char t[32], p[32];
    fmt_time(t, sizeof t, tick);
    fmt_pos(p, sizeof p, tick);
    const tsig::Pos pos = g_tsmap.pos(tick);
    ImGui::SetTooltip("%s\nBar %d, beat %d  (%s)", t, (int)pos.bar + 1, pos.beat + 1, p);
}
static void marker_ruler_ui(Synth& s, bool in_mrow, ImVec2 mp, float x_tick0, float tick_px, int64_t m_tick);

// One preview of a channel's notes inside a table cell: p0 = top-left, size = w x h.
// pv_start = first tick shown, tick_px = pixels per tick, cur_tick = transport position (< 0: not running).
// The pitch rows a channel's preview shows: its lowest..highest note with a row of margin, and at least one octave.
static void preview_range(const std::vector<NoteEvent>& notes, int& lo, int& hi) {
    lo = 127;  hi = 0;
    for (const NoteEvent& n : notes) { lo = std::min(lo, n.note); hi = std::max(hi, n.note); }
    if (lo > hi) { lo = 60; hi = 72; }
    lo -= 1;  hi += 1;
    if (hi - lo < 12) { const int mid = (lo + hi) / 2; lo = mid - 6; hi = lo + 12; }
}

static void draw_channel_preview(const Synth& s, int c, ImVec2 p0, float w, float h,
                                 int64_t pv_start, float tick_px, int64_t cur_tick) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p1(p0.x + w, p0.y + h);
    dl->PushClipRect(p0, p1, true);
    dl->AddRectFilled(p0, p1, IM_COL32(22, 22, 27, 255));

    // beat and bar lines
    const int64_t t_end = pv_start + (int64_t)std::ceil(w / tick_px);
    g_tsmap.for_each_beat(pv_start, t_end, [&](int64_t k, bool bar) {
        const float x = std::floor(p0.x + (k - pv_start) * tick_px);
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), bar ? IM_COL32(95, 95, 110, 255) : IM_COL32(45, 45, 54, 255));
    });
    {                                                                      // the loop region and the markers of the ruler, faintly
        const float x0 = p0.x - pv_start * tick_px;
        draw_marker_lines(dl, s, x0, tick_px, p0.x, p1.x, p0.y, p1.y);
        draw_loop_band(dl, s, false, x0, tick_px, p0.x, p1.x, p0.y, p1.y);
    }

    // vertical range: this channel's lowest..highest note. The note height is this channel's own: as thick as the range allows (up to 40 px),
    // so only a channel with a wide pitch range gets thin notes.
    const std::vector<NoteEvent>& notes = s.tracks[c].notes;
    int lo, hi;
    preview_range(notes, lo, hi);
    const float rows = (float)(hi - lo + 1);
    const float pitch = std::min(40.0f, (h - 2.0f * 4.0f) / rows);          // pixels per semitone that would just fit
    const bool  tight = pitch < 1.0f;                                      // more semitones than pixels: every note is 1 px, its row rounded
    // Thin notes (under 4 px per semitone) are a whole number of pixels, so every note has the same thickness (no 1 px / 2 px mix). Thicker ones follow
    // the row height smoothly: a note edge sits on the rounded row boundary, so a note differs by at most a pixel while the Height slider moves.
    const bool  smooth = pitch >= 4.0f;
    const float nh = tight ? pitch : smooth ? pitch : std::floor(pitch);
    const float top = smooth ? p0.y + (h - nh * rows) * 0.5f : std::floor(p0.y + (h - nh * rows) * 0.5f);           // centre the notes when they are few

    const float hue = c / 16.0f;                                           // same colour as the piano roll and the cell on the left
    for (const NoteEvent& n : notes) {
        const int64_t len = n.length < 0 ? std::max<int64_t>(1, cur_tick - n.start) : n.length;
        const float x0 = std::floor(p0.x + (n.start - pv_start) * tick_px) + 1.0f;
        const float x1 = std::max(x0 + 2.0f, std::floor(p0.x + (n.start + len - pv_start) * tick_px));
        if (x1 < p0.x || x0 > p1.x) continue;
        const float y0 = std::floor(top + (hi - n.note) * nh + (tight ? 0.5f : 0.0f));
        const float y1 = tight ? y0 + 1.0f : y0 + std::max(1.0f, nh - 1.0f);
        const bool sounding = cur_tick >= 0 && cur_tick >= n.start && (n.length < 0 || cur_tick < n.start + n.length);
        const ImU32 fill = sounding ? ImColor::HSV(hue, 0.25f, 1.0f)
        : ImColor::HSV(hue, 0.80f, 0.55f + 0.45f * n.velocity / 127.0f);
        if (smooth && !tight) {                                            // thick notes: edges at fractional heights, the edge pixel rows blended by coverage
            const float fy0 = top + (hi - n.note) * nh, fy1 = fy0 + nh - 1.0f;
            const float iy0 = std::floor(fy0), iy1 = std::floor(fy1);
            auto part = [&](float ya, float yb, float cover) {
                if (cover <= 0.0f || yb <= ya) return;
                const ImU32 a = (ImU32)std::lround(255.0f * std::min(cover, 1.0f) * (float)((fill >> 24) & 255) / 255.0f);
                dl->AddRectFilled(ImVec2(x0, ya), ImVec2(x1, yb), (fill & 0x00FFFFFFu) | (a << 24));
            };
            if (iy0 == iy1) part(iy0, iy0 + 1.0f, fy1 - fy0);
            else {
                part(iy0, iy0 + 1.0f, 1.0f - (fy0 - iy0));
                if (iy1 > iy0 + 1.0f) dl->AddRectFilled(ImVec2(x0, iy0 + 1.0f), ImVec2(x1, iy1), fill);
                part(iy1, iy1 + 1.0f, fy1 - iy1);
            }
        } else dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), fill);
    }

    if (cur_tick >= 0) {                                                   // playhead
        const float x = std::floor(p0.x + (cur_tick - pv_start) * tick_px);
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), IM_COL32(230, 70, 60, 255), 2.0f);
    }
    if (c == s.channel) dl->AddRect(p0, p1, IM_COL32(255, 255, 255, 90));
    dl->PopClipRect();
}

constexpr float PV_PPB_MIN = 8.0f, PV_PPB_MAX = 160.0f;   // zoom of the channel previews (pixels per beat)

// The popup of an instrument dropdown (Mixer strip, channel preview): a search box and the list of presets. Open it with
// ImGui::OpenPopup("##instp") inside the same PushID; a pick selects channel c (the instrument change works on the selected channel) and changes it.
static void instrument_popup(Synth& s, int c) {
    if (!ImGui::BeginPopup("##instp")) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    static ImGuiTextFilter filt;
    const int pr = s.ch[c].preset;
    if (ImGui::IsWindowAppearing()) { filt.Clear();  ImGui::SetKeyboardFocusHere(); }
    ImGui::TextDisabled("%s instrument", ch_text(s, c).c_str());
    filt.Draw("##filter", 260.0f);
    if (ImGui::BeginChild("##instlist", ImVec2(260.0f, 300.0f), ImGuiChildFlags_None)) {
        for (int i = 0; i < (int)s.preset_names.size(); ++i) {
            if (!filt.PassFilter(s.preset_names[i].c_str())) continue;
            if (ImGui::Selectable(s.preset_names[i].c_str(), i == pr)) {
                if (s.channel != c) s.select_channel(c);
                s.select_preset(i);
                ImGui::CloseCurrentPopup();
            }
            if (i == pr && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY(0.5f);
        }
    }
    ImGui::EndChild();
    ImGui::EndPopup();
}

// One click turns every solo off (greyed out while nothing is soloed).
static void solos_off_button(Synth& s) {
    bool any = false;
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) any = any || s.ch[c].solo;
    ImGui::BeginDisabled(!any);
    if (ImGui::Button("Solos off")) s.clear_solos();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip(any ? "Turn the solo off on every channel." : "No channel is soloed.");
}

static void draw_channel_list(Synth& s) {
    static float   pv_ppb   = 24.0f;       // preview zoom: pixels per beat
    static int64_t pv_start = 0;           // first tick shown in every preview
    static bool    was_running = false;
    static bool    pv_dragging = false;    // a drag started on a preview: pan instead of selecting
    static int64_t pv_origin   = 0;        // pv_start when the mouse went down on a preview
    static float   pv_wheel    = 0.0f;     // Shift+wheel seen over a preview in the last frame, applied before the rows are drawn
    static float   pv_w        = 0.0f;     // width of a preview in pixels (last frame): how much of the song is on screen

    const bool running = g_transport_running.load();
    const int64_t cur_tick = running ? frames_to_ticks(g_song_pos.load()) : -1;
    if (was_running && !running) pv_start = 0;                             // stopped: back to the start
    was_running = running;
    const float tick_px = pv_ppb / PPQ;

    // ---- controls: zoom, and where the previews start (while stopped) ----
    int64_t end_tick = 0;
    for (const Track& t : s.tracks) for (const NoteEvent& n : t.notes) end_tick = std::max(end_tick, n.start + std::max<int64_t>(n.length, 0));
    LabelIcon(IC_ZOOM, "Zoom:", "Zoom: how many pixels one beat takes in the previews.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::SliderFloat("##pvzoom", &pv_ppb, PV_PPB_MIN, PV_PPB_MAX, "%.0f px/beat");
    ImGui::SameLine();
    LabelIcon(IC_HEIGHT, "Height:", "Height: of a channel row.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    ImGui::SliderFloat("##pvrowh", &g_prefs.ch_row_h, 56.0f, 400.0f, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Height of a channel row (the notes in it get thicker too).");
    ImGui::SameLine();
    follow_button("##pvfollow");
    ImGui::SameLine();
    solos_off_button(s);
    ImGui::SameLine();
    ImGui::Text("View:");
    ImGui::SameLine();
    {
        ViewBarInfo vb;
        vb.total   = g_tsmap.bar_to_tick(g_tsmap.pos(end_tick).bar + 2);
        vb.visible = pv_w > 1.0f ? (int64_t)(pv_w / tick_px) : g_tsmap.bar_to_tick(8);
        vb.start   = pv_start;
        vb.vmin    = (int64_t)(std::max(pv_w, 100.0f) * PPQ / PV_PPB_MAX);   // the zoom limits of the slider
        vb.vmax    = (int64_t)(std::max(pv_w, 100.0f) * PPQ / PV_PPB_MIN);
        vb.cur     = frames_to_ticks(g_song_pos.load());                  // also when stopped (grey line)
        vb.lead    = follow_lead_ticks(pv_w, 0.0f, tick_px);
        if (s.loop_on && s.has_loop()) { vb.loop_s = s.loop_start;  vb.loop_e = s.loop_end; }
        int64_t ns, nv;
        if (view_bar("##pvbar", vb, ns, nv)) {
            if (running) g_follow_paused = true;                           // scrolling by hand while playing: the view stays (Follow button resumes)
            pv_start = std::max<int64_t>(0, ns);
            if (nv != vb.visible && pv_w > 1.0f) pv_ppb = std::clamp(pv_w * PPQ / (float)nv, PV_PPB_MIN, PV_PPB_MAX);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("The whole song; the box is what the previews show.\nDrag the box to scroll, click to jump, drag its edges to zoom.\nOr drag any preview left and right. While playing, scrolling by hand pauses following (click Follow to resume).");
    }

    // Dragging a preview pans all of them. The drag is detected in the loop below (it needs the row that is active),
    // and applied here, before any row is drawn, so every row uses the same start in the same frame.
    // It follows the total mouse movement since the press, so the preview stays under the pointer.
    if (pv_dragging && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        pv_start = std::clamp<int64_t>(pv_origin - (int64_t)std::llround(ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f).x / tick_px), 0, end_tick);
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    }

    if (pv_wheel != 0.0f) {                                                // Shift + wheel: one notch = 60 px, wheel up = earlier
        if (running) g_follow_paused = true;
        pv_start = std::clamp<int64_t>(pv_start - (int64_t)std::llround(pv_wheel * 60.0f / tick_px), 0, end_tick);
        pv_wheel = 0.0f;
    }

    const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;   // no borders at all
    if (!ImGui::BeginTable("##channels", 2, tf, ImVec2(0, 0))) return;
    const float ms_w = ImGui::GetFrameHeight() * 0.8f + std::max(ImGui::CalcTextSize("M").x, ImGui::CalcTextSize("S").x);   // one Mute / Solo switch
    const float ch_w = ImGui::CalcTextSize("Channel 16").x + ms_w + 12.0f + BARS_W + ImGui::GetStyle().CellPadding.x * 2 + 28.0f;
    ImGui::TableSetupColumn("Channel", ImGuiTableColumnFlags_WidthFixed, ch_w);
    ImGui::TableSetupColumn("Notes", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupScrollFreeze(0, 1);                                   // the ruler row stays on top while the channels scroll

    const float row_h = std::clamp(g_prefs.ch_row_h, 56.0f, 400.0f);

    // ---- the ruler: bar numbers, signature and tempo labels, markers, the loop strip (the same as the Piano Roll's and the Control tab's) ----
    {
        static bool seek_drag = false;
        ImGui::TableNextRow(ImGuiTableRowFlags_None, ROLL_RULER_H);
        ImGui::TableNextColumn();
        ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, IM_COL32(30, 30, 36, 255));
        ImGui::TableNextColumn();
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const float  w  = ImGui::GetContentRegionAvail().x;
        ImGui::InvisibleButton("##pvruler", ImVec2(w, ROLL_RULER_H));
        const bool hovered = ImGui::IsItemHovered();
        const float x_tick0 = p0.x - pv_start * tick_px, x_r = p0.x + w;
        const ImVec2 mp = ImGui::GetMousePos();
        const int64_t m_tick = (int64_t)std::floor((mp.x - x_tick0) / tick_px);
        const bool in_mrow  = in_marker_row(mp, p0.y, p0.x, hovered);
        const bool in_ruler = hovered && !in_mrow;
        if (in_ruler) ui_hint("Ruler: click or drag = start position (jumps while playing) | double-click = time signature from that bar | right-drag = loop region, right-click clears it");
        if (hovered && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) ruler_hover_tip(m_tick, PPQ / 4);
        if (in_ruler) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (in_ruler && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !s.recording) seek_drag = true;
        if (seek_drag) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !s.recording) {
                const int64_t tk = std::max<int64_t>(0, g_tsmap.snap_round(m_tick, PPQ / 4));
                if (tk != s.play_from || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { s.seek(tk);  g_follow_paused = false; }
            } else seek_drag = false;
        }
        if (in_ruler && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !s.recording && !running) g_ts_edit_bar = g_tsmap.pos(g_tsmap.bar_start(std::max<int64_t>(0, m_tick))).bar;
        loop_ruler_mouse(s, in_ruler, m_tick);
        marker_ruler_ui(s, in_mrow, mp, x_tick0, tick_px, m_tick);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const int64_t t_first = pv_start, t_last = pv_start + (int64_t)std::ceil(w / tick_px);
        dl->PushClipRect(p0, ImVec2(x_r, p0.y + ROLL_RULER_H), true);
        dl->AddRectFilled(p0, ImVec2(x_r, p0.y + ROLL_RULER_H), IM_COL32(30, 30, 36, 255));
        draw_loop_band(dl, s, true, x_tick0, tick_px, p0.x, x_r, p0.y, p0.y + ROLL_RULER_H);
        draw_marker_flags(dl, s, x_tick0, tick_px, p0.x, x_r, p0.y);
        draw_bar_numbers(dl, t_first, t_last, tick_px, x_tick0, p0.y);
        for (const TempoPoint& tp : g_tempo) {
            const float x = std::floor(x_tick0 + tp.tick * tick_px);
            if (x < p0.x - 60.0f || x > x_r) continue;
            char b[16];  std::snprintf(b, sizeof b, "%.4g", tp.bpm);
            dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p0.y + ROLL_RULER_H), IM_COL32(255, 160, 60, 255), 2.0f);
            dl->AddText(ImVec2(x + tempo_label_dx(tp.tick), p0.y + 2.0f), IM_COL32(255, 170, 70, 255), b);
        }
        {                                                                  // start position
            const float x = x_tick0 + s.play_from * tick_px, y = p0.y + ROLL_RULER_H;
            dl->AddTriangleFilled(ImVec2(x - 5.0f, y - 10.0f), ImVec2(x + 5.0f, y - 10.0f), ImVec2(x, y - 1.0f), IM_COL32(90, 170, 255, 255));
        }
        dl->PopClipRect();
    }

    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        ImGui::PushID(c);
        ImGui::TableNextRow();

        // Column 1: "Channel N" with the two level bars at the right end of the same cell
        ImGui::TableNextColumn();
        ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ImColor::HSV(c / 16.0f, 0.75f, 0.62f));
        char num[24]; std::snprintf(num, sizeof num, "Channel %d", c + 1);
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));       // the blue bar marks the selection
        ImGui::PushStyleColor(ImGuiCol_HeaderActive,  ImVec4(0, 0, 0, 0));
        ImGui::SetNextItemAllowOverlap();                                         // the Mute / Solo switches sit on top of it
        if (ImGui::Selectable("##channel", false, ImGuiSelectableFlags_None, ImVec2(0, row_h)))
            s.select_channel(c);
        ImGui::PopStyleColor(2);
        const bool rename_ask = ImGui::IsItemHovered() && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right));
        const bool label_hov = ImGui::IsItemHovered();
        if (s.ch[c].name.empty()) item_text(num, 14.0f);
        else {                                                                    // the name, with "Channel N" small underneath
            const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float cy = (mn.y + mx.y) * 0.5f, lh = ImGui::GetTextLineHeight();
            dl->PushClipRect(ImVec2(mn.x, mn.y), ImVec2(mx.x - BARS_W - 8.0f - 10.0f - ms_w - 8.0f, mx.y), true);
            dl->AddText(ImVec2(mn.x + 14.0f, cy - lh), ImGui::GetColorU32(ImGuiCol_Text), s.ch[c].name.c_str());
            dl->AddText(ImVec2(mn.x + 14.0f, cy + 1.0f), IM_COL32(255, 255, 255, 150), num);
            dl->PopClipRect();
        }
        if (label_hov) ImGui::SetTooltip("%s\nClick to select, double-click or right-click to rename.", s.ch[c].name.empty() ? num : (std::string(num) + ": " + s.ch[c].name).c_str());
        channel_rename_popup(s, c, rename_ask);
        const ImVec2 rmin = ImGui::GetItemRectMin(), rmax = ImGui::GetItemRectMax();
        if (c == s.channel) {                                              // selected channel: light-blue bar on the left edge
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float bx = std::max(rmin.x, dl->GetClipRectMin().x);     // the item rect starts left of the visible cell
            dl->AddRectFilled(ImVec2(bx, rmin.y), ImVec2(bx + 5.0f, rmax.y), IM_COL32(120, 200, 255, 255));
        }
        draw_level_bars(ImVec2(rmax.x - BARS_W - 8.0f, rmin.y),
                        g_level[c][0].load(), g_level[c][1].load(), rmax.y - rmin.y);

        // Mute and Solo: two switches, one above the other, just left of the level bars
        {
            const float fh = ImGui::GetFrameHeight();
            const float sx = rmax.x - BARS_W - 8.0f - 10.0f - ms_w;
            const float sy = rmin.y + (rmax.y - rmin.y - 2.0f * fh) * 0.5f;
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(sx - 5.0f, sy - 3.0f), ImVec2(sx + ms_w + 5.0f, sy + 2.0f * fh + 3.0f),
                                                        IM_COL32(0, 0, 0, 110), 4.0f);   // dark backing: readable on every row colour
            ImGui::SetCursorScreenPos(ImVec2(sx, sy));
            bool m = s.ch[c].muted;
            if (icon_available(IC_CH_MUTE) ? IconSized("##mute", IC_CH_MUTE, ImVec2(ms_w, fh), m, IM_COL32(255, 80, 80, 255)) && (m = !m, true)
                                           : Toggle("##mute", &m, "M", nullptr, IM_COL32(255, 80, 80, 255))) s.set_muted(c, m);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mute channel %d: silent, but it still plays along.", c + 1);
            ImGui::SetCursorScreenPos(ImVec2(sx, sy + fh));
            bool so = s.ch[c].solo;
            if (icon_available(IC_CH_SOLO) ? IconSized("##solo", IC_CH_SOLO, ImVec2(ms_w, fh), so, IM_COL32(255, 210, 50, 255)) && (so = !so, true)
                                           : Toggle("##solo", &so, "S", nullptr, IM_COL32(255, 210, 50, 255))) s.set_solo(c, so);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Solo channel %d: while any channel is soloed, only the soloed ones are heard.", c + 1);
        }

        // Column 2: a preview of this channel's notes; clicking selects the channel, with no hover highlight
        ImGui::TableNextColumn();
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const float  w  = ImGui::GetContentRegionAvail().x;
        pv_w = w;
        if (c == 0 && running) {                                           // same width for every row: update the view once
            pv_start = follow_view_start(pv_start, (int64_t)(w / tick_px), cur_tick, follow_lead_ticks(w, 0.0f, tick_px));
        }
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive,  ImVec4(0, 0, 0, 0));
        ImGui::SetNextItemAllowOverlap();                                  // the instrument name on it is a dropdown
        const bool clicked = ImGui::Selectable("##preview", false, ImGuiSelectableFlags_None, ImVec2(0, row_h));
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemActivated()) pv_origin = pv_start;                // remember where the view was when the mouse went down
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) { pv_dragging = true;  if (running) g_follow_paused = true; }
        if (clicked && !pv_dragging) s.select_channel(c);                  // a drag is a pan, not a click
        if (ImGui::IsItemHovered()) ui_hint("Click: select this channel | drag: scroll the previews | Shift+wheel: scroll sideways");
        if (ImGui::IsItemHovered()) {                                      // Shift + wheel over a preview scrolls them sideways
            const ImGuiIO& io = ImGui::GetIO();
            const float wheel = io.MouseWheelH != 0.0f ? io.MouseWheelH : (io.KeyShift ? io.MouseWheel : 0.0f);
            if (wheel != 0.0f) pv_wheel += wheel;
        }
        draw_channel_preview(s, c, p0, w, row_h, pv_start, tick_px, cur_tick);

        {                                                                  // instrument name in the corner: click it to pick another instrument
            const int p = s.ch[c].preset;
            const char* inm = p < (int)s.preset_names.size() ? s.preset_names[p].c_str() : "?";
            const float tw = ImGui::CalcTextSize(inm).x, th = ImGui::GetTextLineHeight();
            ImGui::SetCursorScreenPos(ImVec2(p0.x + 2.0f, p0.y + 1.0f));
            ImGui::SetNextItemAllowOverlap();
            if (ImGui::InvisibleButton("##inst", ImVec2(std::min(tw + 22.0f, std::max(20.0f, w - 6.0f)), th + 4.0f))) ImGui::OpenPopup("##instp");
            const bool ih = ImGui::IsItemHovered();
            if (ih) ImGui::SetTooltip("Instrument of channel %d: click to change it.", c + 1);
            ImDrawList* idl = ImGui::GetWindowDrawList();
            idl->AddText(ImVec2(p0.x + 6.0f, p0.y + 3.0f), ih ? IM_COL32(255, 255, 255, 255) : IM_COL32(200, 200, 210, 130), inm);
            const float ax = p0.x + 6.0f + tw + 9.0f, ay = p0.y + 3.0f + th * 0.5f;      // a small arrow after the name: this is a dropdown
            idl->AddTriangleFilled(ImVec2(ax - 3.0f, ay - 1.5f), ImVec2(ax + 3.0f, ay - 1.5f), ImVec2(ax, ay + 2.0f), ih ? IM_COL32(255, 255, 255, 255) : IM_COL32(200, 200, 210, 110));
            instrument_popup(s, c);
        }

        ImGui::PopID();
    }
    ImGui::EndTable();
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) pv_dragging = false;
}


static void fmt_time(char* buf, size_t n, int64_t ticks) {            // ticks -> m:ss.mmm, following the tempo map
    const double secs = ticks_to_frames(ticks) / (double)g_sample_rate * audio_play_speed();   // song time at the real tempo
    std::snprintf(buf, n, "%d:%06.3f", (int)(secs / 60.0), std::fmod(secs, 60.0));
}

static void fmt_pos(char* buf, size_t n, int64_t ticks) {             // bar.beat.tick (bar and beat start at 1)
    const tsig::Pos p = g_tsmap.pos(ticks);
    std::snprintf(buf, n, "%d.%d.%03d", (int)p.bar + 1, p.beat + 1, (int)p.sub);
}

static void draw_notes_tab(Synth& s) {
    Track& t = s.tracks[s.channel];

    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s: %d notes", ch_text(s, s.channel).c_str(), (int)t.notes.size());
    ImGui::SameLine();
    const bool can_clear = !s.recording && s.held.empty() && !t.notes.empty();   // open notes point into this vector
    ImGui::BeginDisabled(!can_clear);
    if (IconButton("clearnotes", IC_CLEAR, "Clear")) {
        s.push_undo(s.channel);
        t.notes.clear();
        s.status = "Cleared channel " + std::to_string(s.channel + 1);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Clear: remove every note of this channel (Undo brings them back).\nDisabled while recording or while a key is held.");

    const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV;
    if (!ImGui::BeginTable("##notes", 5, tf, ImVec2(0, 0))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Bar.Beat.Tick");
    ImGui::TableSetupColumn("Time");
    ImGui::TableSetupColumn("Note");
    ImGui::TableSetupColumn("Length (beats)");
    ImGui::TableSetupColumn("Velocity");
    ImGui::TableHeadersRow();

    ImGuiListClipper clip;                                            // only draws the visible rows
    clip.Begin((int)t.notes.size());
    while (clip.Step()) {
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
            const NoteEvent& n = t.notes[i];
            char buf[32];
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); fmt_pos(buf, sizeof buf, n.start);  ImGui::TextUnformatted(buf);
            ImGui::TableNextColumn(); fmt_time(buf, sizeof buf, n.start); ImGui::TextUnformatted(buf);
            ImGui::TableNextColumn(); ImGui::TextUnformatted(notenames::name(n.note));
            ImGui::TableNextColumn();
            if (n.length < 0) ImGui::TextDisabled("held...");
            else ImGui::Text("%.2f", n.length / (double)PPQ);
            ImGui::TableNextColumn(); ImGui::Text("%d", n.velocity);
        }
    }
    clip.End();
    ImGui::EndTable();
}

// ---------------------------------------------------------------- piano roll

constexpr float ROLL_ROW_H_DEF = 14.0f;   // (the old fixed value: the drum rows scale from it)
constexpr float ROLL_KEY_W   = 56.0f;     // keyboard column (stays fixed on the left)
// The keyboard column is at least ROLL_KEY_W wide and wide enough for the lane names of the strip under the roll ("Velocity" is the longest).
static float roll_key_w() { return std::max(ROLL_KEY_W, ImGui::CalcTextSize("Velocity").x + 18.0f); }

constexpr float DRUM_ROW_H   = 18.0f;     // drum grid: pixels per drum
constexpr float DRUM_KEY_W   = 150.0f;    // drum grid: name column
constexpr int   DRUM_LO = 35, DRUM_HI = 81;   // General MIDI drum map: Kick 2 .. Triangle Open

// General MIDI percussion names for notes 35..81 (short forms, to fit the name column)
static const char* drum_name(int n) {
    static const char* NAMES[] = {
        "Kick 2", "Kick", "Side Stick", "Snare", "Clap", "Snare 2", "Floor Tom L", "Hat Closed", "Floor Tom H", "Hat Pedal",
        "Tom Low", "Hat Open", "Tom Low-Mid", "Tom Hi-Mid", "Crash 1", "Tom High", "Ride 1", "China", "Ride Bell", "Tambourine",
        "Splash", "Cowbell", "Crash 2", "Vibraslap", "Ride 2", "Bongo Hi", "Bongo Lo", "Conga Mute", "Conga Hi", "Conga Lo",
        "Timbale Hi", "Timbale Lo", "Agogo Hi", "Agogo Lo", "Cabasa", "Maracas", "Whistle Short", "Whistle Long", "Guiro Short",
        "Guiro Long", "Claves", "Wood Block Hi", "Wood Block Lo", "Cuica Mute", "Cuica Open", "Triangle Mute", "Triangle Open" };
    static char buf[24];
    if (n >= DRUM_LO && n <= DRUM_HI) return NAMES[n - DRUM_LO];
    std::snprintf(buf, sizeof buf, "Note %d", n);
    return buf;
}

// A note as the program writes it ("C4", "Db5", "Do4", "60", or the user's own name): see notenames.h
static const char* note_name(int n) { return notenames::name(n); }   // custom name, else the pitch the setting writes

static bool is_black_key(int n) { const int k = n % 12; return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; }

static int64_t snap_floor(int64_t v, int step) { return g_tsmap.snap_floor(v, step); }      // a position: the grid starts at each bar line (time-signature map)
static int64_t snap_round(int64_t v, int step) { return g_tsmap.snap_round(v, step); }
static int64_t round_len(int64_t v, int step) { return v < 0 ? 0 : (v + step / 2) / step * step; }   // a length: no bar involved

// Vertical lines of the time-signature map for a view: bar lines and (when there is room) beat lines.
static void draw_beat_lines(ImDrawList* dl, int64_t t_first, int64_t t_last, float tick_px, float x_tick0, float y0, float y1) {
    g_tsmap.for_each_beat(t_first, t_last, [&](int64_t k, bool bar) {
        if (!bar && g_tsmap.beat_ticks_at(k) * tick_px < 14.0f) return;
        const float x = std::floor(x_tick0 + k * tick_px);
        dl->AddLine(ImVec2(x, y0), ImVec2(x, y1), bar ? IM_COL32(90, 90, 105, 255) : IM_COL32(48, 48, 56, 255));
    });
}

// The bar lines of a ruler with their numbers; a bar where the signature changes also shows the new one ("3/4").
static void draw_bar_numbers(ImDrawList* dl, int64_t t_first, int64_t t_last, float tick_px, float x_tick0, float y_top) {
    g_tsmap.for_each_beat(g_tsmap.bar_start(t_first), t_last, [&](int64_t k, bool bar) {
        if (!bar) return;
        const float x = std::floor(x_tick0 + k * tick_px);
        char b[16];  std::snprintf(b, sizeof b, "%d", (int)g_tsmap.pos(k).bar + 1);
        dl->AddLine(ImVec2(x, y_top), ImVec2(x, y_top + ROLL_RULER_H), IM_COL32(120, 120, 135, 255));
        dl->AddText(ImVec2(x + 4.0f, y_top + 2.0f), IM_COL32(200, 200, 210, 255), b);
        const int pi = g_tsmap.index_at(k);
        if (g_tsmap.at(pi).tick == k && pi > 0) {
            char sg[16];  std::snprintf(sg, sizeof sg, "%d/%d", g_tsmap.at(pi).num, g_tsmap.at(pi).den);
            dl->AddText(ImVec2(x + 4.0f + ImGui::CalcTextSize(b).x + 5.0f, y_top + 2.0f), IM_COL32(130, 200, 255, 255), sg);
        }
    });
}
// Where the tempo's number starts, right of its line: past the bar number (and the signature) when it sits on a bar line
static float tempo_label_dx(int64_t tick) {
    if (g_tsmap.bar_start(tick) != tick) return 6.0f;
    float dx = 30.0f;
    const int pi = g_tsmap.index_at(tick);
    if (pi > 0 && g_tsmap.at(pi).tick == tick) dx += ImGui::CalcTextSize("00/00").x + 4.0f;
    return dx;
}

// The grid of the roll and the Control tab: a line every `grid` ticks from each bar line (only beats and bars when that would be too dense).
static void draw_grid_lines(ImDrawList* dl, int64_t t_first, int64_t t_last, int grid, float tick_px, float x_tick0, float y0, float y1) {
    auto line = [&](int64_t k, int level) {
        const float x = std::floor(x_tick0 + k * tick_px);
        dl->AddLine(ImVec2(x, y0), ImVec2(x, y1), level == 2 ? IM_COL32(120, 120, 135, 255) : level == 1 ? IM_COL32(80, 80, 92, 255) : IM_COL32(52, 52, 60, 255));
    };
    if (grid * tick_px < 6.0f) g_tsmap.for_each_beat(t_first, t_last, [&](int64_t k, bool bar) { line(k, bar ? 2 : 1); });
    else                       g_tsmap.for_each_grid(t_first, t_last, grid, line);
}

static void sort_track(Track& t) {
    std::stable_sort(t.notes.begin(), t.notes.end(),
                     [](const NoteEvent& a, const NoteEvent& b) { return a.start < b.start; });
}

static void quantize_track(Track& t, int step) {
    for (NoteEvent& n : t.notes) {
        if (n.length < 0) continue;
        n.start  = snap_round(n.start, step);
        n.length = std::max<int64_t>(step, round_len(n.length, step));
    }
    sort_track(t);
}

static float g_roll_scroll_x = 0.0f;       // horizontal scroll shared by the piano roll and the Control tab (each applies it when it appears)

static float g_roll_view_w = 0.0f;         // width in pixels of the time area on screen in the roll / Control tab (last frame)
static float g_view_req_x  = -1.0f;        // the view bar asks the roll / Control tab to scroll here (pixels), applied when their child starts

// Width of the scrolling canvas in ticks, the same for the piano roll and the Control tab: the song plus a few empty bars.
// While playing or recording it always reaches a whole view past the playhead: Follow scrolls to (playhead - lead), and a canvas that ends sooner
// would clamp that scroll (the playhead ran out of the window until the canvas grew by the next bar).
static int64_t canvas_ticks(const Track& t, bool running, int64_t cur_tick, float tick_px) {
    int64_t end_tick = running ? cur_tick + (int64_t)(std::max(g_roll_view_w, 100.0f) / tick_px) : 0;
    for (const NoteEvent& n : t.notes) end_tick = std::max(end_tick, n.start + std::max<int64_t>(n.length, 0));
    for (const auto& l : t.ctl) if (!l.empty()) end_tick = std::max(end_tick, l.back().tick);
    return std::max<int64_t>(g_tsmap.bar_to_tick(8), g_tsmap.bar_to_tick(g_tsmap.pos(end_tick).bar + 3));      // 8+ bars
}

// The view bar of the piano roll and the Control tab (they share the scroll and the zoom): `total_ticks` is the canvas length.
static void roll_view_bar(const Synth& s, float& ppb, int64_t total_ticks, int64_t cur_tick, float key_w) {
    if (g_roll_view_w < 40.0f) return;                                     // the first frame: the width is not known yet
    const float tick_px = ppb / PPQ;
    ViewBarInfo v;
    v.total   = total_ticks;
    v.visible = (int64_t)(g_roll_view_w / tick_px);
    v.start   = (int64_t)(g_roll_scroll_x / tick_px);
    v.vmin    = (int64_t)(g_roll_view_w * PPQ / 300.0f);                   // the zoom limits (20..300 px/beat)
    v.vmax    = (int64_t)(g_roll_view_w * PPQ / 20.0f);
    v.cur     = cur_tick;
    v.lead    = follow_lead_ticks(g_roll_view_w, key_w, tick_px);
    if (s.loop_on && s.has_loop()) { v.loop_s = s.loop_start;  v.loop_e = s.loop_end; }
    int64_t ns, nv;
    if (view_bar("##rollviewbar", v, ns, nv)) {
        follow_user_scrolled();
        if (nv != v.visible) ppb = std::clamp(g_roll_view_w * PPQ / (float)nv, 20.0f, 300.0f);
        g_view_req_x = std::max(0.0f, (float)ns * ppb / PPQ);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The whole song; the box is what is on screen.\nDrag the box to scroll, click to jump, drag its edges to zoom.");
}

// ---- loop region ----
// Right-drag on a ruler marks the loop (snapped to beats, turns it on); a right-click without dragging clears it.
static void loop_ruler_mouse(Synth& s, bool in_ruler, int64_t m_tick) {
    static bool drag = false, moved = false;
    static int64_t anchor = 0;
    auto snap = [&](int64_t t) { return g_tsmap.snap_beat(t); };
    if (in_ruler && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) { drag = true;  moved = false;  anchor = snap(m_tick); }
    if (!drag) return;
    if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        const int64_t cur = snap(m_tick);
        if (cur != anchor) moved = true;
        if (moved) {
            const int64_t a = std::min(anchor, cur), b = std::max(anchor, cur);
            if (b > a && (a != s.loop_start || b != s.loop_end || !s.loop_on)) s.set_loop(a, b, true);
        }
    } else {
        if (!moved) {
            s.loop_start = s.loop_end = 0;  s.loop_on = false;  s.sync_loop();
            s.status = "Loop cleared";
        }
        drag = false;
    }
}

// The marked region: a strip along the bottom of the ruler and a faint tint over the canvas (teal when the loop is on, grey when off).
static void draw_loop_band(ImDrawList* dl, const Synth& s, bool ruler, float x_tick0, float tick_px, float x_l, float x_r, float y0, float y1) {
    if (!s.has_loop()) return;
    const float xa = x_tick0 + s.loop_start * tick_px, xb = x_tick0 + s.loop_end * tick_px;
    const float a = std::max(xa, x_l), b = std::min(xb, x_r);
    const bool on = s.loop_on;
    if (b > a) {
        if (ruler) dl->AddRectFilled(ImVec2(a, y1 - 8.0f), ImVec2(b, y1), on ? IM_COL32(40, 175, 165, 200) : IM_COL32(120, 120, 130, 140));
        else       dl->AddRectFilled(ImVec2(a, y0), ImVec2(b, y1), on ? IM_COL32(40, 175, 165, 26) : IM_COL32(120, 120, 130, 16));
    }
    const ImU32 edge = on ? IM_COL32(60, 210, 195, 220) : IM_COL32(140, 140, 150, 160);
    if (xa >= x_l && xa <= x_r) dl->AddLine(ImVec2(xa, y0), ImVec2(xa, y1), edge, 1.0f);
    if (xb >= x_l && xb <= x_r) dl->AddLine(ImVec2(xb, y0), ImVec2(xb, y1), edge, 1.0f);
}

// ---- song markers (named flags in the second row of the ruler) ----
// Click a flag to jump there. Double-click an empty spot of the row (or right-click: Add marker here) to add one; right-click a flag to rename or delete it.
static float marker_tab_w(const std::string& name) { return ImGui::CalcTextSize(name.c_str()).x + 8.0f; }

static bool in_marker_row(ImVec2 mp, float ruler_top, float x_l, bool hovered) {
    return hovered && mp.x > x_l && mp.y >= ruler_top + MARK_Y0 && mp.y < ruler_top + MARK_Y1;
}

// The faint line through the canvas, and (in the ruler) the flag with its name.
static void draw_marker_lines(ImDrawList* dl, const Synth& s, float x_tick0, float tick_px, float x_l, float x_r, float y0, float y1) {
    for (const SongMarker& m : s.markers) {
        const float x = std::floor(x_tick0 + m.tick * tick_px);
        if (x < x_l || x > x_r) continue;
        dl->AddLine(ImVec2(x, y0), ImVec2(x, y1), IM_COL32(170, 110, 240, 60), 1.0f);
    }
}
static void draw_marker_flags(ImDrawList* dl, const Synth& s, float x_tick0, float tick_px, float x_l, float x_r, float ruler_top) {
    for (const SongMarker& m : s.markers) {
        const float x = std::floor(x_tick0 + m.tick * tick_px), w = marker_tab_w(m.name);
        if (x > x_r || x + w < x_l) continue;
        dl->AddLine(ImVec2(x, ruler_top), ImVec2(x, ruler_top + ROLL_RULER_H), IM_COL32(170, 110, 240, 255), 1.0f);
        dl->AddRectFilled(ImVec2(x, ruler_top + MARK_Y0), ImVec2(x + w, ruler_top + MARK_Y1), IM_COL32(120, 70, 190, 235), 2.0f);
        dl->AddText(ImVec2(x + 4.0f, ruler_top + MARK_Y0 + (MARK_Y1 - MARK_Y0 - ImGui::GetFontSize()) * 0.5f), IM_COL32(245, 238, 255, 255), m.name.c_str());
    }
}

// Mouse handling for the marker row; call once per frame where the ruler is (the popup lives in the caller's window).
static void marker_ruler_ui(Synth& s, bool in_mrow, ImVec2 mp, float x_tick0, float tick_px, int64_t m_tick) {
    static int  edit_idx = -1;                       // marker being renamed (-1 = a new one)
    static int64_t edit_tick = 0;
    static char buf[40] = "";
    static bool open_it = false, focus = false;
    int hit = -1;
    if (in_mrow) {
        for (int i = (int)s.markers.size() - 1; i >= 0; --i) {
            const float x = std::floor(x_tick0 + s.markers[i].tick * tick_px);
            if (mp.x >= x && mp.x < x + marker_tab_w(s.markers[i].name)) { hit = i;  break; }
        }
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hit >= 0 && !s.recording) { s.seek(s.markers[hit].tick);  g_follow_paused = false; }
        const int64_t at = g_tsmap.snap_beat(m_tick);
        const bool dbl = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && hit < 0;
        const bool rc  = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
        if (dbl || rc) {
            edit_idx = hit;  edit_tick = at;
            std::snprintf(buf, sizeof buf, "%s", hit >= 0 ? s.markers[hit].name.c_str() : "");
            open_it = true;  focus = true;
        }
        ui_hint(hit >= 0 ? "Marker: click = jump there | right-click = rename or delete" : "Marker row: double-click or right-click = add a marker here");
    }
    if (open_it) { ImGui::OpenPopup("##markeredit");  open_it = false; }
    if (ImGui::BeginPopup("##markeredit")) {
        ImGui::TextUnformatted(edit_idx >= 0 ? "Marker" : "New marker");
        if (focus) { ImGui::SetKeyboardFocusHere();  focus = false; }
        const bool enter = ImGui::InputText("##mname", buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue);
        const bool ok = ImGui::Button(edit_idx >= 0 ? "Rename" : "Add");
        if (enter || ok) {
            if (edit_idx >= 0 && edit_idx < (int)s.markers.size()) s.markers[edit_idx].name = clean_marker_name(buf);
            else s.set_marker(edit_tick, buf);
            ImGui::CloseCurrentPopup();
        }
        if (edit_idx >= 0) {
            ImGui::SameLine();
            if (ImGui::Button("Delete") && edit_idx < (int)s.markers.size()) { s.markers.erase(s.markers.begin() + edit_idx);  ImGui::CloseCurrentPopup(); }
        }
        ImGui::EndPopup();
    }
}

// Dialogs sit in the middle of the window, and stay there when the window is resized or the UI scale changes.
static void center_next_window() {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
}

// ---------------------------------------------------------------- velocity lane (under the piano roll)

constexpr float VEL_LANE_H = 112.0f;       // height of the strip under the roll (seven lane names), border included
constexpr float ROLL_MIN_H = 90.0f;        // the roll never gets less than this: the strip gives way in a short window

// The strip under the roll shows one lane at a time: the velocity of the notes, or a controller lane of the channel (the Control tab's data).
// Its names sit in a column on the left (strip_labels, drawn by whichever lane is on show); a click picks the lane.
constexpr int STRIP_VEL  = -1;             // g_strip_lane: the velocity of the notes (otherwise a CtlType: CTL_BEND ...)
constexpr int STRIP_ROWS = CTL_COUNT + 2;  // Velocity, the controller lanes, then Tempo (lane index CTL_COUNT, as in the Control tab)
static int  g_strip_lane  = STRIP_VEL;
static bool g_strip_hover = false;         // the mouse is over a controller lane of the strip (last frame): Ctrl+Z then undoes controller edits
static bool g_strip_drag  = false;         // a controller lane of the strip is being drawn on (last frame)
static void strip_labels(ImDrawList* dl, ImVec2 view_min, ImVec2 view_max, float x_l, bool in_label, const Track& t);

// One bar per note of the channel at the note's start, as high as its velocity. It scrolls and zooms with the roll above it.
// Drag a bar to set that note's velocity (when it is selected, all selected notes move by the same amount). Drag over empty space
// to draw one velocity across the notes you pass. canvas_w is the roll's canvas width, vbar the width of the roll's vertical scrollbar
// (the lane gets the same room, so both scroll to exactly the same place).
static void draw_velocity_lane(Synth& s, Track& t, bool can_edit, float key_w, float tick_px, float canvas_w, float vbar, float hue) {
    static int              grab = -1;            // the note whose bar the mouse went down on
    static bool             painting = false;     // the mouse went down on empty space
    static bool             pushed = false;       // this drag has saved its undo step
    static std::vector<int> g_idx, g_orig;        // the notes a bar drag changes and their velocities when the mouse went down
    static int              grab_v0 = 0;
    static float            last_mx = 0.0f;
    ImGuiIO& io = ImGui::GetIO();
    if (!can_edit || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) { grab = -1;  painting = false; }
    if (grab >= (int)t.notes.size()) grab = -1;

    ImGui::SetNextWindowScroll(ImVec2(g_roll_scroll_x, -1.0f));            // the same scroll as the roll, this very frame
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool ok = ImGui::BeginChild("##ctlstrip", ImVec2(0, VEL_LANE_H), ImGuiChildFlags_Borders,
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleVar();
    if (!ok) { ImGui::EndChild(); return; }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();                     // canvas top-left (scroll applied)
    const float  lane_h = ImGui::GetContentRegionAvail().y;
    ImGui::InvisibleButton("##velcanvas", ImVec2(canvas_w + vbar, lane_h));
    const bool hovered = ImGui::IsItemHovered();

    const ImVec2 view_min(origin.x + ImGui::GetScrollX(), origin.y);
    const ImVec2 view_max(view_min.x + ImGui::GetWindowWidth(), view_min.y + lane_h);
    const float x_tick0 = origin.x + key_w;
    const float x_l = view_min.x + key_w;
    const float yt = view_min.y + 6.0f, yb = view_max.y - 5.0f;           // value 127 .. 0
    auto val_y = [&](int v) { return yb - (yb - yt) * (float)v / 127.0f; };
    auto y_val = [&](float y) { return std::clamp((int)std::lround((yb - y) / (yb - yt) * 127.0f), 1, 127); };

    const ImVec2 mp = ImGui::GetMousePos();
    const bool in_plot  = hovered && mp.x > x_l;
    const bool in_label = hovered && mp.x <= x_l;

    // The bar under the mouse: the nearest start within a few pixels (ties: the bar whose top is closest to the mouse)
    int hit = -1;
    if (can_edit && in_plot && grab < 0 && !painting) {
        float best = 1.0e9f;
        for (int i = 0; i < (int)t.notes.size(); ++i) {
            const NoteEvent& n = t.notes[i];
            const float dx = std::fabs(std::floor(x_tick0 + n.start * tick_px) + 0.5f - mp.x);
            if (dx > 4.5f) continue;
            const float score = dx * 100.0f + std::fabs(val_y(n.velocity) - mp.y) * 0.1f;
            if (score <= best) { best = score;  hit = i; }
        }
    }
    if (in_plot) {
        ui_hint("Velocity lane: drag a bar to set a note's velocity (selected notes move together) | drag over empty space to draw velocities across the notes");
        ImGui::SetMouseCursor(hit >= 0 || grab >= 0 ? ImGuiMouseCursor_ResizeNS : ImGuiMouseCursor_Arrow);
    }

    if (can_edit && in_plot && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        pushed = false;
        if (hit >= 0) {
            grab = hit;  grab_v0 = t.notes[hit].velocity;
            g_idx.clear();  g_orig.clear();
            if (t.notes[hit].selected) {
                for (int i = 0; i < (int)t.notes.size(); ++i) if (t.notes[i].selected) { g_idx.push_back(i);  g_orig.push_back(t.notes[i].velocity); }
            } else { g_idx.push_back(hit);  g_orig.push_back(t.notes[hit].velocity); }
        } else { painting = true;  last_mx = mp.x; }
    }
    if (grab >= 0 && can_edit) {
        const int v = y_val(mp.y), delta = v - grab_v0;
        bool changed = false;
        for (size_t k = 0; k < g_idx.size(); ++k)
            if (std::clamp(g_orig[k] + delta, 1, 127) != t.notes[g_idx[k]].velocity) { changed = true;  break; }
        if (changed) {
            if (!pushed) { s.push_undo(s.channel);  pushed = true; }
            for (size_t k = 0; k < g_idx.size(); ++k) t.notes[g_idx[k]].velocity = std::clamp(g_orig[k] + delta, 1, 127);
        }
        ImGui::SetTooltip("%d", t.notes[grab].velocity);
    }
    if (painting && can_edit) {
        const int v = y_val(mp.y);
        const float a = std::min(last_mx, mp.x) - 2.0f, b = std::max(last_mx, mp.x) + 2.0f;
        for (NoteEvent& n : t.notes) {
            const float x = std::floor(x_tick0 + n.start * tick_px) + 0.5f;
            if (x < a || x > b || n.velocity == v) continue;
            if (!pushed) { s.push_undo(s.channel);  pushed = true; }
            n.velocity = v;
        }
        last_mx = mp.x;
        ImGui::SetTooltip("%d", v);
    }

    // ---- draw ----
    dl->PushClipRect(view_min, view_max, true);
    dl->AddRectFilled(view_min, view_max, IM_COL32(24, 24, 28, 255));
    const int64_t t_first = std::max<int64_t>(0, (int64_t)std::floor((x_l - x_tick0) / tick_px));
    const int64_t t_last  = (int64_t)std::ceil((view_max.x - x_tick0) / tick_px);
    draw_beat_lines(dl, t_first, t_last, tick_px, x_tick0, view_min.y, view_max.y);
    for (int v : { 32, 64, 96, 127 })
        dl->AddLine(ImVec2(x_l, std::floor(val_y(v))), ImVec2(view_max.x, std::floor(val_y(v))), IM_COL32(255, 255, 255, v == 127 ? 34 : 18));

    for (int pass = 0; pass < 2; ++pass)                                  // selected bars on top
        for (int i = 0; i < (int)t.notes.size(); ++i) {
            const NoteEvent& n = t.notes[i];
            if (n.selected != (pass == 1)) continue;
            const float x = std::floor(x_tick0 + n.start * tick_px);
            if (x < x_l - 4.0f || x > view_max.x + 4.0f) continue;
            const float y = std::floor(val_y(n.velocity));
            const bool active = i == hit || (grab >= 0 && std::find(g_idx.begin(), g_idx.end(), i) != g_idx.end());
            ImU32 col = ImColor::HSV(hue, 0.80f, 0.55f + 0.45f * n.velocity / 127.0f);
            if (n.selected) col = n.pasted ? ImColor::HSV(0.38f, 0.55f, 1.0f) : ImColor::HSV(hue, 0.4f, 1.0f);
            if (active) col = IM_COL32(255, 255, 255, 255);
            dl->AddRectFilled(ImVec2(x - 1.0f, y), ImVec2(x + 2.0f, yb), col & 0xDDFFFFFF);                  // stem
            dl->AddRectFilled(ImVec2(x - 3.0f, y - 1.0f), ImVec2(x + 4.0f, y + 3.0f), col);              // head
        }

    dl->PopClipRect();
    dl->AddText(ImVec2(x_l + 4.0f, yt), IM_COL32(110, 110, 125, 255), "127");                         // the scale, inside the plot
    dl->AddText(ImVec2(x_l + 4.0f, yb - ImGui::GetTextLineHeight()), IM_COL32(110, 110, 125, 255), "0");
    strip_labels(dl, view_min, view_max, x_l, in_label, t);                // the lane names on the left
    (void)io;
    ImGui::EndChild();
}

static void draw_control_strip(Synth& s, Track& t, bool can_edit, float key_w, float tick_px, float canvas_w, float vbar, int cstep);

// The grid controller points are drawn on: the snap (never finer than 1/32), and with Snap Off one point per pixel at the current zoom
// (about 12 ticks at 80 px/beat, 3 at 300 px/beat; never below one tick), so zooming in draws finer without a point per tick.
static int ctl_draw_step(int snap_ticks, float tick_px) {
    if (snap_ticks > 1) return std::max(snap_ticks, PPQ / 8);
    return std::max(1, (int)std::lround(1.0f / std::max(tick_px, 1.0e-4f)));
}

static void draw_piano_roll(Synth& s) {
    static const char* SNAP_NAMES[] = { "1/4", "1/8", "1/16", "1/32", "Off" };
    static const int   SNAP_TICKS[] = { PPQ, PPQ / 2, PPQ / 4, PPQ / 8, 1 };
    int&           snap_idx    = g_prefs.snap_idx;   // 1/16 by default; these four live in g_prefs so they are saved
    float&         ppb         = g_prefs.zoom;       // pixels per beat (zoom)
    static int     drag_note   = -1;          // the note the mouse went down on (-1 = no drag)
    static int     drag_mode   = 0;           // 1 = move, 2 = resize
    static bool    drag_new    = false;       // the note was just created by this click
    static bool    drag_pushed = false;       // this drag has already saved its undo step
    static int64_t drag_dt     = 0;           // move: ticks between the mouse and the note start
    static std::vector<int>       drag_idx;   // the notes this drag changes: the selection
    static std::vector<NoteEvent> drag_orig;  // ... as they were when the mouse went down
    static NoteEvent drag_anchor{};           // the note under the mouse
    static int     aud_pitch   = -1;          // pitch being auditioned
    static bool    marquee     = false;       // Shift+drag on empty space: rubber-band selection
    static bool    marq_add    = false;       // Ctrl held: add to the selection instead of replacing it
    static float   marq_t0 = 0, marq_p0 = 0;  // marquee start: ticks, pitch (note n spans n .. n+1)
    static bool    seek_drag   = false;       // the mouse went down on the ruler
    static bool    ctl_strip   = true;        // the strip under the roll: Velocity, or one controller lane of the Control tab
    static bool    drum_grid   = true;        // drum kit selected: show the drum grid (button to turn it off)
    static bool    last_drum   = false;       // was the drum grid showing last frame (to reset the scroll when it changes)
    static bool    paint       = false;       // drum grid: the mouse went down on an empty cell and paints hits along the row
    static int     paint_note  = 0;           // ... on this row
    static int64_t paint_tick  = 0;           // ... the last cell it filled
    bool&          ghost       = g_prefs.ghost;      // faint notes of the other channels
    static int     pending     = 0;           // 1 = undo, 2 = redo (from the buttons, done at the start of the next frame)
    static int64_t view_l = 0, view_r = 0;    // the ticks in view (from the previous frame): where Ctrl+V pastes
    static int     view_lo = 0, view_hi = 127;   // the pitches in view (same idea)
    bool&          pencil      = g_prefs.pencil;     // true: click on empty space adds a note; false: cursor mode (select)

    const ImGuiIO& io = ImGui::GetIO();
    const bool running  = g_transport_running.load();
    const bool can_edit = !running;

    auto do_paste = [&]() {                   // where the copied notes came from if that is in view, else into the view
        const bool origin_in_view = s.clip_origin + s.clip_span >= view_l && s.clip_origin <= view_r;
        int shift = 0;
        if (s.clip_hi < view_lo || s.clip_lo > view_hi)
            shift = (view_lo + view_hi) / 2 - (s.clip_lo + s.clip_hi) / 2;
        shift = std::clamp(shift, -s.clip_lo, 127 - s.clip_hi);
        s.paste(origin_in_view ? s.clip_origin : (view_l + PPQ - 1) / PPQ * PPQ, shift);
    };

    // ---- shortcuts (before anything holds a reference to a track: undo can change the selected channel) ----
    const bool strip_focus = g_strip_hover && ctl_strip, strip_busy = g_strip_drag && ctl_strip;     // from the last frame
    g_strip_hover = g_strip_drag = false;
    if (can_edit && drag_note < 0 && !marquee && !strip_busy && !io.WantTextInput) {
        int cmd = pending;
        if (io.KeyCtrl) {
            if (ImGui::IsKeyPressed(ImGuiKey_Z)) cmd = io.KeyShift ? 2 : 1;
            if (ImGui::IsKeyPressed(ImGuiKey_Y)) cmd = 2;
            if (ImGui::IsKeyPressed(ImGuiKey_C, false)) s.copy_selection(false);
            if (ImGui::IsKeyPressed(ImGuiKey_X, false)) s.copy_selection(true);
            if (ImGui::IsKeyPressed(ImGuiKey_V, false)) do_paste();
            if (ImGui::IsKeyPressed(ImGuiKey_A, false)) s.select_all();
            if (ImGui::IsKeyPressed(ImGuiKey_D, false)) s.select_none();
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace)) s.delete_selected();
        if (strip_focus && g_strip_lane == CTL_COUNT) { if (cmd == 1) s.tempo_undo(); else if (cmd == 2) s.tempo_redo(); }   // the Tempo lane
        else if (strip_focus) { if (cmd == 1) s.ctl_undo(); else if (cmd == 2) s.ctl_redo(); }                 // the mouse is over the Control strip
        else             { if (cmd == 1) s.undo();     else if (cmd == 2) s.redo(); }
    }
    pending = 0;

    Track& t = s.tracks[s.channel];
    const int  step     = SNAP_TICKS[snap_idx];
    if (!can_edit) { drag_note = -1; marquee = false; paint = false; }

    // ---- drum grid: when the channel plays a drum kit, the roll becomes one named row per drum, with one-step hits ----
    const bool is_kit = s.is_drum_channel(s.channel);
    const bool drum   = is_kit && drum_grid;
    int top_note = 127, bot_note = 0;                                     // the rows shown (the piano roll shows all 128)
    static const Synth::KeyInfo no_keys;
    const Synth::KeyInfo& ki = drum ? s.key_info(s.cur().preset) : no_keys;   // the keys this kit provides, with their names
    if (drum) {
        top_note = ki.any ? ki.hi : DRUM_HI;  bot_note = ki.any ? ki.lo : DRUM_LO;   // the kit's own keys (GM map if unknown); widened for notes outside
        for (const NoteEvent& n : t.notes) { top_note = std::max(top_note, n.note);  bot_note = std::min(bot_note, n.note); }
    }
    const int   nrows = top_note - bot_note + 1;
    const float RH = g_prefs.roll_row_h;                                  // pixels per semitone (Height slider)
    const float row_h = drum ? std::floor(RH * DRUM_ROW_H / ROLL_ROW_H_DEF) : RH;
    const float key_w = drum ? DRUM_KEY_W : roll_key_w();
    const int   cell  = step >= PPQ / 8 ? step : PPQ / 4;                 // a hit is one cell wide (snap size; 1/16 if snap is off)
    const int   gstep = drum ? cell : step;                               // the grid that clicks and drags snap to
    if (drag_note >= (int)t.notes.size()) drag_note = -1;

    // ---- controls ----
    bool any_sel = false;
    const bool cursor_mode = (!pencil) != io.KeyShift;    // the mode in effect: the chosen one, swapped while Shift is held
    for (const NoteEvent& n : t.notes) if (n.selected) { any_sel = true; break; }

    const TbWrap tbw;                                                      // the toolbar wraps (see TbWrap)
    auto tb_next = [&](float w, float prev = -1.0f) { tbw.next(w, prev); };
    auto tb_sep  = [&](float w) { tbw.sep(w); };
    auto tb_chk  = &TbWrap::chk;
    auto tb_txt  = &TbWrap::txt;

    LabelIcon(IC_SNAP, "Snap:", "Snap: the grid that notes snap to (Off = no grid).");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    ImGui::Combo("##snap", &snap_idx, SNAP_NAMES, IM_ARRAYSIZE(SNAP_NAMES));
    {   // the song's key: shades the notes of the scale in the roll, and is written to a .mid as its key signature
        const float kw = ImGui::CalcTextSize("Key:").x + ImGui::GetStyle().ItemSpacing.x * 3.0f + 54.0f + 84.0f;
        tb_sep(kw);
        ImGui::TextUnformatted("Key:");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The song's key. It never changes a note: the notes of its scale are tinted in the roll,\nand it is saved in the project and in an exported .mid (key signature).");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(54.0f);
        if (ImGui::BeginCombo("##keyroot", s.key_root < 0 ? "None" : key_root_name(s.key_root))) {
            if (ImGui::Selectable("None", s.key_root < 0)) s.key_root = -1;
            for (int k = 0; k < 12; ++k) if (ImGui::Selectable(key_root_name(k), s.key_root == k)) s.key_root = k;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(84.0f);
        ImGui::BeginDisabled(s.key_root < 0);
        if (ImGui::BeginCombo("##keymode", s.key_minor ? "minor" : "major")) {
            if (ImGui::Selectable("major", !s.key_minor)) s.key_minor = false;
            if (ImGui::Selectable("minor", s.key_minor)) s.key_minor = true;
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
    }
    tb_sep(label_icon_w(IC_ZOOM, "Zoom:") + ImGui::GetStyle().ItemSpacing.x + 120.0f);
    LabelIcon(IC_ZOOM, "Zoom:", "Zoom: pixels per beat (Ctrl+wheel over the roll does the same).");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::SliderFloat("##zoom", &ppb, 20.0f, 300.0f, "%.0f px/beat");
    tb_sep(label_icon_w(IC_HEIGHT, "Height:") + ImGui::GetStyle().ItemSpacing.x + 90.0f);
    LabelIcon(IC_HEIGHT, "Height:", "Height: of a key row (vertical zoom).");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    ImGui::SliderFloat("##rowh", &g_prefs.roll_row_h, 10.0f, 80.0f, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Height of a key row (vertical zoom). The drum grid follows it.");
    tb_next(follow_btn_w());
    follow_button("##rollfollow");
    tb_next(icon_btn_w(IC_QUANTIZE, "Quantize"));
    ImGui::BeginDisabled(!can_edit || t.notes.empty() || step <= 1);
    if (IconButton("quantize", IC_QUANTIZE, "Quantize")) {
        s.push_undo(s.channel);
        quantize_track(t, step);
        s.status = "Quantized channel " + std::to_string(s.channel + 1) + " to " + SNAP_NAMES[snap_idx];
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Quantize: move every note's start and length to the nearest snap step.");
    tb_next(icon_available(IC_GHOST) ? icon_btn_w(IC_GHOST, "") : tb_chk("Ghost notes"));
    ImGui::BeginDisabled(drum);                                           // other channels' notes don't fit the drum rows
    if (icon_available(IC_GHOST)) { if (IconButton("ghost", IC_GHOST, "Ghost notes", ghost)) ghost = !ghost; }
    else ImGui::Checkbox("Ghost notes", &ghost);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Ghost notes: show the other channels' notes faintly, in their channel colour.\nThey can't be edited from here.");
    tb_next(icon_available(IC_CONTROL) ? icon_btn_w(IC_CONTROL, "") : tb_chk("Control"));
    if (icon_available(IC_CONTROL)) { if (IconButton("ctlstrip", IC_CONTROL, "Control", ctl_strip)) ctl_strip = !ctl_strip; }
    else ImGui::Checkbox("Control", &ctl_strip);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Control: show the strip under the roll. Click a lane name on its left:\n"
                          "Velocity: one bar per note, drag a bar to change its velocity (selected notes move together)\n"
                          "Bend, Mod, Sustain, Volume, Pan: draw with the pencil, right-drag erases; the same data as the Control tab\n"
                          "Ctrl+Z over a controller lane undoes controller edits.\n"
                          "The strip hides while the window is too short to leave room for the roll.");

    // second row: edit buttons and the mode
    auto tip = [](const char* text) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", text);
    };
    ImGui::BeginDisabled(!can_edit || s.undo_stack.empty());
    if (IconButton("undo", IC_UNDO, "Undo")) pending = 1;
    ImGui::EndDisabled();
    tip("Undo (Ctrl+Z)");
    tb_next(icon_btn_w(IC_REDO, "Redo"));
    ImGui::BeginDisabled(!can_edit || s.redo_stack.empty());
    if (IconButton("redo", IC_REDO, "Redo")) pending = 2;
    ImGui::EndDisabled();
    tip("Redo (Ctrl+Y or Ctrl+Shift+Z)");

    tb_sep(icon_btn_w(IC_CUT, "Cut"));
    ImGui::BeginDisabled(!can_edit || !any_sel);
    if (IconButton("cut", IC_CUT, "Cut")) s.copy_selection(true);
    ImGui::EndDisabled();
    tip("Cut: copy the selected notes and remove them (Ctrl+X).");
    tb_next(icon_btn_w(IC_COPY, "Copy"));
    ImGui::BeginDisabled(!can_edit || !any_sel);
    if (IconButton("copy", IC_COPY, "Copy")) s.copy_selection(false);
    ImGui::EndDisabled();
    tip("Copy the selected notes (Ctrl+C).");
    tb_next(icon_btn_w(IC_PASTE, "Paste"));
    ImGui::BeginDisabled(!can_edit || s.clipboard.empty());
    if (IconButton("paste", IC_PASTE, "Paste")) do_paste();
    ImGui::EndDisabled();
    tip("Paste: where they came from, or into the current view if that is scrolled out of sight (Ctrl+V).");
    tb_next(icon_btn_w(IC_DELETE, "Delete"));
    ImGui::BeginDisabled(!can_edit || !any_sel);
    if (IconButton("delete", IC_DELETE, "Delete")) s.delete_selected();
    ImGui::EndDisabled();
    tip("Delete the selected notes (Delete or Backspace).");
    tb_next(icon_btn_w(IC_REPEAT, "Repeat..."));
    ImGui::BeginDisabled(!can_edit || !any_sel);
    if (IconButton("repeat", IC_REPEAT, "Repeat...")) ImGui::OpenPopup("##repeat");
    ImGui::EndDisabled();
    tip("Repeat...: repeat the selected notes N times, one copy after another (real notes, one undo step).");
    const float repeat_right = ImGui::GetItemRectMax().x;                  // (the popup below changes "the last item")
    if (ImGui::BeginPopup("##repeat")) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();   // Esc closes it (the program takes the key from ImGui otherwise)
        static int times = 3;
        static int unit  = 0;
        ImGui::TextDisabled("Repeat the selection");
        ImGui::SetNextItemWidth(110.0f);
        ImGui::InputInt("times", &times, 1, 4);
        times = std::clamp(times, 1, 64);
        ImGui::SetNextItemWidth(150.0f);
        ImGui::Combo("spacing", &unit, "Whole bars\0Beats\0Exact length\0");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("How far apart the copies are, from the first selected note to the end of the last one:\n"
                              "Whole bars: rounded up to a bar, so a phrase stays on the bar lines\n"
                              "Beats: rounded up to a beat\n"
                              "Exact length: no rounding");
        if (ImGui::Button("Repeat", ImVec2(110.0f, 0))) { s.repeat_selection(times, unit); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
    tb_next(icon_btn_w(IC_LOOP_IT, "Loop it"), repeat_right);
    ImGui::BeginDisabled(!any_sel);
    if (IconButton("loopit", IC_LOOP_IT, "Loop it")) {
        int64_t first = INT64_MAX, last = 0;
        for (const NoteEvent& n : t.notes) if (n.selected && n.length > 0) { first = std::min(first, n.start);  last = std::max(last, n.start + n.length); }
        if (first != INT64_MAX) {                                          // whole bars around the selection
            s.set_loop(g_tsmap.bar_start(first), g_tsmap.ceil_bar(last), true);
        }
    }
    ImGui::EndDisabled();
    tip("Loop it: loop the bars the selected notes are in (turns the loop on). Works while playing, too.");

    tb_sep(icon_btn_w(IC_SELECT_ALL, "All"));
    ImGui::BeginDisabled(!can_edit || t.notes.empty());
    if (IconButton("selall", IC_SELECT_ALL, "All")) s.select_all();
    ImGui::EndDisabled();
    tip("Select all: every note in this channel (Ctrl+A).");
    tb_next(icon_btn_w(IC_DESELECT, "Deselect"));
    ImGui::BeginDisabled(!can_edit || !any_sel);
    if (IconButton("deselect", IC_DESELECT, "Deselect")) s.select_none();
    ImGui::EndDisabled();
    tip("Deselect: clear the selection (Ctrl+D).");

    tb_sep(icon_btn_w(IC_PENCIL, "Pencil"));
    auto mode_button = [&](const char* id, Icon ic, const char* label, bool active, const char* text) {
        const bool clicked = IconButton(id, ic, label, active);
        tip(text);
        return clicked;
    };
    if (mode_button("pencil", IC_PENCIL, "Pencil", !cursor_mode, "Pencil mode: click on empty space to write a note (drag right to lengthen).\nHold Shift to use the other mode.")) pencil = true;
    tb_next(icon_btn_w(IC_CURSOR, "Cursor"));
    if (mode_button("cursor", IC_CURSOR, "Cursor", cursor_mode, "Cursor mode: click on empty space to deselect, drag to select a box.\nNotes can still be moved, resized and right-click deleted.\nHold Shift to use the other mode.")) pencil = false;
    if (is_kit) {                                                         // only when a drum kit is selected
        tb_next(icon_btn_w(IC_DRUM_GRID, "Drum grid"));
        if (mode_button("drumgrid", IC_DRUM_GRID, "Drum grid", drum_grid, "Drum kit: one row per drum, one-step hits. Click a cell to add or remove a hit,\ndrag along a row to paint. Turn off to see the normal piano roll.")) drum_grid = !drum_grid;
        const Synth::KeyInfo& kk = s.key_info(s.cur().preset);
        if (kk.any) { char kb[48];  std::snprintf(kb, sizeof kb, "%d sounds, keys %d-%d", kk.count, kk.lo, kk.hi);  tb_next(tb_txt(kb));  ImGui::TextDisabled("%s", kb); }
    }

    tb_next(icon_btn_w(IC_HELP, "(?)"));
    IconButton("##tbhelp", IC_HELP, "(?)");
    if (ImGui::IsItemHovered())
        WrappedTooltip("Drum kit selected: the drum grid. Pencil: click a cell to add a hit, click it again to remove it,\n"
                          "drag along a row to paint hits. Cursor: select and move hits. (Button 'Drum grid' switches it off.)\n"
                          "Pencil mode: click empty space to add a note (drag right to lengthen)\n"
                          "Cursor mode: click empty space to deselect, drag to select a box (Ctrl: add to the selection)\n"
                          "Drag a note: move it (all selected notes move together)\n"
                          "Drag its right edge: resize\n"
                          "Click a note: select it. Ctrl+click: add to / remove from the selection\n"
                          "Hold Shift: use the other mode while it is held (Pencil <-> Cursor)\n"
                          "Right-click a note: delete it\n"
                          "Ctrl+A select all, Ctrl+D select none, Delete delete selected\n"
                          "Ctrl+C copy, Ctrl+X cut, Ctrl+V paste\n"
                          "Ctrl+Z undo, Ctrl+Y or Ctrl+Shift+Z redo\n"
                          "Click or drag on the ruler: set the start position (Play and Rec begin there; works while playing)\n"
                          "Right-drag on the ruler: mark the loop region; right-click on the ruler clears it\n"
                          "Ctrl+wheel: zoom");
    if (!can_edit) { tb_next(tb_txt("locked while playing"));  ImGui::TextDisabled("locked while playing"); }

    // ---- canvas size ----
    const int64_t cur_tick = frames_to_ticks(g_song_pos.load());
    const int64_t total_ticks = canvas_ticks(t, running, cur_tick, ppb / PPQ);
    roll_view_bar(s, ppb, total_ticks, cur_tick, key_w);                   // before tick_px: a zoom from the bar counts this frame
    const float tick_px  = ppb / PPQ;
    const float canvas_w = key_w + total_ticks * tick_px;
    const float canvas_h = ROLL_RULER_H + nrows * row_h;

    static float last_row_h = 0.0f, last_sy = 0.0f;                         // a new row height: keep the same keys in the middle of the view
    float req_y = -1.0f;
    if (last_row_h > 0.0f && std::fabs(row_h - last_row_h) > 0.01f && drum == last_drum) {
        const float half = ImGui::GetContentRegionAvail().y * 0.5f;
        req_y = std::max(0.0f, (last_sy + half - ROLL_RULER_H) * row_h / last_row_h + ROLL_RULER_H - half);
    }
    last_row_h = row_h;
    if (g_view_req_x >= 0.0f || req_y >= 0.0f) ImGui::SetNextWindowScroll(ImVec2(g_view_req_x, req_y));   // the view bar's scroll / the height change, this very frame
    g_view_req_x = -1.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const float lane_cost = VEL_LANE_H + ImGui::GetStyle().ItemSpacing.y;
    const float roll_room = ImGui::GetContentRegionAvail().y;
    const bool show_strip = ctl_strip && roll_room - lane_cost >= ROLL_MIN_H;   // in a short window the strip gives way: the roll keeps its room
    const int  strips = show_strip ? 1 : 0;
    const bool child_ok = ImGui::BeginChild("##roll", ImVec2(0, strips ? -(float)strips * lane_cost : 0.0f),
                                            ImGuiChildFlags_Borders);                       // no horizontal scroll bar: the view bar scrolls (the wheel and Follow still do)
    ImGui::PopStyleVar();
    if (!child_ok) { ImGui::EndChild(); return; }
    g_roll_view_w = ImGui::GetContentRegionAvail().x - key_w;

    if (ImGui::IsWindowAppearing() || drum != last_drum)                  // first time, or the view changed kind
        ImGui::SetScrollY(drum ? canvas_h : (127 - 84) * RH);       // drums: the bottom (kick, snare, hats); piano: around C4..C6
    if (ImGui::IsWindowAppearing()) { ImGui::SetScrollX(g_roll_scroll_x);  g_follow_expect = -1.0f; }   // where the Control tab left it
    last_drum = drum;

    const ImVec2 origin = ImGui::GetCursorScreenPos();                    // canvas top-left (scroll applied)
    ImGui::InvisibleButton("##canvas", ImVec2(canvas_w, canvas_h));
    const bool hovered = ImGui::IsItemHovered();

    const ImVec2 view_min(origin.x + ImGui::GetScrollX(), origin.y + ImGui::GetScrollY());   // visible area
    const ImVec2 view_max(view_min.x + ImGui::GetWindowWidth(), view_min.y + ImGui::GetWindowHeight());
    const float x_tick0 = origin.x + key_w;                          // x of tick 0
    const float row0_y  = origin.y + ROLL_RULER_H;                        // y of the top row (note top_note)
    const float x_l = view_min.x + key_w;
    const float x_r = std::min(view_max.x, origin.x + canvas_w);

    // ---- mouse -> tick / note ----
    const ImVec2 mp = ImGui::GetMousePos();
    const float  mx = mp.x - x_tick0;
    const int64_t m_tick = (int64_t)std::floor(mx / tick_px);
    const int m_note = std::clamp(top_note - (int)std::floor((mp.y - row0_y) / row_h), bot_note, top_note);
    const float m_pitch = (top_note + 1.0f) - (mp.y - row0_y) / row_h;    // note n spans n .. n+1
    const bool in_area  = hovered && mp.x > x_l && mp.y > view_min.y + ROLL_RULER_H;
    const bool in_mrow  = in_marker_row(mp, view_min.y, x_l, hovered);
    const bool in_ruler = hovered && mp.x > x_l && mp.y >= view_min.y && mp.y < view_min.y + ROLL_RULER_H && !in_mrow;
    if (in_ruler) ui_hint("Ruler: click or drag = start position (jumps while playing) | double-click = time signature from that bar | right-drag = loop region, right-click clears it | Ctrl+wheel zooms");
    else if (in_area) ui_hint(drum && !cursor_mode ? "Drum grid: click to add or remove a hit, drag to paint | Shift = cursor mode | Ctrl+wheel zooms"
                            : !cursor_mode ? "Pencil: click to add a note (drag = length) | drag a note to move it, its end to resize | right-click deletes | Ctrl+click selects | Shift = cursor"
                                           : "Cursor: drag a box to select (Ctrl adds) | drag a note to move it | right-click deletes | Shift = pencil | Ctrl+wheel zooms");

    if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f)
        ppb = std::clamp(ppb * (io.MouseWheel > 0 ? 1.15f : 1.0f / 1.15f), 20.0f, 300.0f);
    else if (hovered && (io.MouseWheelH != 0.0f || (io.KeyShift && io.MouseWheel != 0.0f))) follow_user_scrolled();   // sideways wheel: by hand

    auto note_len = [&](const NoteEvent& n) { return n.length < 0 ? std::max<int64_t>(1, cur_tick - n.start) : n.length; };

    int hit = -1;  bool edge = false;                                     // note under the mouse
    if (in_area) {
        for (int i = (int)t.notes.size() - 1; i >= 0; --i) {
            const NoteEvent& n = t.notes[i];
            if (n.note != m_note) continue;
            const float a = n.start * tick_px, b = (n.start + (drum ? cell : note_len(n))) * tick_px;   // px from tick 0
            if (mx >= a && mx <= b) { hit = i; edge = !drum && (b - a) > 14.0f && (b - mx) < 6.0f && n.length >= 0; break; }
        }
    }

    // ---- autoscroll: while dragging near (or past) the edge of the view, the view follows the mouse ----
    if ((drag_note >= 0 || marquee || seek_drag || paint) && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
        const float zone = 28.0f, max_speed = 900.0f;                     // edge band in pixels; pixels per second at full tilt
        auto tilt = [&](float pos, float lo, float hi) {                  // -1 .. +1: how far into the band, towards lo or hi
            if (pos < lo + zone) return -std::min(1.0f, (lo + zone - pos) / zone);
            if (pos > hi - zone) return  std::min(1.0f, (pos - (hi - zone)) / zone);
            return 0.0f;
        };
        const float tx = tilt(mp.x, x_l, view_max.x);
        const float ty = tilt(mp.y, view_min.y + ROLL_RULER_H, view_max.y);
        if (tx != 0.0f) { follow_user_scrolled();  ImGui::SetScrollX(std::max(0.0f, ImGui::GetScrollX() + tx * max_speed * io.DeltaTime)); }
        if (ty != 0.0f && !seek_drag) ImGui::SetScrollY(std::max(0.0f, ImGui::GetScrollY() + ty * max_speed * io.DeltaTime));
    }

    // ---- seeking: click or drag on the ruler sets the start position (and jumps, while playing) ----
    if (hovered && mp.x > x_l && mp.y >= view_min.y && mp.y < view_min.y + ROLL_RULER_H && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) ruler_hover_tip(m_tick, step);
    if (in_ruler) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (in_ruler && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !s.recording) seek_drag = true;
    if (seek_drag) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !s.recording) {
            const int64_t tk = snap_round(m_tick, step);
            if (tk != s.play_from || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { s.seek(tk);  g_follow_paused = false; }
        } else seek_drag = false;
    }
    if (in_ruler && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !s.recording && !g_transport_running.load()) g_ts_edit_bar = g_tsmap.pos(g_tsmap.bar_start(std::max<int64_t>(0, m_tick))).bar;   // double-click: time signature from this bar
    loop_ruler_mouse(s, in_ruler, m_tick);
    marker_ruler_ui(s, in_mrow, mp, x_tick0, tick_px, m_tick);

    // ---- editing ----
    if (can_edit && in_area) {
        if (hit >= 0) ImGui::SetMouseCursor(edge ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (hit >= 0 && io.KeyCtrl) {
                t.notes[hit].selected = !t.notes[hit].selected;           // Ctrl+click: toggle, no drag
                t.notes[hit].pasted   = false;
            } else if (hit >= 0 && drum && !cursor_mode) {                // drum grid, pencil: clicking a hit removes it
                s.push_undo(s.channel);
                t.notes.erase(t.notes.begin() + hit);
                hit = -1;
            } else if (hit >= 0) {
                if (!t.notes[hit].selected) { s.select_none(); t.notes[hit].selected = true; }
                drag_note = hit;  drag_mode = edge ? 2 : 1;  drag_new = false;  drag_pushed = false;
                drag_dt = m_tick - t.notes[hit].start;
                drag_idx.clear();  drag_orig.clear();                     // the whole selection moves with it
                for (int i = 0; i < (int)t.notes.size(); ++i)
                    if (t.notes[i].selected) { drag_idx.push_back(i); drag_orig.push_back(t.notes[i]); }
                drag_anchor = t.notes[hit];
                s.audition_on(drag_anchor.note, drag_anchor.velocity);  aud_pitch = drag_anchor.note;
            } else if (cursor_mode) {
                marquee = true;  marq_add = io.KeyCtrl;
                marq_t0 = mx / tick_px;  marq_p0 = m_pitch;
            } else if (drum && ki.any && !ki.avail[m_note]) {             // a key this kit has no sound for
                s.status = "This kit has no sound on that key";
            } else if (drum) {                                            // drum grid, pencil: a one-step hit; drag to paint more
                s.push_undo(s.channel);
                s.select_none();
                paint_tick = snap_floor(m_tick, cell);
                t.notes.push_back(NoteEvent{ paint_tick, cell, m_note, s.cur().velocity, true });
                paint = true;  paint_note = m_note;
                s.audition_on(m_note, s.cur().velocity);  aud_pitch = m_note;
            } else {
                s.push_undo(s.channel);
                s.select_none();
                t.notes.push_back(NoteEvent{ snap_floor(m_tick, step), step, m_note, s.cur().velocity, true });
                drag_note = (int)t.notes.size() - 1;  drag_mode = 2;  drag_new = true;  drag_pushed = true;
                drag_idx.assign(1, drag_note);  drag_orig.assign(1, t.notes.back());
                drag_anchor = t.notes.back();
                s.audition_on(m_note, s.cur().velocity);  aud_pitch = m_note;
            }
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hit >= 0) {
            s.push_undo(s.channel);
            t.notes.erase(t.notes.begin() + hit);
            drag_note = -1;
            hit = -1;
        }
    }
    if (drag_note >= 0) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (drag_new || ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {   // existing notes wait for a real drag
                if (!drag_pushed) { s.push_undo(s.channel); drag_pushed = true; }    // saved just before the first change
                if (drag_mode == 1) {                                                // move the whole selection
                    int64_t dt = snap_round(m_tick - drag_dt, gstep) - drag_anchor.start;
                    int dn = m_note - drag_anchor.note;
                    int64_t first = INT64_MAX;  int lo = 127, hi = 0;
                    for (const NoteEvent& o : drag_orig) { first = std::min(first, o.start);  lo = std::min(lo, o.note);  hi = std::max(hi, o.note); }
                    dt = std::max(dt, -first);                                       // nothing before tick 0
                    dn = std::clamp(dn, -lo, 127 - hi);                              // nothing outside 0..127
                    for (size_t k = 0; k < drag_idx.size(); ++k) {
                        t.notes[drag_idx[k]].start = drag_orig[k].start + dt;
                        t.notes[drag_idx[k]].note  = drag_orig[k].note + dn;
                    }
                    if (drag_anchor.note + dn != aud_pitch) { aud_pitch = drag_anchor.note + dn; s.audition_on(aud_pitch, drag_anchor.velocity); }
                } else {                                                             // resize the whole selection
                    const int64_t dl_ = std::max<int64_t>(step, snap_round(m_tick, step) - drag_anchor.start) - drag_anchor.length;
                    for (size_t k = 0; k < drag_idx.size(); ++k)
                        t.notes[drag_idx[k]].length = std::max<int64_t>(step, drag_orig[k].length + dl_);
                }
            }
        } else {
            s.audition_off();  aud_pitch = -1;
            if (!drag_pushed && !drag_new && !io.KeyCtrl && drag_idx.size() > 1) {   // plain click on one of several: keep only it
                s.select_none();
                t.notes[drag_note].selected = true;
            }
            drag_note = -1;
            sort_track(t);                                                // keep the Notes tab in time order (selection travels along)
        }
    }
    if (paint) {                                                          // drum grid: fill the cells the mouse passes along the row
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const int64_t to = snap_floor(m_tick, cell);
            const int64_t dir = to > paint_tick ? cell : -cell;
            while (to != paint_tick && paint_tick + dir >= 0) {
                paint_tick += dir;
                bool there = false;
                for (const NoteEvent& n : t.notes) if (n.note == paint_note && n.start == paint_tick) { there = true; break; }
                if (!there) t.notes.push_back(NoteEvent{ paint_tick, cell, paint_note, s.cur().velocity, true });
                if (paint_tick == to) break;
            }
        } else {
            paint = false;
            s.audition_off();  aud_pitch = -1;
            sort_track(t);
        }
    }
    if (marquee && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {          // finish the box: select what it touches
        const float t1 = mx / tick_px;
        const float ta = std::min(marq_t0, t1), tb = std::max(marq_t0, t1);
        const float pa = std::min(marq_p0, m_pitch), pb = std::max(marq_p0, m_pitch);
        if (!marq_add) s.select_none();
        for (NoteEvent& n : t.notes) {
            const float ns = (float)n.start, ne = (float)(n.start + std::max<int64_t>(n.length, 1));
            if (ne >= ta && ns <= tb && n.note + 1 > pa && n.note < pb) n.selected = true;
        }
        marquee = false;
    }

    // ---- draw: rows ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int n = bot_note; n <= top_note; ++n) {
        const float y = row0_y + (top_note - n) * row_h;
        if (y + row_h < view_min.y || y > view_max.y) continue;
        const bool dark = drum ? (n & 1) != 0 : is_black_key(n);              // drum rows simply alternate
        const bool missing = drum && ki.any && !ki.avail[n];                  // no sound on this key: a flat, darker row
        dl->AddRectFilled(ImVec2(x_l, y), ImVec2(x_r, y + row_h), missing ? IM_COL32(16, 16, 18, 255) : dark ? IM_COL32(26, 26, 30, 255) : IM_COL32(38, 38, 44, 255));
        if (!drum && s.key_root >= 0 && key_scale_has(s.key_root, s.key_minor, n % 12))      // the song's key: the notes of its scale are tinted, the tonic more
            dl->AddRectFilled(ImVec2(x_l, y), ImVec2(x_r, y + row_h), n % 12 == s.key_root ? IM_COL32(80, 170, 130, 52) : IM_COL32(80, 170, 130, 20));
        if (drum || n % 12 == 0) dl->AddLine(ImVec2(x_l, y + row_h), ImVec2(x_r, y + row_h), IM_COL32(70, 70, 80, 255));
    }

    // ---- draw: vertical grid ----
    int grid = step;
    const int64_t t_first = std::max<int64_t>(0, (int64_t)std::floor((x_l - x_tick0) / tick_px));
    const int64_t t_last  = std::min<int64_t>(total_ticks, (int64_t)std::ceil((x_r - x_tick0) / tick_px));
    view_l = t_first;  view_r = t_last;
    view_hi = std::clamp(top_note - (int)std::floor((view_min.y + ROLL_RULER_H - row0_y) / row_h), bot_note, top_note);
    view_lo = std::clamp(top_note - (int)std::floor((view_max.y - row0_y) / row_h), bot_note, top_note);
    draw_grid_lines(dl, t_first, t_last, grid, tick_px, x_tick0, row0_y, row0_y + nrows * row_h);          // too dense: beats only

    // ---- draw: ghost notes (other channels, behind the selected one) ----
    // Kept cheap on purpose, since it can be hundreds of thousands of notes: tracks are sorted by start, so a binary search
    // finds the first note that can reach the view (notes longer than 32 bars that start before it are not shown); rows
    // outside the view are skipped; notes that touch on the same pitch are drawn as one bar; no rounded corners; and
    // there is a limit on the number of bars per frame.
    if (ghost && !drum) {
        const int64_t left_tick  = (int64_t)std::floor((x_l - x_tick0) / tick_px) - 32 * g_tsmap.bar_ticks_at(t_first);
        const int64_t right_tick = (int64_t)std::ceil((x_r - x_tick0) / tick_px);
        int budget = 6000;
        for (int c = 0; c < Synth::NUM_CHANNELS && budget > 0; ++c) {
            if (c == s.channel) continue;
            const std::vector<NoteEvent>& v = s.tracks[c].notes;
            if (v.empty()) continue;
            const ImU32 gfill = ImColor::HSV(c / 16.0f, 0.50f, 0.85f, 0.32f);
            float run0[128], run1[128];                                   // the bar being built on each pitch
            for (int k = 0; k < 128; ++k) run1[k] = -1.0e9f;
            auto flush = [&](int p) {
                if (run1[p] < -1.0e8f) return;
                const float y0 = row0_y + (127 - p) * RH;
                dl->AddRectFilled(ImVec2(run0[p], y0 + 1), ImVec2(run1[p], y0 + RH - 1), gfill);
                run1[p] = -1.0e9f;
                --budget;
            };
            size_t i = 0;
            if (!s.recording)                                             // while recording, a track may be out of order
                i = std::lower_bound(v.begin(), v.end(), left_tick,
                                     [](const NoteEvent& n, int64_t tk) { return n.start < tk; }) - v.begin();
            for (; i < v.size() && budget > 0; ++i) {
                const NoteEvent& n = v[i];
                if (n.start > right_tick && !s.recording) break;
                const float y0 = row0_y + (127 - n.note) * RH;
                if (y0 + RH < view_min.y || y0 > view_max.y) continue;
                const float x0 = x_tick0 + n.start * tick_px;
                const float x1 = x0 + std::max(2.0f, note_len(n) * tick_px);
                if (x1 < x_l || x0 > x_r) continue;
                if (run1[n.note] > -1.0e8f && x0 <= run1[n.note] + 1.0f) { run1[n.note] = std::max(run1[n.note], x1); continue; }
                flush(n.note);
                run0[n.note] = x0;  run1[n.note] = x1;
            }
            for (int p = 0; p < 128; ++p) flush(p);
        }
    }

    // ---- draw: notes (selected ones are brighter, with a white outline) ----
    const float hue = s.channel / 16.0f;                                  // same colour as the channel list
    ImFont* const name_font = ImGui::GetFont();
    const float   name_fs   = std::min(ImGui::GetFontSize(), RH - 3.0f);   // note names are a little smaller than the row
    float name_w[128];                                                    // width of each name, measured the first time it is needed
    for (float& w : name_w) w = -1.0f;
    for (int i = 0; i < (int)t.notes.size(); ++i) {
        const NoteEvent& n = t.notes[i];
        const float drum_shift = 0.2f;                       // pixels: positive = right, negative = left
        const float x0 = std::floor(x_tick0 + n.start * tick_px) + (drum ? 1.0f + drum_shift : 1.0f);
        if (x0 > x_r && !s.recording && drag_note < 0) break;             // sorted by start (not while recording or dragging)
        const float x1 = drum ? x0 + std::max(3.0f, cell * tick_px - 1.0f)
                      : std::max(x0 + 3.0f, std::floor(x_tick0 + (n.start + note_len(n)) * tick_px) + 1.0f);
        if (x1 < x_l || x0 > x_r) continue;
        const float y0 = row0_y + (top_note - n.note) * row_h;
        if (y0 + row_h < view_min.y || y0 > view_max.y) continue;
        ImU32 fill = ImColor::HSV(hue, 0.80f, 0.55f + 0.45f * n.velocity / 127.0f);
        ImU32 line = IM_COL32(0, 0, 0, 160);
        if (n.selected) {                                                 // selected: nearly white; just pasted: green
            fill = n.pasted ? ImColor::HSV(0.38f, 0.55f, 1.0f) : ImColor::HSV(hue, 0.4f, 1.0f);
            line = n.pasted ? IM_COL32(190, 255, 205, 255)     : IM_COL32(255, 255, 255, 255);
        }
        // Plain rectangles: a 1 px border (a filled rectangle, so no anti-aliased outline) and the fill inside it
        const float ya = y0 + 1.0f, yb = y0 + row_h - 1.0f;
        dl->AddRectFilled(ImVec2(x0, ya), ImVec2(x1, yb), line);
        dl->AddRectFilled(ImVec2(x0 + 1.0f, ya + 1.0f), ImVec2(x1 - 1.0f, yb - 1.0f), fill);
        const bool light = 0.299f * (float)(fill & 255) + 0.587f * (float)((fill >> 8) & 255) + 0.114f * (float)((fill >> 16) & 255) > 150.0f;   // dark marks on light fills, white on dark

        // Velocity: a 2 px line along the bottom inside the note; as long as the velocity is loud (127 = the whole width).
        // Notes too narrow for a line that means anything have none.
        const float inner_w = (x1 - 1.0f) - (x0 + 1.0f);
        if (inner_w >= 6.0f)
            dl->AddRectFilled(ImVec2(x0 + 1.0f, yb - 3.0f), ImVec2(x0 + 1.0f + inner_w * (float)n.velocity / 127.0f, yb - 1.0f),
                              light ? IM_COL32(15, 15, 20, 210) : IM_COL32(255, 255, 255, 210));

        // The note's name at the left edge, when it fits (and only on the piano roll: drum rows are named on the left).
        // A note that starts left of the view keeps its name at the left edge of what is visible.
        if (!drum) {
            const float tx = std::max(x0, x_l) + 3.0f;                 // the name sits at the note's top-left
            const char* nm = note_name(n.note);
            float& w = name_w[n.note];
            if (w < 0.0f) w = name_font->CalcTextSizeA(name_fs, FLT_MAX, 0.0f, nm).x;
            if (x1 - tx >= w + 4.0f) {
                dl->AddText(name_font, name_fs, ImVec2(tx, y0 + 2.0f),                   // top-left corner of the note (inside its border), whatever the row height
                            light ? IM_COL32(15, 15, 20, 235) : IM_COL32(255, 255, 255, 235), nm);
            }
        }
    }

    // ---- draw: the selection box ----
    if (marquee) {
        const float xa = x_tick0 + marq_t0 * tick_px, ya = row0_y + (top_note + 1.0f - marq_p0) * row_h;
        dl->AddRectFilled(ImVec2(xa, ya), mp, IM_COL32(120, 200, 255, 40));
        dl->AddRect(ImVec2(xa, ya), mp, IM_COL32(120, 200, 255, 220));
    }

    draw_marker_lines(dl, s, x_tick0, tick_px, x_l, x_r, row0_y, row0_y + nrows * row_h);
    draw_loop_band(dl, s, false, x_tick0, tick_px, x_l, x_r, row0_y, row0_y + nrows * row_h);

    // ---- draw: start position (blue) and playhead (red, and keep it in view) ----
    if (s.play_from > 0) {
        const float x = x_tick0 + s.play_from * tick_px;
        dl->AddLine(ImVec2(x, row0_y), ImVec2(x, row0_y + nrows * row_h), IM_COL32(90, 170, 255, 200), 1.0f);
    }
    if (running) {
        const float x = playhead_x(x_tick0, x_l, tick_px, cur_tick, ImGui::GetScrollX(), view_lane_w(key_w), key_w);
        dl->AddLine(ImVec2(x, view_min.y), ImVec2(x, view_max.y), IM_COL32(230, 70, 60, 255), 2.0f);
        follow_scroll(tick_px, key_w, cur_tick);
    }

    // ---- draw: fixed ruler on top ----
    dl->PushClipRect(ImVec2(x_l, view_min.y), ImVec2(view_max.x, view_min.y + ROLL_RULER_H), true);
    dl->AddRectFilled(ImVec2(x_l, view_min.y), ImVec2(view_max.x, view_min.y + ROLL_RULER_H), IM_COL32(30, 30, 36, 255));
    draw_loop_band(dl, s, true, x_tick0, tick_px, x_l, x_r, view_min.y, view_min.y + ROLL_RULER_H);
    draw_marker_flags(dl, s, x_tick0, tick_px, x_l, x_r, view_min.y);
    draw_bar_numbers(dl, t_first, t_last, tick_px, x_tick0, view_min.y);
    for (const TempoPoint& tp : g_tempo) {                                // tempo changes: orange tick and the new BPM
        const float x = std::floor(x_tick0 + tp.tick * tick_px);
        if (x < x_l - 60.0f || x > x_r) continue;
        char b[16];  std::snprintf(b, sizeof b, "%.4g", tp.bpm);
        dl->AddLine(ImVec2(x, view_min.y), ImVec2(x, view_min.y + ROLL_RULER_H), IM_COL32(255, 160, 60, 255), 2.0f);
        dl->AddText(ImVec2(x + tempo_label_dx(tp.tick), view_min.y + 2.0f), IM_COL32(255, 170, 70, 255), b);
    }
    {                                                                     // start position marker
        const float x = x_tick0 + s.play_from * tick_px, y = view_min.y + ROLL_RULER_H;
        dl->AddTriangleFilled(ImVec2(x - 5.0f, y - 10.0f), ImVec2(x + 5.0f, y - 10.0f), ImVec2(x, y - 1.0f), IM_COL32(90, 170, 255, 255));
    }
    dl->PopClipRect();

    // ---- draw: fixed keyboard on the left ----
    dl->PushClipRect(view_min, ImVec2(x_l, view_max.y), true);
    dl->AddRectFilled(view_min, ImVec2(x_l, view_max.y), IM_COL32(30, 30, 36, 255));

    // Which keys of THIS channel sound right now: notes the song plays and notes you hold. They light up in the channel's colour,
    // the same colour the piano at the bottom uses.
    bool lit[128] = {};
    for (int n = 0; n < 128; ++n) lit[n] = (g_playing[n].load(std::memory_order_relaxed) & (1u << s.channel)) != 0;
    for (const auto& kv : s.held)
        if (kv.second.channel == s.channel && kv.second.note >= 0 && kv.second.note < 128) lit[kv.second.note] = true;
    const float key_hue = (float)s.channel / 16.0f;

    for (int n = bot_note; n <= top_note; ++n) {
        const float y = row0_y + (top_note - n) * row_h;
        if (y + row_h < view_min.y || y > view_max.y) continue;
        if (drum) {                                                       // drum names, with the note number on the right
            dl->AddRectFilled(ImVec2(view_min.x, y), ImVec2(x_l, y + row_h),
                              lit[n] ? (ImU32)ImColor::HSV(key_hue, 0.60f, 0.95f) : (n & 1) ? IM_COL32(44, 44, 52, 255) : IM_COL32(52, 52, 60, 255));
            dl->AddLine(ImVec2(view_min.x, y + row_h), ImVec2(x_l, y + row_h), IM_COL32(90, 90, 100, 255));
            const float ty = y + (row_h - ImGui::GetTextLineHeight()) * 0.5f;
            const bool none = ki.any && !ki.avail[n];
            const char* lab = notenames::has_custom(n) ? notenames::name(n) : !ki.any ? drum_name(n) : none ? "-" : ki.label[n].c_str();
            char b[16];  std::snprintf(b, sizeof b, "%d", n);
            const float num_w = ImGui::CalcTextSize("127").x;                 // the note number has a column of its own: a long name is cut before it
            dl->PushClipRect(ImVec2(view_min.x, y), ImVec2(x_l - num_w - 12.0f, y + row_h), true);
            dl->AddText(ImVec2(view_min.x + 5.0f, ty), lit[n] ? IM_COL32(20, 20, 22, 255) : none ? IM_COL32(90, 90, 100, 255) : IM_COL32(225, 225, 232, 255), lab);
            dl->PopClipRect();
            dl->AddText(ImVec2(x_l - 6.0f - ImGui::CalcTextSize(b).x, ty), lit[n] ? IM_COL32(20, 20, 22, 255) : IM_COL32(130, 130, 145, 255), b);
            continue;
        }
        dl->AddRectFilled(ImVec2(view_min.x, y), ImVec2(x_l, y + row_h), lit[n] ? (ImU32)ImColor::HSV(key_hue, 0.60f, 0.95f) : IM_COL32(225, 225, 230, 255));
        if (is_black_key(n))
            dl->AddRectFilled(ImVec2(view_min.x, y), ImVec2(x_l - 16.0f, y + row_h), lit[n] ? (ImU32)ImColor::HSV(key_hue, 0.60f, 0.80f) : IM_COL32(20, 20, 22, 255));
        dl->AddLine(ImVec2(view_min.x, y + row_h), ImVec2(x_l, y + row_h), IM_COL32(90, 90, 100, 255));
        const int lm = g_prefs.roll_labels;                                  // 0 = only C, 1 = every note, 2 = white keys, 3 = black keys
        const bool blk = is_black_key(n);
        const bool want = lm == 0 ? n % 12 == 0 : lm == 1 ? true : lm == 2 ? !blk : blk;
        if (notenames::has_custom(n) || (want && (n % 12 == 0 || row_h >= ImGui::GetTextLineHeight() - 1.0f))) {   // rows too thin for text keep only the C
            const char* b = notenames::name(n);
            dl->AddText(ImVec2(view_min.x + 4.0f, y + (row_h - ImGui::GetTextLineHeight()) * 0.5f),
                        lit[n] || !blk ? IM_COL32(20, 20, 22, 255) : IM_COL32(225, 225, 232, 255), b);
        }
    }

    // right-click a key: give that note its own name (it shows everywhere the note is written)
    {
        static int  rn_note = -1;
        static char rn_buf[notenames::MAX_CUSTOM_LEN + 1] = "";
        static bool rn_open = false, rn_focus = false;
        if (hovered && mp.x < x_l && mp.y > view_min.y + ROLL_RULER_H) {
            const int kn = top_note - (int)std::floor((mp.y - row0_y) / row_h);
            if (kn >= bot_note && kn <= top_note) {
                ui_hint("Key: right-click = rename this note (your own name, shown everywhere the note is written)");
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                    rn_note = kn;
                    std::snprintf(rn_buf, sizeof rn_buf, "%s", notenames::has_custom(kn) ? notenames::name(kn) : "");
                    rn_open = true;  rn_focus = true;
                }
            }
        }
        if (rn_open) { ImGui::OpenPopup("##keyrename");  rn_open = false; }
        if (ImGui::BeginPopup("##keyrename")) {
            ImGui::Text("Note %d (%s)", rn_note, notenames::pitch(rn_note).c_str());
            if (rn_focus) { ImGui::SetKeyboardFocusHere();  rn_focus = false; }
            const bool enter = ImGui::InputTextWithHint("##rnname", notenames::pitch(rn_note).c_str(), rn_buf, sizeof rn_buf, ImGuiInputTextFlags_EnterReturnsTrue);
            const bool ok = ImGui::Button("Rename");
            bool reset = false;
            if (notenames::has_custom(rn_note)) { ImGui::SameLine();  reset = ImGui::Button("Reset"); }
            if (enter || ok || reset) {
                if (notenames::g_proj.empty() && !notenames::g_app.empty()) notenames::g_proj = notenames::g_app;   // the project starts from the default names
                notenames::set_custom(notenames::g_proj, rn_note, reset ? std::string() : std::string(rn_buf));
                ImGui::CloseCurrentPopup();
            }
            ImGui::TextDisabled("Saved in the project. Empty = the pitch.");
            ImGui::EndPopup();
        }
    }
    dl->PopClipRect();
    dl->AddRectFilled(view_min, ImVec2(x_l, view_min.y + ROLL_RULER_H), IM_COL32(30, 30, 36, 255));   // corner

    g_roll_scroll_x = ImGui::GetScrollX();
    last_sy = ImGui::GetScrollY();
    const float roll_vbar = ImGui::GetScrollMaxY() > 0.0f ? ImGui::GetStyle().ScrollbarSize : 0.0f;   // the lane keeps the same room
    ImGui::EndChild();
    if (show_strip) {
        if (g_strip_lane == STRIP_VEL) draw_velocity_lane(s, t, can_edit, key_w, tick_px, canvas_w, roll_vbar, hue);
        else                           draw_control_strip(s, t, can_edit && !s.recording, key_w, tick_px, canvas_w, roll_vbar, ctl_draw_step(step, tick_px));
    }
}

// ---------------------------------------------------------------- control tab

// The five lanes, in CtlType order: how each is drawn and what its numbers mean.
struct CtlLaneInfo { const char* name; int vmax; int center; ImU32 color; };    // center: the value with a guide line and the fill baseline (-1 = none)
static const CtlLaneInfo CTL_LANES[CTL_COUNT] = {
    { "Bend",    BEND_MAX, BEND_CENTER, IM_COL32(255, 170,  70, 255) },
    { "Mod",     127,      -1,          IM_COL32(110, 200, 255, 255) },
    { "Sustain", 127,      -1,          IM_COL32(190, 130, 255, 255) },
    { "Volume",  127,      -1,          IM_COL32(110, 230, 140, 255) },
    { "Pan",     127,      64,          IM_COL32(255, 120, 170, 255) },
};

// The Tempo lane: the song's tempo as a sixth lane of the Control tab (one for the whole song, not per channel). A lane value is
// (BPM - BPM_MIN) * 2, so 0..780 covers 10..400 BPM in half-BPM steps; the exact numbers are in the "Tempo points" list under the graph.
constexpr int LANE_TEMPO = CTL_COUNT;
constexpr int TEMPO_VMAX = (int)((BPM_MAX - BPM_MIN) * 2.0);
static const CtlLaneInfo TEMPO_LANE = { "Tempo", TEMPO_VMAX, -1, IM_COL32(255, 160, 60, 255) };
// The Velocity lane: not controller data but the velocity of every note of the channel (one bar per note, like the strip under the roll).
constexpr int LANE_VEL = CTL_COUNT + 1;
static const CtlLaneInfo VEL_LANE = { "Velocity", 127, -1, IM_COL32(255, 205, 90, 255) };
static const CtlLaneInfo& lane_info(int l) { return l == LANE_TEMPO ? TEMPO_LANE : l == LANE_VEL ? VEL_LANE : CTL_LANES[l]; }
static int tempo_to_val(double bpm) { return std::clamp((int)std::lround((bpm - BPM_MIN) * 2.0), 0, TEMPO_VMAX); }
static std::vector<CtlEvent> tempo_to_lane(const std::vector<TempoPoint>& pts) {
    std::vector<CtlEvent> l;
    l.reserve(pts.size());
    for (const TempoPoint& p : pts) l.push_back(CtlEvent{ p.tick, tempo_to_val(p.bpm) });
    return l;
}
// A lane back to a tempo map: a point at tick 0 always exists (the start tempo of `old` when the lane has none), neighbours with the same
// value merge, and a point that did not change keeps its exact BPM (a tempo imported as 144.7 is not rounded by editing elsewhere).
static std::vector<TempoPoint> lane_to_tempo(const std::vector<CtlEvent>& lane, const std::vector<TempoPoint>& old) {
    std::vector<CtlEvent> l = lane;
    if (l.empty() || l.front().tick > 0) l.insert(l.begin(), CtlEvent{ 0, old.empty() ? tempo_to_val(120.0) : tempo_to_val(old[0].bpm) });
    std::vector<TempoPoint> out;
    int prev = -1;
    for (const CtlEvent& e : l) {
        if (!out.empty() && e.value == prev) continue;
        double bpm = BPM_MIN + e.value * 0.5;
        for (const TempoPoint& o : old) if (o.tick == e.tick && tempo_to_val(o.bpm) == e.value) { bpm = o.bpm; break; }
        out.push_back(TempoPoint{ std::max<int64_t>(0, e.tick), bpm });
        prev = e.value;
    }
    out[0].tick = 0;
    return out;
}

// A lane value in the units the player knows: bend in semitones of the channel's range, the rest in percent.
// A channel volume (0..1, the knob position; the sound follows its square) as dB: 0 = full, "-inf" = silent.
static void vol_db_text(float vol01, char* b, size_t n, int decimals) {
    if (vol01 <= 0.0005f) { std::snprintf(b, n, "-inf"); return; }
    float db = 40.0f * std::log10(vol01);
    if (std::fabs(db) < (decimals ? 0.05f : 0.5f)) db = 0.0f;                  // no "-0"
    std::snprintf(b, n, "%.*f", decimals, db);
}

static void ctl_format(int type, int v, int bend_range, char* b, size_t n, bool axis = false) {   // axis: shorter, for the scale on the left
    switch (type) {
        case CTL_BEND: {
            const float f = v >= BEND_CENTER ? (float)(v - BEND_CENTER) / (float)(BEND_MAX - BEND_CENTER) : (float)(v - BEND_CENTER) / (float)BEND_CENTER;
            if (axis) { const float st = f * (float)bend_range; if (std::fabs(st) < 0.005f) std::snprintf(b, n, "0"); else std::snprintf(b, n, "%+g st", std::round(st * 100.0f) / 100.0f); }
            else std::snprintf(b, n, "%+.2f st", f * (float)bend_range);
            break;
        }
        case CTL_SUSTAIN: std::snprintf(b, n, "%s", v >= 64 ? "On" : "Off"); break;
        case LANE_VEL: std::snprintf(b, n, "%d", v); break;
        case LANE_TEMPO:
            if (axis) std::snprintf(b, n, "%.0f", BPM_MIN + v * 0.5);
            else      std::snprintf(b, n, "%.1f BPM", BPM_MIN + v * 0.5);
            break;
        case CTL_PAN:
            if (v == 64) std::snprintf(b, n, "C");
            else std::snprintf(b, n, "%c%d", v < 64 ? 'L' : 'R', v < 64 ? (64 - v) * 100 / 64 : (v - 64) * 100 / 63);
            break;
        case CTL_VOLUME: vol_db_text((float)std::clamp(v, 0, 127) / 127.0f, b, n, axis ? 0 : 1); break;      // dB, like the knob and the master
        default: std::snprintf(b, n, "%d%%", (int)std::lround(v * 100.0f / 127.0f)); break;
    }
}

// What a lane holds before its first event: the channel's own setting.
static int ctl_initial(const Synth& s, int c, int type) {
    const Synth::ChannelCfg& k = s.ch[c];
    switch (type) {
        case CTL_BEND:    return BEND_CENTER;
        case LANE_TEMPO:  return tempo_to_val(g_tempo[0].bpm);
        case LANE_VEL:    return 0;
        case CTL_MOD:     return (int)std::lround(k.mod * 127.0f);
        case CTL_SUSTAIN: return k.sustain ? 127 : 0;
        case CTL_VOLUME:  return vol_to_value(k.volume);
        default:          return pan_to_value(k.pan);
    }
}

// The fixed column on the left of the strip: one row per lane (Velocity, Bend, Mod, Sustain, Volume, Pan), the lane on show lit, a dot on the
// controller lanes that have data on this channel. A click on a name picks the lane (it shows from the next frame).
static void strip_labels(ImDrawList* dl, ImVec2 view_min, ImVec2 view_max, float x_l, bool in_label, const Track& t) {
    const float row_h = (view_max.y - view_min.y - 4.0f) / (float)STRIP_ROWS;
    const ImVec2 mp = ImGui::GetMousePos();
    const int row = in_label ? (int)std::floor((mp.y - view_min.y - 2.0f) / row_h) : -1;
    if (row >= 0 && row < STRIP_ROWS) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ui_hint("Strip under the roll: click a name to pick the lane (Velocity, or a controller lane: the same data as the Control tab)");
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) g_strip_lane = row == 0 ? STRIP_VEL : row - 1;
    }
    dl->PushClipRect(view_min, ImVec2(x_l, view_max.y), true);
    dl->AddRectFilled(view_min, ImVec2(x_l, view_max.y), IM_COL32(30, 30, 36, 255));
    for (int r = 0; r < STRIP_ROWS; ++r) {
        const int ln = r == 0 ? STRIP_VEL : r - 1;
        const char* name = ln == STRIP_VEL ? "Velocity" : lane_info(ln).name;
        const ImU32 col  = ln == STRIP_VEL ? IM_COL32(120, 190, 255, 255) : lane_info(ln).color;
        const float y0 = view_min.y + 2.0f + r * row_h;
        const bool on = ln == g_strip_lane, hot = r == row;
        if (on) dl->AddRectFilled(ImVec2(view_min.x + 1.0f, y0), ImVec2(x_l - 1.0f, y0 + row_h), (col & 0x00FFFFFF) | (50u << 24));
        else if (hot) dl->AddRectFilled(ImVec2(view_min.x + 1.0f, y0), ImVec2(x_l - 1.0f, y0 + row_h), IM_COL32(255, 255, 255, 18));
        dl->AddText(ImVec2(view_min.x + 5.0f, y0 + (row_h - ImGui::GetTextLineHeight()) * 0.5f), on ? col : IM_COL32(150, 150, 165, 255), name);
        if (ln != STRIP_VEL && (ln == CTL_COUNT ? g_tempo.size() > 1 : !t.ctl[ln].empty()))
            dl->AddCircleFilled(ImVec2(x_l - 6.0f, y0 + row_h * 0.5f), 2.0f, col);
    }
    dl->PopClipRect();
}

// ---------------------------------------------------------------- control lanes of the strip (under the piano roll)
// A mini Control tab under the roll, in the strip next to Velocity: one lane of the selected channel (the same data as the Control tab), pencil only.
// The lane names in the left column pick the lane. Left-drag draws (it replaces what the mouse passes over; on Sustain it draws an On bar),
// right-drag erases. It scrolls and zooms with the roll, and its edits go to the Control tab's undo (Ctrl+Z while the mouse is over the strip).
// canvas_w, vbar and key_w are the roll's, as for the velocity lane; cstep is the grid the drawn points sit on.
static void draw_control_strip(Synth& s, Track& t, bool can_edit, float key_w, float tick_px, float canvas_w, float vbar, int cstep) {
    const int   lane = g_strip_lane;                        // the lane on show (a controller lane here); a click on a name changes it for the next frame
    static int  drag = 0;                                   // 0 = none, 1 = draw, 2 = erase
    static int  drag_lane = 0, drag_ch = 0;                 // ... on this lane of this channel
    static std::vector<CtlEvent> orig;                      // the lane when the drag began (each frame is built from it)
    static std::map<int64_t, int> drawn;                    // draw: what the mouse has written so far
    static int64_t anchor = 0, last_t = 0, sweep_lo = 0, sweep_hi = 0;
    static int  last_v = 0;
    static bool pushed = false;                             // this drag has already saved its undo step
    const ImGuiIO& io = ImGui::GetIO();
    if (!can_edit || !(ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Right)) ||
        drag_lane != lane || drag_ch != s.channel) drag = 0;

    ImGui::SetNextWindowScroll(ImVec2(g_roll_scroll_x, -1.0f));            // the same scroll as the roll, this very frame
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool ok = ImGui::BeginChild("##ctlstrip", ImVec2(0, VEL_LANE_H), ImGuiChildFlags_Borders,
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleVar();
    if (!ok) { ImGui::EndChild();  g_strip_hover = false;  g_strip_drag = false;  return; }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float  lane_h = ImGui::GetContentRegionAvail().y;
    ImGui::InvisibleButton("##ctlstripcanvas", ImVec2(canvas_w + vbar, lane_h));
    const bool hovered = ImGui::IsItemHovered();

    const ImVec2 view_min(origin.x + ImGui::GetScrollX(), origin.y);
    const ImVec2 view_max(view_min.x + ImGui::GetWindowWidth(), view_min.y + lane_h);
    const float x_tick0 = origin.x + key_w;
    const float x_l = view_min.x + key_w;
    const float yt = view_min.y + 6.0f, yb = view_max.y - 5.0f;           // top (max) and bottom (0) of the graph
    const ImVec2 mp = ImGui::GetMousePos();
    const int64_t m_tick = (int64_t)std::floor((mp.x - x_tick0) / tick_px);
    const bool in_plot  = hovered && mp.x > x_l;
    const bool in_label = hovered && mp.x <= x_l;
    const bool is_tempo = lane == CTL_COUNT;                              // the tempo map, shown as a lane (same as the Control tab's Tempo lane)
    const CtlLaneInfo& info = lane_info(lane);
    static std::vector<CtlEvent> tempo_L;
    if (is_tempo) tempo_L = tempo_to_lane(g_tempo);
    std::vector<CtlEvent>& lane_data = is_tempo ? tempo_L : t.ctl[lane];
    auto val_y = [&](int v) { return yb - (yb - yt) * (float)v / (float)info.vmax; };
    int m_val = std::clamp((int)std::lround((yb - mp.y) / (yb - yt) * (float)info.vmax), 0, info.vmax);   // what drawing here would write
    if (info.center >= 0 && !io.KeyAlt && std::abs(m_val - info.center) <= info.vmax / 50) m_val = info.center;
    if (in_plot) ui_hint(lane == CTL_SUSTAIN
        ? "Control strip, Sustain: drag to draw an On bar | right-drag removes it | click a lane name on the left to switch"
        : "Control strip: drag to draw | right-drag erases | Alt = no snap to centre | click a lane name on the left to switch | Ctrl+Z undoes it while the mouse is here");

    // ---- editing ----
    auto commit = [&](std::vector<CtlEvent>&& nl) {                       // store a new lane; the first real change saves the undo step
        std::vector<CtlEvent>& L = lane_data;
        if (nl.size() == L.size() && std::equal(nl.begin(), nl.end(), L.begin(), [](const CtlEvent& a, const CtlEvent& b) { return a.tick == b.tick && a.value == b.value; })) return;
        if (!pushed) { if (is_tempo) s.push_tempo_undo(); else s.push_ctl_undo(s.channel);  pushed = true; }
        L = std::move(nl);
        if (is_tempo) { s.tempo_apply(lane_to_tempo(L, g_tempo));  L = tempo_to_lane(g_tempo); }   // the lane is the tempo map: write it back
    };
    const int64_t tol = (int64_t)std::ceil(6.0f / tick_px);               // erasing reaches a few pixels either side of the mouse
    if (can_edit) {
        if (in_plot && drag == 0) {
            const bool lc = ImGui::IsMouseClicked(ImGuiMouseButton_Left), rc = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
            if (lc || rc) {
                drag_lane = lane;  drag_ch = s.channel;  pushed = false;  orig = lane_data;
                const int64_t tk = std::max<int64_t>(0, snap_round(m_tick, cstep));
                if (rc) { drag = 2;  anchor = last_t = std::max<int64_t>(0, m_tick);  sweep_lo = sweep_hi = anchor; }
                else if (lane == CTL_SUSTAIN) { drag = 1;  anchor = last_t = tk; }
                else { drag = 1;  anchor = last_t = tk;  drawn.clear();  drawn[tk] = m_val;  last_v = m_val;  sweep_lo = sweep_hi = tk; }
            }
        }
        if (drag == 1) {
            const int64_t tk = std::max<int64_t>(0, snap_round(m_tick, cstep));
            if (lane == CTL_SUSTAIN) {
                std::vector<CtlEvent> nl = orig;
                const int64_t a = std::min(anchor, tk), b = std::max(anchor, tk);
                ctl_set_state(nl, a, b > a ? b : a + cstep, 127, 0);
                commit(std::move(nl));
            } else {
                if (tk != last_t) {                                        // fill the ticks the mouse skipped, on a straight line
                    const int dir = tk > last_t ? 1 : -1;
                    const int64_t n = std::llabs(tk - last_t) / cstep;
                    for (int64_t i = 1; i <= n; ++i)
                        drawn[last_t + dir * i * cstep] = (int)std::lround(last_v + (double)(m_val - last_v) * (double)i / (double)n);
                    last_t = tk;
                }
                drawn[tk] = m_val;
                last_v = m_val;
                sweep_lo = std::min(sweep_lo, drawn.begin()->first);
                sweep_hi = std::max(sweep_hi, drawn.rbegin()->first);
                commit(ctl_replace_range(orig, sweep_lo, sweep_hi, drawn));
            }
        } else if (drag == 2) {
            const int64_t mt = std::max<int64_t>(0, m_tick);
            sweep_lo = std::min(sweep_lo, mt);  sweep_hi = std::max(sweep_hi, mt);
            std::vector<CtlEvent> nl = orig;
            if (lane == CTL_SUSTAIN) ctl_set_state(nl, sweep_lo, sweep_hi > sweep_lo ? sweep_hi : sweep_lo + cstep, 0, 0);
            else ctl_erase_range(nl, sweep_lo - tol, sweep_hi + tol);
            commit(std::move(nl));
        }
    } else drag = 0;
    g_strip_hover = hovered;
    g_strip_drag  = drag != 0;

    // ---- draw: background, grid ----
    const std::vector<CtlEvent>& L = lane_data;
    dl->PushClipRect(view_min, view_max, true);
    dl->AddRectFilled(view_min, view_max, IM_COL32(24, 24, 28, 255));
    const int64_t t_first = std::max<int64_t>(0, (int64_t)std::floor((x_l - x_tick0) / tick_px));
    const int64_t t_last  = (int64_t)std::ceil((view_max.x - x_tick0) / tick_px);
    draw_beat_lines(dl, t_first, t_last, tick_px, x_tick0, view_min.y, view_max.y);
    for (int q = 0; q <= 4; ++q) {
        const float y = std::floor(val_y(info.vmax * q / 4));
        dl->AddLine(ImVec2(x_l, y), ImVec2(view_max.x, y), IM_COL32(255, 255, 255, q == 0 || q == 4 ? 34 : 18));
    }
    if (info.center >= 0) { const float y = std::floor(val_y(info.center)); dl->AddLine(ImVec2(x_l, y), ImVec2(view_max.x, y), IM_COL32(100, 100, 115, 255)); }

    // ---- draw: the lane ----
    dl->PushClipRect(ImVec2(x_l, view_min.y), view_max, true);
    const ImU32 col = info.color;
    const ImU32 col_fill = (col & 0x00FFFFFF) | (60u << 24);
    const ImU32 col_dim  = (col & 0x00FFFFFF) | (110u << 24);
    const int   init = ctl_initial(s, s.channel, lane);
    size_t i = (size_t)(std::upper_bound(L.begin(), L.end(), t_first, [](int64_t tk, const CtlEvent& e) { return tk < e.tick; }) - L.begin());   // first event after the left edge
    const int at_left = ctl_value_at(L, t_first, init);
    if (lane == CTL_SUSTAIN) {
        bool on = at_left >= 64;
        float x_on = x_l;
        for (; i < L.size(); ++i) {
            const float x = x_tick0 + L[i].tick * tick_px;
            if (x > view_max.x) break;
            const bool v = L[i].value >= 64;
            if (!on && v) { x_on = x;  on = true; }
            else if (on && !v) {
                dl->AddRectFilled(ImVec2(x_on, yt), ImVec2(x, yb), col_fill);
                dl->AddRect(ImVec2(x_on, yt), ImVec2(x, yb), col, 3.0f);
                on = false;
            }
        }
        if (on) { dl->AddRectFilled(ImVec2(x_on, yt), ImVec2(view_max.x, yb), col_fill);  dl->AddRect(ImVec2(x_on, yt), ImVec2(view_max.x + 4.0f, yb), col, 3.0f); }
    } else {
        const float base = val_y(info.center >= 0 ? info.center : 0);
        float px = x_l, py = val_y(at_left);
        bool open = L.empty() || L.front().tick > t_first;                 // before the first point the channel's own setting holds
        auto seg = [&](float x1) {                                         // a horizontal piece from px to x1 at py, with its fill
            const float a = std::max(px, x_l), b = std::min(x1, view_max.x);
            if (b > a) {
                dl->AddRectFilled(ImVec2(a, std::min(py, base)), ImVec2(b, std::max(py, base)), col_fill);
                dl->AddLine(ImVec2(a, py), ImVec2(b, py), open ? col_dim : col, 2.0f);
            }
        };
        for (size_t k = i; k < L.size(); ++k) {
            const float x = x_tick0 + L[k].tick * tick_px, y = val_y(L[k].value);
            if (x > view_max.x + 40.0f) break;
            seg(x);
            dl->AddLine(ImVec2(x, py), ImVec2(x, y), col, 2.0f);
            px = x;  py = y;  open = false;
        }
        seg(view_max.x);
        for (size_t k = i; k < L.size(); ++k) {                            // the points
            const float x = x_tick0 + L[k].tick * tick_px;
            if (x > view_max.x + 6.0f) break;
            dl->AddCircleFilled(ImVec2(x, val_y(L[k].value)), 2.5f, col);
        }
        if (can_edit && in_plot && drag == 0) {                            // a ghost of what a click would write
            const float gx = x_tick0 + std::max<int64_t>(0, snap_round(m_tick, cstep)) * tick_px;
            dl->AddCircle(ImVec2(gx, val_y(m_val)), 4.0f, IM_COL32(255, 255, 255, 150), 0, 1.5f);
        }
    }
    dl->PopClipRect();
    dl->PopClipRect();

    strip_labels(dl, view_min, view_max, x_l, in_label, t);                // the lane names on the left

    if (can_edit && in_plot && drag == 0) {                                // tooltip: where, and what is there
        char vb[24], bb[64];
        const int shown = lane == CTL_SUSTAIN ? ctl_value_at(L, m_tick, init) : m_val;
        ctl_format(lane, shown, s.cur().bend_range, vb, sizeof vb);
        const int64_t tk = std::max<int64_t>(0, m_tick);
        std::snprintf(bb, sizeof bb, "%s  bar %s", vb, ts_pos_name(tk).c_str());
        ImGui::SetTooltip("%s", bb);
    } else if (drag == 1 && lane != CTL_SUSTAIN) {
        char vb[24];
        ctl_format(lane, m_val, s.cur().bend_range, vb, sizeof vb);
        ImGui::SetTooltip("%s", vb);
    }
    ImGui::EndChild();
}

// The Control tab: one lane of the selected channel as a graph. It shares zoom, scroll and playhead with the piano roll,
// and has its own undo (Ctrl+Z here undoes controller edits only; in the piano roll it undoes notes only).
// Containers that never scroll sideways (the tab bodies, the main area, the master box ...). ImGui scrolls any hovered window that is even a pixel
// wider than itself when Shift+wheel is used, which slid the whole interface (the custom title bar's buttons reach the window edge). Setting the
// scroll before the window begins keeps it at 0 in the same frame; the roll and the Control canvas have their own horizontal scrolling.
static bool begin_fixed_child(const char* id, const ImVec2& size, ImGuiChildFlags cflags = 0, ImGuiWindowFlags wflags = 0) {
    ImGui::SetNextWindowScroll(ImVec2(0.0f, -1.0f));
    return ImGui::BeginChild(id, size, cflags, wflags);
}

// ---- Mixer tab ----
static const char* const FADER_DB_LABELS[5] = { "0", "-6", "-12", "-20", "-40" };   // for the five ticks of the faders (0, -6, -12, -20, -40 dB)

// A vertical fader with a slot, tick lines and a two-bar level meter on its right. p = top-left, w x h = the whole thing. *v01 is 0 (bottom) .. 1 (top).
// Drag the handle (it keeps the spot you grabbed it at) or click the slot to jump there; wheel = small steps (Shift = finer); double-click = def01.
// ticks are positions (0..1) of the marks. Returns true when *v01 changed. Moves the cursor (it ends up inside the fader).
static bool mixer_fader(const char* id, ImVec2 p, float w, float h, float* v01, float def01, const float* ticks, int nticks, float lv, float rv, const char* const* tick_labels = nullptr) {
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiStorage* st = ImGui::GetStateStorage();
    const float handle_h = 12.0f, half = handle_h * 0.5f;
    const float reg_w = std::max(16.0f, w - BARS_W - 8.0f);                       // the fader part; the meter takes the rest
    const float top = p.y + half, usable = std::max(1.0f, h - handle_h);
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton(id, ImVec2(reg_w, h));
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);                                  // the wheel moves the fader, it must not scroll the tab
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const ImGuiID uid = ImGui::GetID(id), k_off = uid + 1, k_skip = uid + 2;       // per-fader memory: where on the handle it was grabbed, "ignore the drag until release"

    float v = *v01;
    const float before = v;
    if (ImGui::IsItemActivated()) {
        float off = io.MousePos.y - (top + (1.0f - v) * usable);
        if (std::fabs(off) > half) off = 0.0f;                                     // clicked on the slot: the handle jumps to the mouse
        st->SetFloat(k_off, off);
    }
    if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { v = def01; st->SetInt(k_skip, 1); }
    if (st->GetInt(k_skip, 0) && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) st->SetInt(k_skip, 0);
    if (act && !st->GetInt(k_skip, 0))
        v = std::clamp(1.0f - (io.MousePos.y - st->GetFloat(k_off, 0.0f) - top) / usable, 0.0f, 1.0f);
    if (hov && io.MouseWheel != 0.0f)
        v = std::clamp(v + (io.MouseWheel > 0 ? 1.0f : -1.0f) * (io.KeyShift ? 0.005f : 0.03f), 0.0f, 1.0f);
    *v01 = v;

    const float cx = std::floor(p.x + reg_w * 0.5f);
    dl->AddRectFilled(ImVec2(cx - 2.0f, top), ImVec2(cx + 2.0f, top + usable), IM_COL32(12, 12, 15, 255), 2.0f);
    for (int i = 0; i < nticks; ++i) {
        const float y = std::floor(top + (1.0f - ticks[i]) * usable) + 0.5f;
        if (tick_labels) {                                                         // a small dB number left of the slot, a tick line on the right
            ImFont* fnt = ImGui::GetFont();
            const float fs = std::max(9.0f, ImGui::GetFontSize() * 0.72f);
            const ImVec2 ts = fnt->CalcTextSizeA(fs, FLT_MAX, 0.0f, tick_labels[i]);
            dl->AddText(fnt, fs, ImVec2(std::floor(cx - 6.0f - ts.x), std::floor(y - ts.y * 0.5f)), IM_COL32(150, 150, 165, 200), tick_labels[i]);
        } else {
            dl->AddLine(ImVec2(p.x + 1.0f, y), ImVec2(cx - 5.0f, y), IM_COL32(150, 150, 160, 110));
        }
        dl->AddLine(ImVec2(cx + 5.0f, y), ImVec2(p.x + reg_w - 1.0f, y), IM_COL32(150, 150, 160, 110));
    }
    const float hy = std::floor(top + (1.0f - v) * usable);
    const float hw = std::min(reg_w - 2.0f, 26.0f);
    dl->AddRectFilled(ImVec2(cx - hw * 0.5f, hy - half), ImVec2(cx + hw * 0.5f, hy + half),
                      (hov || act) ? IM_COL32(215, 215, 222, 255) : IM_COL32(172, 172, 180, 255), 3.0f);
    dl->AddRectFilled(ImVec2(cx - hw * 0.5f + 3.0f, hy), ImVec2(cx + hw * 0.5f - 3.0f, hy + 1.0f), IM_COL32(30, 30, 36, 255));

    draw_level_bars(ImVec2(p.x + reg_w + 8.0f, p.y), lv, rv, h);
    return v != before;
}

// A thin send bar: a label ("Rev 35") on a bar that fills with the amount (0..1). Drag or click = set, wheel = 5 % (Shift 1 %), double-click = 0.
// p = top-left, w x h = the bar. Returns true when *v changed. It does not move the layout cursor beyond the bar.
// The Effects tab's equalizer edits the master (-1) or one channel's own equalizer (0..15). The EQ bar on a Mixer strip picks the channel and asks for the tab.
static int  g_eq_target = -1;
static bool g_goto_effects = false;

static bool send_bar(const char* id, ImVec2 p, float w, float h, float* v, const char* name, ImU32 col, bool enabled) {
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton(id, ImVec2(w, h));
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);                                  // the wheel changes the amount, it must not scroll the window under it
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const float before = *v;
    if (act) *v = std::round(std::clamp((io.MousePos.x - p.x) / w, 0.0f, 1.0f) * 100.0f) / 100.0f;
    if (hov && ImGui::IsMouseDoubleClicked(0)) *v = 0.0f;
    if (hov && io.MouseWheel != 0.0f) { *v = std::clamp(std::round((*v + (io.KeyShift ? 0.01f : 0.05f) * (io.MouseWheel > 0 ? 1.0f : -1.0f)) * 100.0f) / 100.0f, 0.0f, 1.0f); io.MouseWheel = 0.0f; }
    const float a = enabled ? 1.0f : 0.45f;
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(0, 0, 0, 90), 3.0f);
    if (*v > 0.0f) dl->AddRectFilled(p, ImVec2(p.x + std::max(3.0f, w * *v), p.y + h), (col & 0x00FFFFFFu) | ((ImU32)(190 * a) << 24), 3.0f);
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), hov || act ? IM_COL32(255, 255, 255, 120) : IM_COL32(255, 255, 255, 40), 3.0f);
    char txt[24];
    if (*v > 0.0f) std::snprintf(txt, sizeof txt, "%s %d", name, (int)std::lround(*v * 100.0f)); else std::snprintf(txt, sizeof txt, "%s", name);
    const ImVec2 ts = ImGui::CalcTextSize(txt);
    dl->PushClipRect(p, ImVec2(p.x + w, p.y + h), true);
    dl->AddText(ImVec2(std::floor(p.x + (w - ts.x) * 0.5f), std::floor(p.y + (h - ts.y) * 0.5f)), *v > 0.0f ? IM_COL32(255, 255, 255, (int)(255 * a)) : IM_COL32(170, 175, 190, (int)(255 * a)), txt);
    dl->PopClipRect();
    return *v != before;
}

// A thin bar for a whole number between lo and hi (like send_bar): the label and value on a bar that fills with the position.
// Drag or click = set, wheel = 1 step, double-click = def. Returns true when *v changed.
static bool step_bar(const char* id, ImVec2 p, float w, float h, int* v, int lo, int hi, int def, const char* name, ImU32 col) {
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton(id, ImVec2(w, h));
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);                                  // the wheel changes the value, it must not scroll the window under it
    const bool hov = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled), act = ImGui::IsItemActive();
    const int before = *v;
    if (act) *v = lo + (int)std::lround(std::clamp((io.MousePos.x - p.x) / w, 0.0f, 1.0f) * (float)(hi - lo));
    if (hov && ImGui::IsMouseDoubleClicked(0)) *v = def;
    if (hov && io.MouseWheel != 0.0f) { *v = std::clamp(*v + (io.MouseWheel > 0 ? 1 : -1), lo, hi); io.MouseWheel = 0.0f; }
    const float a = ImGui::GetStyle().Alpha;                                      // BeginDisabled dims it
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(0, 0, 0, 90), 3.0f);
    dl->AddRectFilled(p, ImVec2(p.x + std::max(3.0f, w * (float)(*v - lo) / (float)(hi - lo)), p.y + h), (col & 0x00FFFFFFu) | ((ImU32)(170 * a) << 24), 3.0f);
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), hov || act ? IM_COL32(255, 255, 255, (int)(120 * a)) : IM_COL32(255, 255, 255, (int)(40 * a)), 3.0f);
    char txt[24];  std::snprintf(txt, sizeof txt, "%s %d", name, *v);
    const ImVec2 ts = ImGui::CalcTextSize(txt);
    dl->PushClipRect(p, ImVec2(p.x + w, p.y + h), true);
    dl->AddText(ImVec2(std::floor(p.x + (w - ts.x) * 0.5f), std::floor(p.y + (h - ts.y) * 0.5f)), IM_COL32(255, 255, 255, (int)(255 * a)), txt);
    dl->PopClipRect();
    return *v != before;
}

// The master strip (left) and 16 channel strips side by side (they scroll sideways when the window is narrow).
// Every channel strip: header (click = select the channel), instrument, pan knob, Rev / Cho sends, [the channel's settings: velocity, transpose, tune,
// expression, Sustain and Mono, the bend / mod pad and the bend range bar], fader + meter, dB, Mute / Solo. "Hide knobs" folds the knob rows away (narrower strips).
static void draw_mixer_tab(Synth& s) {
    const ImGuiStyle& gs = ImGui::GetStyle();
    const float fh = ImGui::GetFrameHeight(), lh = ImGui::GetTextLineHeight();
    const bool  kn = s.show_mix;

    ImGui::AlignTextToFramePadding();
    if (IconButton("cs", kn ? IC_HIDE_SETTINGS : IC_SHOW_SETTINGS, kn ? "Hide knobs" : "Show knobs")) s.show_mix = !s.show_mix;
    if (icon_available(kn ? IC_HIDE_SETTINGS : IC_SHOW_SETTINGS) && ImGui::IsItemHovered()) ImGui::SetTooltip(kn ? "Hide knobs" : "Show knobs");
    if (ImGui::IsItemHovered()) ui_hint("Every strip has its own knobs: velocity, transpose, tune, bend range, expression, bend / mod pad, Sustain and Mono");
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s selected: click a strip's number to select another.", ch_text(s, s.channel).c_str());
    ImGui::SameLine(0.0f, 20.0f);
    solos_off_button(s);

    const float master_w = std::max(88.0f, ImGui::CalcTextSize("Limit -00.0 dB").x + 14.0f);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float chans_w = std::max(100.0f, avail.x - master_w - gs.ItemSpacing.x);
    const int   N = Synth::NUM_CHANNELS;
    const float strip_w = std::clamp(std::floor(chans_w / N), 84.0f, 96.0f);                    // the same width with the knobs shown or hidden (a strip holds two columns of knobs)
    const bool  need_scroll = strip_w * N > chans_w + 0.5f;
    const float sb_h = need_scroll ? gs.ScrollbarSize : 0.0f;
    const float vh = std::max(120.0f, avail.y - gs.ItemSpacing.y);                               // the two viewports (master, channels) fill the tab; the tab itself never scrolls
    const float H = std::max(150.0f, vh - sb_h - 3.0f);                                          // height of one strip

    const float pad = 3.0f, gap = 4.0f;
    const float hdr_h = fh, name_h = lh + 2.0f, db_h = lh + 2.0f, ms_h = fh;
    const float knob_d = std::clamp(strip_w - 22.0f, 24.0f, 38.0f), pan_h = knob_d + 2.0f;
    const float kd = std::min(std::floor(34.0f * g_prefs.knob_scale / 100.0f), std::floor(strip_w * 0.5f) - 2.0f), kcell_h = kd + lh + 3.0f;                                           // a small knob and its label
    const float pad_sz = std::min(strip_w - 2.0f * pad, 76.0f), pad_row_h = pad_sz + lh + 3.0f + 3.0f;   // the bend / mod pad: a square row of its own
    const float lock_h = lh + 4.0f + 2.0f;                                                       // the bend lock button under the pad
    static bool bend_lock[16] = {};                                                              // per channel: the bend stays where it was left
    const float knobs_h = kn ? 2.0f * (kcell_h + 3.0f) + (fh + 3.0f) + 4.0f + pad_row_h + lock_h + (lh + 4.0f) + gap : 0.0f;   // 2 rows of knobs, a row of Sustain / Mono, the pad, then the bend range bar
    const float send_h = lh + 4.0f, sends_h = 3.0f * send_h + 4.0f;                              // the reverb and chorus send bars and the EQ bar
    const float fixed_h = 2.0f * pad + hdr_h + name_h + pan_h + sends_h + db_h + ms_h + 6.0f * gap + (kn ? knobs_h + gap : 0.0f);   // everything but the fader, margins included
    const float fader_h = std::max(80.0f, H - fixed_h);
    const float SH = fixed_h + fader_h;                                                        // the strip's real height (H, or more in a very short window)
    const float fixed_h0 = fixed_h - (kn ? knobs_h + gap : 0.0f);                              // what a strip needs with its settings hidden
    const float SHm = fixed_h0 + std::max(80.0f, H - fixed_h0);                                // the master strip's height: the same whether the settings are shown or not
    // a window too short for a strip scrolls the channels viewport up and down (its sideways scrollbar stays at the bottom of the viewport)
    const float fader_pos[] = { 1.0f, std::pow(10.0f, -6.0f / 40.0f), 0.5f, std::pow(10.0f, -20.0f / 40.0f), 0.1f };   // 0, -6, -12, -20, -40 dB (volume is 40 * log10)
    const float master_pos[] = { (0.0f - Synth::MASTER_DB_MIN) / (Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN),
                                 (-6.0f - Synth::MASTER_DB_MIN) / (Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN),
                                 (-12.0f - Synth::MASTER_DB_MIN) / (Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN),
                                 (-20.0f - Synth::MASTER_DB_MIN) / (Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN),
                                 (-40.0f - Synth::MASTER_DB_MIN) / (Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN) };

    auto centred = [&](float x0, float w, float y, const char* t, ImU32 col) {       // text centred in [x0, x0 + w), clipped to it
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(ImVec2(x0, y), ImVec2(x0 + w, y + lh + 2.0f), true);
        const float tw = ImGui::CalcTextSize(t).x;
        dl->AddText(ImVec2(std::floor(x0 + std::max(0.0f, (w - tw) * 0.5f)), y), col, t);
        dl->PopClipRect();
    };

    // ---- master (on the left, always visible) ----
    if (begin_fixed_child("##mixmaster", ImVec2(master_w, vh), ImGuiChildFlags_None, ImGuiWindowFlags_None)) {
        const ImVec2 org = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float x0 = org.x, ix = x0 + pad, iw = master_w - 2.0f * pad;
        float y = org.y;
        dl->AddRectFilled(ImVec2(x0 + 1.0f, y), ImVec2(x0 + master_w - 1.0f, y + SHm), IM_COL32(255, 255, 255, 18), 4.0f);
        dl->AddRect(ImVec2(x0 + 1.0f, y), ImVec2(x0 + master_w - 1.0f, y + SHm), IM_COL32(255, 255, 255, 60), 4.0f);
        dl->AddRectFilled(ImVec2(ix, y + pad), ImVec2(ix + iw, y + pad + hdr_h), IM_COL32(95, 95, 105, 255), 3.0f);
        centred(ix, iw, y + pad + (hdr_h - lh) * 0.5f, "Master", IM_COL32(255, 255, 255, 255));
        y += pad + hdr_h + gap;

        // peak hold (1.5 s), or how much the limiter takes off
        {
            static float hold = 0.0f;
            static double hold_t = 0.0;
            const float ml = g_master_level[0].load(), mr = g_master_level[1].load(), now_v = std::max(ml, mr);
            const double now_t = ImGui::GetTime();
            if (now_v <= 0.0f || now_v >= hold || now_t - hold_t > 1.5) { hold = now_v; hold_t = now_t; }
            char pk[24];
            const float lim = g_limiter_gr.load();
            if (lim > 0.0f) std::snprintf(pk, sizeof pk, "Limit -%.1f dB", lim);
            else if (hold <= 0.0f) std::snprintf(pk, sizeof pk, "Peak -inf");
            else std::snprintf(pk, sizeof pk, "Peak %.1f dB", 20.0f * std::log10(hold));
            centred(ix, iw, y, pk, lim > 0.0f ? IM_COL32(240, 170, 40, 255) : hold >= 0.89f ? IM_COL32(230, 70, 60, 255) : IM_COL32(150, 150, 160, 255));
        }
        y += name_h + gap;

        const float mfader_h = SHm - (2.0f * pad + hdr_h + name_h + db_h + ms_h + 4.0f * gap);      // no instrument, pan or knobs here: the fader takes their room
        {
            const float range = Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN;
            float v = (s.master_db - Synth::MASTER_DB_MIN) / range;
            if (mixer_fader("##mvol", ImVec2(ix, y), iw, mfader_h, &v, (Synth::MASTER_DB_DEFAULT - Synth::MASTER_DB_MIN) / range, master_pos, 5,
                            g_master_level[0].load(), g_master_level[1].load(), FADER_DB_LABELS)) {
                s.master_db = std::round(Synth::MASTER_DB_MIN + v * range);
                s.apply_volume();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Master volume in dB (0 dB = full level).\nDrag, wheel (Shift = fine), double-click = %.0f dB.", Synth::MASTER_DB_DEFAULT);
        }
        y += mfader_h + gap;

        {
            char t[16];
            if (s.master_db <= Synth::MASTER_DB_MIN + 0.5f) std::snprintf(t, sizeof t, "-inf"); else std::snprintf(t, sizeof t, "%.0f", s.master_db);
            centred(ix, iw, y, t, IM_COL32(200, 200, 210, 255));
        }
        y += db_h + gap;

        {
            const bool m = s.muted;
            ImGui::SetCursorScreenPos(ImVec2(ix, y));
            const bool mi = icon_available(IC_MUTE) && icon_available(IC_UNMUTE);
            if (m && !mi) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.78f, 0.22f, 0.22f, 1)); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.32f, 0.30f, 1)); }
            if (mi ? IconSized("##mm", m ? IC_MUTE : IC_UNMUTE, ImVec2(iw, ms_h), m, IM_COL32(255, 80, 80, 255)) : ImGui::Button(m ? "Unmute###mm" : "Mute###mm", ImVec2(iw, ms_h))) s.toggle_mute();
            if (m && !mi) ImGui::PopStyleColor(2);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Master mute: silences all instruments (the metronome keeps going).");
        }
    }
    ImGui::EndChild();

    // ---- the 16 channels ----
    ImGui::SameLine();
    if (ImGui::BeginChild("##mixchans", ImVec2(chans_w, vh), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {   // plain child: scrolls sideways, and up / down when a strip does not fit
        const ImVec2 org = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (int c = 0; c < N; ++c) {
            ImGui::PushID(c);
            const float x0 = org.x + c * strip_w, ix = x0 + pad, iw = strip_w - 2.0f * pad;
            const bool sel = c == s.channel;
            float y = org.y;
            dl->AddRectFilled(ImVec2(x0 + 1.0f, y), ImVec2(x0 + strip_w - 1.0f, y + SH), IM_COL32(255, 255, 255, sel ? 22 : 10), 4.0f);
            if (sel) dl->AddRect(ImVec2(x0 + 1.0f, y), ImVec2(x0 + strip_w - 1.0f, y + SH), IM_COL32(120, 200, 255, 255), 4.0f, 0, 2.0f);

            // header
            ImGui::SetCursorScreenPos(ImVec2(ix, y + pad));
            if (ImGui::InvisibleButton("##sel", ImVec2(iw, hdr_h))) s.select_channel(c);
            const bool hdr_hov = ImGui::IsItemHovered();
            if (hdr_hov) {
                if (s.ch[c].name.empty()) ImGui::SetTooltip("Select channel %d. Double-click or right-click to rename it.", c + 1);
                else ImGui::SetTooltip("Channel %d: %s\nClick to select, double-click or right-click to rename.", c + 1, s.ch[c].name.c_str());
            }
            channel_rename_popup(s, c, hdr_hov && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)));
            dl->AddRectFilled(ImVec2(ix, y + pad), ImVec2(ix + iw, y + pad + hdr_h), ImColor::HSV(c / 16.0f, 0.75f, ImGui::IsItemHovered() ? 0.72f : 0.62f), 3.0f);
            { char t[8]; std::snprintf(t, sizeof t, "%d", c + 1); centred(ix, iw, y + pad + (hdr_h - lh) * 0.5f, t, IM_COL32(255, 255, 255, 255)); }
            y += pad + hdr_h + gap;

            // instrument
            const int pr = s.ch[c].preset;
            {
                const char* nm = pr < (int)s.preset_names.size() ? s.preset_names[pr].c_str() : "?";
                if (std::isdigit((unsigned char)nm[0])) { while (*nm && *nm != ' ') ++nm; while (*nm == ' ') ++nm; }   // "000 Piano 1": drop the program number, the strip is narrow
                ImGui::SetCursorScreenPos(ImVec2(ix, y));
                if (ImGui::InvisibleButton("##inst", ImVec2(iw, name_h))) ImGui::OpenPopup("##instp");
                const bool ih = ImGui::IsItemHovered();
                if (ih) ImGui::SetTooltip("Instrument of channel %d: click to change it (%s).", c + 1, s.preset_names.size() > (size_t)pr ? s.preset_names[pr].c_str() : "?");
                const float arrow_w = 10.0f;                                      // a small arrow on the right: this is a dropdown
                dl->PushClipRect(ImVec2(ix, y), ImVec2(ix + iw - arrow_w, y + name_h), true);
                const float tw = ImGui::CalcTextSize(nm).x, avail = iw - arrow_w;
                dl->AddText(ImVec2(tw < avail ? ix + (avail - tw) * 0.5f : ix, y + (name_h - lh) * 0.5f), ih ? IM_COL32(255, 255, 255, 255) : IM_COL32(190, 190, 200, 170), nm);
                dl->PopClipRect();
                const float ay = y + name_h * 0.5f, ax = ix + iw - 5.0f;
                dl->AddTriangleFilled(ImVec2(ax - 3.0f, ay - 1.5f), ImVec2(ax + 3.0f, ay - 1.5f), ImVec2(ax, ay + 2.0f), ih ? IM_COL32(255, 255, 255, 255) : IM_COL32(150, 150, 165, 200));
                instrument_popup(s, c);
            }
            y += name_h + gap;

            // pan
            {
                const bool mono = g_ch_mono[c].load();
                float pan = g_ch_pan[c].load() * 100.0f;
                char txt[16];
                if (std::fabs(pan) < 0.5f) std::snprintf(txt, sizeof txt, "C"); else std::snprintf(txt, sizeof txt, "%c%.0f", pan < 0 ? 'L' : 'R', std::fabs(pan));
                ImGui::SetCursorScreenPos(ImVec2(std::floor(x0 + (strip_w - knob_d) * 0.5f), y));
                ImGui::BeginDisabled(mono);
                if (Knob("##pan", "", &pan, -100.0f, 100.0f, 0.0f, txt, knob_d, true, 1.0f)) s.set_pan(c, pan / 100.0f);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(mono ? "Pan is ignored while Mono is on (channel %d)." : "Pan of channel %d: L = left, C = centre, R = right.\nDouble-click to centre.", c + 1);
                ImGui::EndDisabled();
            }
            y += pan_h + gap;

            // reverb / chorus sends (the effects themselves are in the Effects tab)
            {
                FxSettings fxs;  fx_get(fxs);
                struct { const char* id; const char* name; int k; ImU32 col; bool on; const char* what; } sb[2] = {
                    { "##rev", "Rev", FX_REVERB, IM_COL32(90, 150, 240, 255), fxs.reverb_on, "reverb" },
                    { "##cho", "Cho", FX_CHORUS, IM_COL32(170, 120, 240, 255), fxs.chorus_on, "chorus" } };
                for (int k = 0; k < 2; ++k) {
                    float v = g_ch_send[c][sb[k].k].load();
                    if (send_bar(sb[k].id, ImVec2(ix, y), iw, send_h, &v, sb[k].name, sb[k].col, sb[k].on)) g_ch_send[c][sb[k].k] = v;
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s send of channel %d: how much of it goes into the %s.\nDrag or click to set, wheel = 5 %% (Shift 1 %%), double-click = 0.\nThe %s itself is set in the Effects tab%s.",
                                          k == 0 ? "Reverb" : "Chorus", c + 1, sb[k].what, sb[k].what, sb[k].on ? "" : " (it is off there now)");
                    y += send_h + 2.0f;
                }
                {   // the channel's own equalizer: lit while it is on; click = edit it in the Effects tab, right-click = on / off
                    const bool on = fxs.ch_eq[c].on;
                    ImGui::SetCursorScreenPos(ImVec2(ix, y));
                    ImGui::PushID("cheq");
                    ImGui::InvisibleButton("##eqbar", ImVec2(iw, send_h));
                    ImGui::PopID();
                    const bool hov = ImGui::IsItemHovered();
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) { g_eq_target = c; g_goto_effects = true; }
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { fxs.ch_eq[c].on = !on; fx_set(fxs); }
                    ImDrawList* edl = ImGui::GetWindowDrawList();
                    const ImVec2 p0(ix, y), p1(ix + iw, y + send_h);
                    edl->AddRectFilled(p0, p1, on ? IM_COL32(60, 170, 110, 190) : IM_COL32(0, 0, 0, 90), 3.0f);
                    edl->AddRect(p0, p1, hov ? IM_COL32(255, 255, 255, 120) : IM_COL32(255, 255, 255, 40), 3.0f);
                    const ImVec2 ts = ImGui::CalcTextSize("EQ");
                    edl->AddText(ImVec2(std::floor(p0.x + (iw - ts.x) * 0.5f), std::floor(p0.y + (send_h - ts.y) * 0.5f)), on ? IM_COL32(255, 255, 255, 255) : IM_COL32(170, 175, 190, 255), "EQ");
                    if (hov) ImGui::SetTooltip("Equalizer of channel %d (%s).\nClick: edit it in the Effects tab. Right-click: switch it on / off.\nIt works on this channel alone, before its Rev / Cho sends.", c + 1, on ? "on" : "off");
                    y += send_h;
                }
            }
            y += gap;

            // the channel's knobs: two columns, three rows, then Sustain / Mono
            if (kn) {
                const Synth::ChannelCfg def{};
                const bool drum = s.is_drum_channel(c);
                char txt[16];
                const float cx0 = x0 + strip_w * 0.25f, cx1 = x0 + strip_w * 0.75f;
                auto place = [&](float cx, float row_y, const char* label) {            // put the cursor so a knob (or pad) with this label is centred on cx
                    const float w = std::max(kd, ImGui::CalcTextSize(label).x);
                    ImGui::SetCursorScreenPos(ImVec2(std::floor(cx - w * 0.5f), row_y));
                };
                const float r0 = y, r1 = y + kcell_h + 3.0f, r2 = y + 2.0f * (kcell_h + 3.0f);        // r2: the row of Sustain / Mono buttons

                place(cx0, r0, "VEL");
                float vel = (float)s.ch[c].velocity;
                std::snprintf(txt, sizeof txt, "%d", s.ch[c].velocity);
                if (Knob("##vel", "VEL", &vel, 1.0f, 127.0f, (float)def.velocity, txt, kd, false, 1.0f)) s.ch[c].velocity = (int)std::lround(vel);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Channel %d velocity: for the notes you play on it.\nDouble-click to reset to %d.", c + 1, def.velocity);

                place(cx1, r0, "TRN");
                ImGui::BeginDisabled(drum);
                float trn = (float)s.ch[c].transpose;
                if (drum || s.ch[c].transpose == 0) std::snprintf(txt, sizeof txt, "0"); else std::snprintf(txt, sizeof txt, "%+d", s.ch[c].transpose);
                if (Knob("##trn", "TRN", &trn, -24.0f, 24.0f, 0.0f, txt, kd, true, 1.0f)) s.set_transpose(c, (int)std::lround(trn));
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(drum ? "Drum kits are not transposed (each key is a different drum)." : "Transpose in semitones (-24..+24): changes what you hear,\nthe notes you recorded stay as played.\nDouble-click to reset to 0.");
                ImGui::EndDisabled();

                place(cx0, r1, "TUNE");
                float tune = (float)s.ch[c].tune;
                if (s.ch[c].tune == 0) std::snprintf(txt, sizeof txt, "0"); else std::snprintf(txt, sizeof txt, "%+d", s.ch[c].tune);
                if (Knob("##tune", "TUNE", &tune, -100.0f, 100.0f, 0.0f, txt, kd, true, 1.0f)) s.set_tune(c, (int)std::lround(tune));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Fine tuning in cents (100 cents = 1 semitone), -100..+100.\nDouble-click to reset to 0.");

                place(cx1, r1, "EXP");
                float ex = std::round(s.ch[c].expression * 127.0f);
                std::snprintf(txt, sizeof txt, "%d", (int)ex);
                if (Knob("##exp", "EXP", &ex, 0.0f, 127.0f, 127.0f, txt, kd, false, 1.0f)) s.set_expression(c, ex / 127.0f);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Expression (like MIDI CC 11): a second volume that multiplies the channel volume,\nfor balancing a channel without touching its fader (127 = full).\nSaved in the project and written to .mid and .wav. Double-click to reset to 127.");

                // Sustain and Mono: side by side in a row of their own
                {
                    const float bw = std::floor((iw - 2.0f) * 0.5f);
                    bool sus = s.sustain_active(c), mono = g_ch_mono[c].load();
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f, gs.FramePadding.y));
                    ImGui::SetCursorScreenPos(ImVec2(ix, r2));
                    const bool sus_ico = icon_available(IC_SUSTAIN), mono_ico = icon_available(IC_MONO);
                    if (sus && !sus_ico) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.38f, 0.85f, 1)); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.65f, 0.48f, 0.92f, 1)); }
                    if (sus_ico ? IconSized("##sus", IC_SUSTAIN, ImVec2(bw, fh), sus, IM_COL32(170, 125, 240, 255)) : ImGui::Button("Sus##sus", ImVec2(bw, fh))) s.set_sustain(c, !s.ch[c].sustain);
                    if (sus && !sus_ico) ImGui::PopStyleColor(2);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sustain: pedal of channel %d: released keys keep ringing until it goes off.\nClick to latch it on / off (the Space key is the pedal for the selected channel).", c + 1);
                    ImGui::SetCursorScreenPos(ImVec2(ix + bw + 2.0f, r2));
                    if (mono && !mono_ico) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.55f, 0.75f, 1)); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.30f, 0.65f, 0.85f, 1)); }
                    if (mono_ico ? IconSized("##mono", IC_MONO, ImVec2(bw, fh), mono, IM_COL32(80, 185, 245, 255)) : ImGui::Button("Mono##mono", ImVec2(bw, fh))) s.set_mono(c, !mono);
                    if (mono && !mono_ico) ImGui::PopStyleColor(2);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mono: both speakers get the same signal from channel %d (pan is ignored).\nOff = stereo: pan places it between left and right.", c + 1);
                    ImGui::PopStyleVar();
                }

                // the bend / mod pad: a row of its own, as wide as the strip allows
                y += 2.0f * (kcell_h + 3.0f) + fh + 3.0f + 4.0f;
                ImGui::SetCursorScreenPos(ImVec2(ix + std::floor((iw - pad_sz) * 0.5f), y));
                ImGui::BeginDisabled(drum);
                float bend = g_ch_bend[c].load(), mod = g_ch_mod[c].load();           // live values: the pad follows the song while it plays
                if (BendModControl("##bm", "BEND / MOD", g_prefs.bm_type, &bend, &mod, pad_sz, bend_lock[c])) { s.set_bend(c, bend);  s.set_mod(c, mod); }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(drum ? "Drum kits have no pitch bend or modulation."
                                           : "Pitch bend (springs back to the middle when released, unless Lock is on) and modulation = vibrato (stays where you leave it).\nBend %+.2f of the range, modulation %.0f%%.\nDouble-click: reset. The layout can be changed in Settings > Mixer.",
                                      bend, mod * 100.0f);
                ImGui::EndDisabled();
                y += pad_row_h;

                // bend lock: hold the bend without holding the mouse (it can still be moved while locked)
                ImGui::BeginDisabled(drum);
                ImGui::SetCursorScreenPos(ImVec2(ix, y));
                const bool lk = bend_lock[c];
                if (lk) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.50f, 0.15f, 1)); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.85f, 0.60f, 0.25f, 1)); }
                if (ImGui::Button("Bend lock##bl", ImVec2(iw, lh + 4.0f))) {
                    bend_lock[c] = !lk;
                    if (lk) s.set_bend(c, 0.0f);                                  // unlocked: the bend springs back now
                }
                if (lk) ImGui::PopStyleColor(2);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(drum ? "Drum kits have no pitch bend." : "Bend lock of channel %d: on = the pitch bend stays where you leave it, so you can play with both hands.\nIt can still be moved while locked (drag, or double-click to centre). Switching it off lets the bend spring back.", c + 1);
                ImGui::EndDisabled();
                y += lock_h;

                // pitch bend range of the pad: a thin bar, 1 to 12 semitones
                ImGui::BeginDisabled(drum);
                int rng = s.ch[c].bend_range;
                if (step_bar("##rng", ImVec2(ix, y), iw, lh + 4.0f, &rng, 1, 12, def.bend_range, "RNG", IM_COL32(230, 170, 70, 255))) s.set_bend_range(c, rng);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(drum ? "Drum kits have no pitch bend." : "Pitch bend range in semitones (1..12) for the pad's full left / right.\nDrag, wheel = 1, double-click to reset to %d.", def.bend_range);
                ImGui::EndDisabled();
                y += lh + 4.0f + gap;
            }

            // fader + meter
            {
                float vol = g_ch_vol[c].load();                                       // what sounds now: it follows the song while it plays
                if (mixer_fader("##vol", ImVec2(ix, y), iw, fader_h, &vol, Synth::ChannelCfg().volume, fader_pos, 5, g_level[c][0].load(), g_level[c][1].load(), FADER_DB_LABELS))
                    s.set_volume(c, vol);
                if (ImGui::IsItemHovered()) {
                    char t[16]; vol_db_text(vol, t, sizeof t, 1);
                    ImGui::SetTooltip("Channel %d volume: %s dB (0 dB = full, the same scale as the master).\nDrag, wheel (Shift = fine), double-click = 0 dB.", c + 1, t);
                }
            }
            y += fader_h + gap;

            // dB
            { char t[16]; vol_db_text(g_ch_vol[c].load(), t, sizeof t, 1); centred(ix, iw, y, t, IM_COL32(200, 200, 210, 255)); }
            y += db_h + gap;

            // Mute / Solo
            {
                const float bw = std::floor((iw - 2.0f) * 0.5f);
                bool m = s.ch[c].muted, so = s.ch[c].solo;
                ImGui::SetCursorScreenPos(ImVec2(ix, y));
                const bool ico = icon_available(IC_CH_MUTE) && icon_available(IC_CH_SOLO);
                if (m && !ico) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.78f, 0.22f, 0.22f, 1)); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.32f, 0.30f, 1)); }
                if (ico ? IconSized("##m", IC_CH_MUTE, ImVec2(bw, ms_h), m, IM_COL32(255, 80, 80, 255)) : ImGui::Button("M##m", ImVec2(bw, ms_h))) s.set_muted(c, !m);
                if (m && !ico) ImGui::PopStyleColor(2);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mute channel %d: silent, but it still plays along.", c + 1);
                ImGui::SetCursorScreenPos(ImVec2(ix + bw + 2.0f, y));
                if (so && !ico) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.80f, 0.64f, 0.10f, 1)); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.90f, 0.74f, 0.20f, 1)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.05f, 0.05f, 0.05f, 1)); }
                if (ico ? IconSized("##s", IC_CH_SOLO, ImVec2(bw, ms_h), so, IM_COL32(255, 210, 50, 255)) : ImGui::Button("S##s", ImVec2(bw, ms_h))) s.set_solo(c, !so);
                if (so && !ico) ImGui::PopStyleColor(3);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Solo channel %d: while any channel is soloed, only the soloed ones are heard.", c + 1);
            }
            ImGui::PopID();
        }
        ImGui::SetCursorScreenPos(ImVec2(org.x, org.y + SH));
        ImGui::Dummy(ImVec2(strip_w * N, 0.0f));                                      // the scrollable width
    }
    ImGui::EndChild();
}

// ---- Rack tab ----
// A step grid for all 16 channels, FL Studio style: one row per channel, one button per step of the shown bar. A lit step means this channel has a note
// of the row's pitch that starts inside that step. A drum channel has a fold-out arrow: it opens one row per drum of the kit (the same step buttons, one pitch each). The notes are the real ones (the Piano Roll shows and edits the same), one undo step per channel
// and gesture. A step that holds only notes of other pitches shows a small dot. Editing is for a stopped, not recording, transport.
static void rack_note_name(int n, char* b, size_t sz) {
    n = std::clamp(n, 0, 127);
    std::snprintf(b, sz, "%s", notenames::name(n));
}

static void draw_rack_tab(Synth& s) {
    static int      res_idx = 1;                    // 0: 1/8, 1: 1/16, 2: 1/32
    static int      page = 0;                       // the bar shown (0 = first)
    static int      row_pitch[16];                  // the pitch of each row's steps (-1: not chosen yet)
    static bool     inited = false;
    static bool     painting = false;               // a press on the grid is going on
    static bool     paint_add = true;               // ... it adds steps (started on an empty step) or removes them
    static unsigned pushed = 0;                     // channels whose undo step of this gesture is stored
    static int      last_row = -1, last_cell = -1;
    static float    pitch_acc = 0.0f;               // vertical drag on a pitch box
    static bool     expanded[16] = {};              // a drum channel is folded out into one row per drum
    static std::vector<int> shown[16];              // the drum keys that have a row while folded out (sorted)
    static bool     shown_init[16] = {};
    if (!inited) { for (int& p : row_pitch) p = -1; inited = true; }

    const int   res_div[3]  = { 8, 16, 32 };
    const char* res_name[3] = { "1/8", "1/16", "1/32" };
    const int   res   = PPQ * 4 / res_div[res_idx];                    // ticks per step
    const bool  running = g_transport_running.load();
    const bool  can_edit = !running && !s.recording;
    const int64_t cur_tick = running ? frames_to_ticks(g_song_pos.load()) : -1;

    int64_t end_tick = 0;
    for (const Track& t : s.tracks) for (const NoteEvent& n : t.notes) end_tick = std::max(end_tick, n.start);
    const int pages = (int)g_tsmap.pos(end_tick).bar + 2;              // the song's bars plus one empty bar to add to (a page is one bar of the time-signature map)
    if (running && cur_tick >= 0 && !g_follow_paused && g_prefs.follow_mode != 2) page = (int)g_tsmap.pos(cur_tick).bar;   // while playing the grid follows the song (until you scroll)
    page = std::clamp(page, 0, std::max(pages, page + 1) - 1);
    const int64_t page_t0 = g_tsmap.bar_to_tick(page);
    int64_t bar_span_s, bar_span_l;  int beat_len;
    g_tsmap.bar_span(page_t0, bar_span_s, bar_span_l, beat_len);
    const int   bar_t = (int)bar_span_l;                               // this bar's length (shorter than its signature when the next change cuts it)
    const int   steps = std::max(1, bar_t / res);
    const int   group = std::max(1, beat_len / res);                   // steps per beat: the buttons are grouped by it

    auto pitch_of = [&](int c) {                                       // the row's pitch; the first time: the first note of the channel, else C4 / a kick
        if (row_pitch[c] < 0) row_pitch[c] = !s.tracks[c].notes.empty() ? s.tracks[c].notes.front().note : (s.is_drum_channel(c) ? 36 : 60);
        return row_pitch[c];
    };

    // The rows: the 16 channels, and under a folded-out drum channel one row per drum and a last row to add another drum.
    struct RackRow { int c; int pitch; int kind; };            // kind 0: channel, 1: one drum of a channel, 2: the "add a drum" row
    std::vector<RackRow> rows;
    for (int c = 0; c < 16; ++c) {
        rows.push_back({ c, pitch_of(c), 0 });
        if (!(expanded[c] && s.is_drum_channel(c))) continue;
        const Synth::KeyInfo& ki = s.key_info(s.ch[c].preset);
        std::vector<int>& sh = shown[c];
        if (!shown_init[c]) {                                          // first time: the usual General MIDI drums the kit has
            for (int k : { 35, 36, 38, 40, 39, 42, 44, 46, 41, 43, 45, 47, 48, 50, 49, 51 }) if (!ki.any || ki.avail[k]) sh.push_back(k);
            shown_init[c] = true;
        }
        for (const NoteEvent& n : s.tracks[c].notes) if (std::find(sh.begin(), sh.end(), n.note) == sh.end()) sh.push_back(n.note);   // every drum that has notes
        std::sort(sh.begin(), sh.end());
        for (int k : sh) rows.push_back({ c, k, 1 });
        rows.push_back({ c, -1, 2 });
    }
    const int nrows = (int)rows.size();

    // ---- toolbar ----
    {
        const TbWrap tb;
        LabelIcon(IC_RESOLUTION, "Resolution:", "Resolution: how many steps one beat has in the grid (1/16, 1/32 ...).");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("1/32").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFrameHeight());
        if (ImGui::BeginCombo("##rackres", res_name[res_idx])) {
            for (int i = 0; i < 3; ++i) if (ImGui::Selectable(res_name[i], i == res_idx)) { res_idx = i; }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Length of one step: 1/16 = a sixteenth note.\nA step button covers that many ticks, notes start at its left edge.");
        char pg[32];  std::snprintf(pg, sizeof pg, "Bar %d / %d", page + 1, pages);
        const float pg_w = icon_btn_w(IC_PREV, "<") + icon_btn_w(IC_NEXT, ">") + TbWrap::txt("Bar 000 / 000") + 2.0f * ImGui::GetStyle().ItemSpacing.x;
        const float prev = ImGui::GetItemRectMax().x;
        tb.sep(pg_w, prev);
        if (IconButton("rackprev", IC_PREV, "<")) { if (page > 0) --page;  if (running) g_follow_paused = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Previous bar");
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(pg);
        ImGui::SameLine();
        if (IconButton("racknext", IC_NEXT, ">")) { ++page;  if (running) g_follow_paused = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Next bar");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ui_hint("Bar buttons: the grid shows one bar at a time and follows the song while it plays (a click pauses following; Follow resumes)");
        const float cl_w = icon_btn_w(IC_CLEAR, "Clear bar");
        tb.sep(cl_w);
        ImGui::BeginDisabled(!can_edit);
        if (IconButton("clearbar", IC_CLEAR, "Clear bar")) {
            const int c = s.channel;
            Track& t = s.tracks[c];
            const int p = pitch_of(c);
            bool any = false;
            for (const NoteEvent& n : t.notes) if (n.note == p && n.start >= page_t0 && n.start < page_t0 + bar_t) any = true;
            if (any) {
                s.push_undo(c);
                t.notes.erase(std::remove_if(t.notes.begin(), t.notes.end(), [&](const NoteEvent& n) { return n.note == p && n.start >= page_t0 && n.start < page_t0 + bar_t; }), t.notes.end());
            }
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Clear bar: remove the selected channel's steps (notes of its row pitch) in this bar.");

        // second line: Follow, and the view bar of the whole song (the box is the bar on show)
        follow_button("##rackfollow", true);
        ImGui::SameLine();
        ViewBarInfo vb;
        vb.total = g_tsmap.bar_to_tick(pages);  vb.visible = bar_t;  vb.start = page_t0;  vb.vmin = vb.vmax = bar_t;
        vb.cur = frames_to_ticks(g_song_pos.load());                      // also when stopped (grey line)
        if (s.loop_on && s.has_loop()) { vb.loop_s = s.loop_start;  vb.loop_e = s.loop_end; }
        int64_t ns, nv;
        if (view_bar("##rackviewbar", vb, ns, nv)) {
            const tsig::Pos np_pos = g_tsmap.pos(std::max<int64_t>(0, ns));
            const int np = (int)np_pos.bar + (ns - np_pos.bar_start > np_pos.bar_len / 2 ? 1 : 0);      // the nearest bar
            if (np != page) { page = np;  if (running) g_follow_paused = true; }
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The whole song; the box is the bar on show.\nDrag the box or click to jump to a bar. While playing, scrolling pauses following (click Follow to resume).");
    }

    // ---- sizes ----
    const ImGuiStyle& gs = ImGui::GetStyle();
    const float lh = ImGui::GetTextLineHeight();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float rh = std::clamp(std::floor((avail.y - gs.ScrollbarSize - 4.0f) / 16.0f), 22.0f, 32.0f);        // 16 channel rows fit; folded-out drums scroll
    const float name_w = std::clamp(std::floor(avail.x * 0.16f), 58.0f, 120.0f);
    const float ms_w = std::max(ImGui::CalcTextSize("M").x, ImGui::CalcTextSize("S").x) + gs.FramePadding.x * 2.0f + 4.0f;
    const float pitch_w = ImGui::CalcTextSize("C#-1").x + 14.0f;
    const float left_w = 6.0f + 24.0f + 6.0f + name_w + 4.0f + pitch_w + 4.0f + 2.0f * ms_w + 2.0f + 10.0f;
    const float group_gap = 6.0f;
    const float step_w = std::clamp(std::floor((avail.x - left_w - gs.ScrollbarSize - (steps / group) * group_gap) / steps), 14.0f, 48.0f);   // pitch of one step, gap included
    auto cell_x = [&](float gx, int i) { return gx + i * step_w + (i / group) * group_gap; };
    const float grid_w = steps * step_w + ((steps - 1) / group) * group_gap;

    if (!ImGui::BeginChild("##rackrows", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) { ImGui::EndChild(); return; }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 org = ImGui::GetCursorScreenPos();
    const float gx = org.x + left_w;

    // per row: which steps are lit (velocity) / hold other pitches
    const int nsteps = std::min(steps, 64);
    std::vector<int8_t>  lit_buf((size_t)nrows * 64, 0);
    std::vector<uint8_t> oth_buf((size_t)nrows * 64, 0);
    auto lit_vel = [&](int r, int i) -> int8_t& { return lit_buf[(size_t)r * 64 + i]; };
    auto other   = [&](int r, int i) -> uint8_t& { return oth_buf[(size_t)r * 64 + i]; };
    for (int r = 0; r < nrows; ++r) {
        if (rows[r].kind == 2) continue;
        for (const NoteEvent& n : s.tracks[rows[r].c].notes) {
            if (n.start < page_t0 || n.start >= page_t0 + bar_t) continue;
            const int i = (int)((n.start - page_t0) / res);
            if (i >= nsteps) continue;
            if (n.note == rows[r].pitch) lit_vel(r, i) = (int8_t)std::max(1, std::min(127, n.velocity));
            else if (rows[r].kind == 0) other(r, i) = 1;               // (a drum row would show every other drum: no dots there)
        }
    }

    // ---- the grid: one invisible button over all steps; the cell under the mouse is worked out by hand ----
    ImGui::SetCursorScreenPos(ImVec2(gx, org.y));
    ImGui::InvisibleButton("##rackgrid", ImVec2(grid_w, nrows * rh));
    const bool grid_hover = ImGui::IsItemHovered();
    if (grid_hover) ui_hint(can_edit ? "Click: add or remove a step | drag: paint steps across rows | pitch box on the left: the row's note" : "Stop the transport to edit steps");
    const ImVec2 mp = ImGui::GetIO().MousePos;
    int hrow = -1, hcell = -1;
    if (mp.y >= org.y && mp.y < org.y + nrows * rh) hrow = (int)((mp.y - org.y) / rh);
    if (hrow >= 0 && rows[hrow].kind == 2) hrow = -1;
    for (int i = 0; i < nsteps && hrow >= 0; ++i) { const float x = cell_x(gx, i); if (mp.x >= x && mp.x < x + step_w) { hcell = i; break; } }

    auto apply = [&](int r, int i, bool add) {
        if (!can_edit) return;
        const int c = rows[r].c;
        Track& t = s.tracks[c];
        const int p = rows[r].pitch;
        const int64_t t0 = page_t0 + (int64_t)i * res;
        const bool lit = lit_vel(r, i) > 0;
        if (add == lit) return;                                        // nothing to change
        if (!(pushed & (1u << c))) { s.push_undo(c); pushed |= 1u << c; }
        if (add) {
            t.notes.push_back(NoteEvent{ t0, res, p, s.ch[c].velocity, false });
            lit_vel(r, i) = (int8_t)std::clamp(s.ch[c].velocity, 1, 127);
            s.select_channel(c);
            s.audition_on(p, s.ch[c].velocity);
        } else {
            t.notes.erase(std::remove_if(t.notes.begin(), t.notes.end(), [&](const NoteEvent& n) { return n.note == p && n.start >= t0 && n.start < t0 + res; }), t.notes.end());
            lit_vel(r, i) = 0;
            s.select_channel(c);
        }
    };
    if (ImGui::IsItemActivated() && hrow >= 0 && hcell >= 0 && can_edit) {
        painting = true;  pushed = 0;
        paint_add = lit_vel(hrow, hcell) == 0;
        apply(hrow, hcell, paint_add);
        last_row = hrow;  last_cell = hcell;
    } else if (painting && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (hrow >= 0 && hcell >= 0 && (hrow != last_row || hcell != last_cell)) {
            apply(hrow, hcell, paint_add);
            last_row = hrow;  last_cell = hcell;
        }
    }
    if (painting && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) { painting = false;  s.audition_off(); }

    // ---- rows ----
    for (int r = 0; r < nrows; ++r) {
        const int c = rows[r].c, kind = rows[r].kind;
        ImGui::PushID(r);
        const float y = org.y + r * rh;
        const bool sel = c == s.channel;
        const float ty = y + (rh - 2.0f - lh) * 0.5f;                                   // text top, centred in the row
        dl->AddRectFilled(ImVec2(org.x, y), ImVec2(gx + grid_w + 6.0f, y + rh - 2.0f), IM_COL32(255, 255, 255, kind == 0 ? (sel ? 20 : 9) : (sel ? 12 : 5)), 3.0f);
        if (sel) dl->AddRectFilled(ImVec2(org.x, y), ImVec2(org.x + 3.0f, y + rh - 2.0f), IM_COL32(120, 200, 255, kind == 0 ? 255 : 110));

        if (kind == 0) {
            const bool drum_ch = s.is_drum_channel(c);
            // number + name: click selects the channel
            ImGui::SetCursorScreenPos(ImVec2(org.x + 6.0f, y + 2.0f));
            ImGui::SetNextItemAllowOverlap();                                           // the fold arrow sits on top of it
            if (ImGui::InvisibleButton("##sel", ImVec2(44.0f, rh - 6.0f))) s.select_channel(c);
            const bool nh = ImGui::IsItemHovered();
            dl->AddRectFilled(ImVec2(org.x + 6.0f, y + 2.0f), ImVec2(org.x + 30.0f, y + rh - 4.0f), ImColor::HSV(c / 16.0f, 0.75f, nh ? 0.72f : 0.62f), 3.0f);
            { char t[16]; std::snprintf(t, sizeof t, "%d", c + 1); const float tw = ImGui::CalcTextSize(t).x;
              dl->AddText(ImVec2(std::floor(org.x + 18.0f - tw * 0.5f), ty), IM_COL32(255, 255, 255, 255), t); }
            if (drum_ch) {                                                               // fold arrow: open / close the drum rows
                ImGui::SetCursorScreenPos(ImVec2(org.x + 32.0f, y + 2.0f));
                if (ImGui::InvisibleButton("##fold", ImVec2(16.0f, rh - 6.0f))) expanded[c] = !expanded[c];
                const bool fh2 = ImGui::IsItemHovered();
                const float ax = org.x + 40.0f, ay = y + (rh - 2.0f) * 0.5f;
                const ImU32 ac = fh2 ? IM_COL32(255, 255, 255, 255) : IM_COL32(190, 190, 200, 255);
                if (expanded[c]) dl->AddTriangleFilled(ImVec2(ax - 4.0f, ay - 2.5f), ImVec2(ax + 4.0f, ay - 2.5f), ImVec2(ax, ay + 3.0f), ac);
                else             dl->AddTriangleFilled(ImVec2(ax - 2.5f, ay - 4.0f), ImVec2(ax - 2.5f, ay + 4.0f), ImVec2(ax + 3.0f, ay), ac);
                if (fh2) ImGui::SetTooltip(expanded[c] ? "Close the drum rows." : "Open one row per drum of this kit.");
            }
            {
                const int pr = s.ch[c].preset;
                const char* nm = pr < (int)s.preset_names.size() ? s.preset_names[pr].c_str() : "?";
                if (std::isdigit((unsigned char)nm[0])) { while (*nm && *nm != ' ') ++nm; while (*nm == ' ') ++nm; }
                const float nx = org.x + 50.0f;
                ImGui::SetCursorScreenPos(ImVec2(nx - 2.0f, y + 2.0f));
                if (ImGui::InvisibleButton("##inst", ImVec2(name_w - 12.0f, rh - 6.0f))) { s.select_channel(c); ImGui::OpenPopup("##instp"); }
                const bool ih = ImGui::IsItemHovered();
                if (ih) ImGui::SetTooltip("Instrument of channel %d: click to change it.", c + 1);
                dl->PushClipRect(ImVec2(nx, y), ImVec2(nx + name_w - 26.0f, y + rh), true);
                dl->AddText(ImVec2(nx, ty), ih ? IM_COL32(255, 255, 255, 255) : IM_COL32(215, 215, 225, 255), nm);
                dl->PopClipRect();
                const float ax2 = nx + name_w - 18.0f, ay2 = y + (rh - 2.0f) * 0.5f;
                dl->AddTriangleFilled(ImVec2(ax2 - 3.0f, ay2 - 1.5f), ImVec2(ax2 + 3.0f, ay2 - 1.5f), ImVec2(ax2, ay2 + 2.0f), ih ? IM_COL32(255, 255, 255, 255) : IM_COL32(150, 155, 170, 255));
                instrument_popup(s, c);
            }

            // pitch box: drag up / down or wheel to change; click to hear it; double-click resets
            {
                const float px = org.x + 36.0f + name_w + 4.0f;
                ImGui::SetCursorScreenPos(ImVec2(px, y + 2.0f));
                ImGui::InvisibleButton("##pitch", ImVec2(pitch_w, rh - 6.0f));
                ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);                            // the wheel changes the pitch, it must not scroll the rack
                const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
                int p = pitch_of(c);
                const int before = p;
                if (ImGui::IsItemActivated()) { pitch_acc = 0.0f; s.select_channel(c); s.audition_on(p, s.ch[c].velocity); }
                if (act) { pitch_acc -= ImGui::GetIO().MouseDelta.y / 7.0f;  const int d = (int)pitch_acc;  if (d) { p = std::clamp(p + d, 0, 127);  pitch_acc -= d; } }
                if (hov && ImGui::GetIO().MouseWheel != 0.0f) p = std::clamp(p + (ImGui::GetIO().MouseWheel > 0 ? 1 : -1) * (ImGui::GetIO().KeyShift ? 12 : 1), 0, 127);
                if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) p = drum_ch ? 36 : 60;
                if (p != before) { row_pitch[c] = p;  if (act || hov) { s.select_channel(c); s.audition_on(p, s.ch[c].velocity); } }
                if (ImGui::IsItemDeactivated()) s.audition_off();
                dl->AddRectFilled(ImVec2(px, y + 2.0f), ImVec2(px + pitch_w, y + rh - 4.0f), (hov || act) ? IM_COL32(60, 64, 80, 255) : IM_COL32(8, 8, 12, 150), 3.0f);
                char nn[24];  rack_note_name(row_pitch[c], nn, sizeof nn);
                dl->AddText(ImVec2(std::floor(px + (pitch_w - ImGui::CalcTextSize(nn).x) * 0.5f), ty), IM_COL32(230, 230, 240, 255), nn);
                if (hov) {
                    if (drum_ch) ImGui::SetTooltip("Row pitch %s (%s).\nThe steps of this row are notes of this pitch. Drag up / down or use the wheel (Shift = octave),\ndouble-click to reset.", nn, drum_name(row_pitch[c]));
                    else ImGui::SetTooltip("Row pitch %s.\nThe steps of this row are notes of this pitch. Drag up / down or use the wheel (Shift = octave),\ndouble-click to reset to C4.", nn);
                }
            }

            // Mute / Solo
            {
                const float mx0 = org.x + 36.0f + name_w + 4.0f + pitch_w + 4.0f;
                const bool m = s.ch[c].muted, so = s.ch[c].solo;
                ImGui::SetCursorScreenPos(ImVec2(mx0, y + 2.0f));
                const bool ico = icon_available(IC_CH_MUTE) && icon_available(IC_CH_SOLO);
                if (m && !ico) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.78f, 0.22f, 0.22f, 1)); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.32f, 0.30f, 1)); }
                if (ico ? IconSized("##m", IC_CH_MUTE, ImVec2(ms_w, rh - 6.0f), m, IM_COL32(255, 80, 80, 255)) : ImGui::Button("M##m", ImVec2(ms_w, rh - 6.0f))) s.set_muted(c, !m);
                if (m && !ico) ImGui::PopStyleColor(2);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mute channel %d: silent, but it still plays along.", c + 1);
                ImGui::SetCursorScreenPos(ImVec2(mx0 + ms_w + 2.0f, y + 2.0f));
                if (so && !ico) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.80f, 0.64f, 0.10f, 1)); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.90f, 0.74f, 0.20f, 1)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.05f, 0.05f, 0.05f, 1)); }
                if (ico ? IconSized("##s", IC_CH_SOLO, ImVec2(ms_w, rh - 6.0f), so, IM_COL32(255, 210, 50, 255)) : ImGui::Button("S##s", ImVec2(ms_w, rh - 6.0f))) s.set_solo(c, !so);
                if (so && !ico) ImGui::PopStyleColor(3);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Solo channel %d: while any channel is soloed, only the soloed ones are heard.", c + 1);
            }
        } else if (kind == 1) {
            // one drum of the kit: its name, indented; click selects the channel and plays the drum
            const Synth::KeyInfo& ki = s.key_info(s.ch[c].preset);
            const int k = rows[r].pitch;
            const bool missing = ki.any && !ki.avail[k];
            ImGui::SetCursorScreenPos(ImVec2(org.x + 6.0f, y + 2.0f));
            const float lw = left_w - 14.0f;
            ImGui::SetNextItemAllowOverlap();                                  // the remove button sits on top of the name
            ImGui::InvisibleButton("##drum", ImVec2(lw, rh - 6.0f));
            if (ImGui::IsItemActivated()) { s.select_channel(c); s.audition_on(k, s.ch[c].velocity); }   // sounds while the mouse is down, like the pitch box
            if (ImGui::IsItemDeactivated()) s.audition_off();
            const bool hv = ImGui::IsItemHovered();
            if (hv) dl->AddRectFilled(ImVec2(org.x + 6.0f, y + 2.0f), ImVec2(org.x + 6.0f + lw, y + rh - 4.0f), IM_COL32(255, 255, 255, 16), 3.0f);
            const char* nm = notenames::has_custom(k) ? notenames::name(k) : !ki.any ? drum_name(k) : (ki.avail[k] ? ki.label[k].c_str() : "-");
            char lab[96];  std::snprintf(lab, sizeof lab, "%s", nm);
            dl->PushClipRect(ImVec2(org.x + 36.0f, y), ImVec2(org.x + 6.0f + lw, y + rh), true);
            dl->AddText(ImVec2(org.x + 50.0f, ty), missing ? IM_COL32(150, 150, 160, 255) : IM_COL32(200, 200, 212, 255), lab);
            dl->PopClipRect();
            { char nn[24];  rack_note_name(k, nn, sizeof nn);
              dl->AddText(ImVec2(org.x + 6.0f + lw - ImGui::CalcTextSize(nn).x - 4.0f, ty), IM_COL32(130, 130, 145, 255), nn); }
            // remove this row (only an empty one: a drum that has notes keeps its row)
            {
                bool has_notes = false;
                for (const NoteEvent& n : s.tracks[c].notes) if (n.note == k) { has_notes = true; break; }
                const float xs = rh - 6.0f;
                ImGui::SetCursorScreenPos(ImVec2(org.x + 6.0f + lw - 2.0f * xs - 26.0f, y + 2.0f));
                ImGui::BeginDisabled(has_notes);
                const bool rm = ImGui::InvisibleButton("##rmdrum", ImVec2(xs, xs));
                const bool rh_ = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
                ImGui::EndDisabled();
                if (hv || rh_) {
                    const ImVec2 cc(org.x + 6.0f + lw - 2.0f * xs - 26.0f + xs * 0.5f, y + 2.0f + xs * 0.5f);
                    const float q = xs * 0.22f;
                    const ImU32 xc = has_notes ? IM_COL32(110, 110, 120, 255) : rh_ ? IM_COL32(255, 120, 110, 255) : IM_COL32(170, 170, 182, 255);
                    dl->AddLine(ImVec2(cc.x - q, cc.y - q), ImVec2(cc.x + q, cc.y + q), xc, 1.6f);
                    dl->AddLine(ImVec2(cc.x - q, cc.y + q), ImVec2(cc.x + q, cc.y - q), xc, 1.6f);
                }
                if (rm) { shown[c].erase(std::remove(shown[c].begin(), shown[c].end(), k), shown[c].end()); }
                if (rh_) ImGui::SetTooltip(has_notes ? "This drum has notes: clear its steps first, then the row can be removed." : "Remove this row (\"+ Add a drum\" brings it back).");
                else if (hv) ImGui::SetTooltip("%s (key %d): press to hear it.%s", nm, k, missing ? "\nThis kit has no sound on that key." : "");
            }
        } else {
            // the last row of a folded-out kit: pick another drum to give a row
            const Synth::KeyInfo& ki = s.key_info(s.ch[c].preset);
            ImGui::SetCursorScreenPos(ImVec2(org.x + 50.0f, y + 1.0f));
            ImGui::SetNextItemWidth(left_w - 64.0f);
            if (ImGui::BeginCombo("##adddrum", "+ Add a drum", ImGuiComboFlags_HeightLarge)) {
                for (int k = ki.any ? ki.lo : DRUM_LO; k <= (ki.any ? ki.hi : DRUM_HI); ++k) {
                    if (ki.any && !ki.avail[k]) continue;
                    if (std::find(shown[c].begin(), shown[c].end(), k) != shown[c].end()) continue;
                    char it[128];  std::snprintf(it, sizeof it, "%d  %s", k, notenames::has_custom(k) ? notenames::name(k) : ki.any ? ki.label[k].c_str() : drum_name(k));
                    if (ImGui::Selectable(it)) shown[c].push_back(k);
                }
                ImGui::EndCombo();
            }
        }

        // steps
        if (kind != 2) for (int i = 0; i < nsteps; ++i) {
            const float x = cell_x(gx, i);
            const ImVec2 a(x + 1.0f, y + 2.0f), b(x + step_w - 1.0f, y + rh - 4.0f);
            ImU32 col;
            if (lit_vel(r, i) > 0) {
                const float v = 0.55f + 0.45f * lit_vel(r, i) / 127.0f;                  // a louder note is brighter
                col = ImColor::HSV(c / 16.0f, 0.70f, 0.95f * v);
            } else col = ((i / group) & 1) ? IM_COL32(46, 48, 56, 255) : IM_COL32(60, 62, 72, 255);
            const bool hot = grid_hover && hrow == r && hcell == i && can_edit;
            dl->AddRectFilled(a, b, col, 3.0f);
            if (hot) dl->AddRect(a, b, IM_COL32(255, 255, 255, 140), 3.0f);
            if (other(r, i) && lit_vel(r, i) == 0) dl->AddCircleFilled(ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), 2.0f, IM_COL32(190, 190, 200, 150));
        }
        ImGui::PopID();
    }

    // playhead
    if (cur_tick >= 0) {
        const double pos = (double)(cur_tick - page_t0) / res;                           // in steps
        if (pos >= 0.0 && pos < nsteps) {
            const int i = (int)pos;
            const float x = std::floor(cell_x(gx, i) + (float)(pos - i) * step_w);
            dl->AddRectFilled(ImVec2(x, org.y), ImVec2(x + 2.0f, org.y + nrows * rh), IM_COL32(255, 255, 255, 230));
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(org.x, org.y + nrows * rh));
    ImGui::Dummy(ImVec2(left_w + grid_w + 6.0f, 1.0f));
    ImGui::EndChild();
}

static void draw_tempo_panel(Synth& s, float h);                // the list of tempo points, under the Tempo lane

static void draw_control_tab(Synth& s) {
    static const char* SNAP_NAMES[] = { "1/4", "1/8", "1/16", "1/32", "Off" };
    static const int   SNAP_TICKS[] = { PPQ, PPQ / 2, PPQ / 4, PPQ / 8, 1 };
    static int   lane = CTL_BEND;                          // the lane on show
    static int   drag = 0;                                 // 0 = none, 1 = draw, 2 = erase, 3 = move a point
    static int   drag_lane = 0, drag_ch = 0;               // ... on this lane of this channel
    static std::vector<CtlEvent> orig;                     // the lane when the drag began (each frame is built from it)
    static std::map<int64_t, int> drawn;                   // draw: what the mouse has written so far
    static int64_t anchor = 0, last_t = 0, sweep_lo = 0, sweep_hi = 0;   // draw / erase: where it began, the last tick, the range touched
    static int   last_v = 0;
    static size_t move_i = 0;                              // move: the point being dragged
    static bool  pushed = false;                           // this drag has already saved its undo step
    static bool  seek_drag = false;
    static int   pending = 0;                              // 1 = undo, 2 = redo (from the buttons)
    static int   tool = SHAPE_PENCIL;                      // the drawing tool (CtlShape)
    static int   rate_idx = 2;                             // wave tools: how long one cycle lasts (RATE_TICKS)
    static float depth = 0.5f;                             // wave tools: how far they swing, as a fraction of half the lane
    static int64_t shape_a = 0;                            // shape drag: where it began ...
    static int   shape_v0 = 0;                             // ... and the value under the mouse there
    static unsigned shape_seed = 1;                        // random tool: changes with every drag
    // Velocity lane (drag == 5): the note whose bar the mouse went down on / painting over empty space / stamping a shape
    static int   vgrab = -1, vgrab_v0 = 0;
    static bool  vpaint = false, vshape = false;
    static float vlast_x = 0.0f;
    static std::vector<int> vidx, vorig;                   // grab: the notes that move together and their velocities at the start
    static std::vector<int> vall;                          // shape: every note's velocity when the drag began

    static const char* TOOL_NAMES[SHAPE_COUNT] = { "Pencil", "Line", "Sine", "Triangle", "Saw", "Ramp", "Square", "Random" };
    static const char* TOOL_HELP[SHAPE_COUNT] = {
        "Pencil: draw freehand. A click adds a point; drag a point to move it.",
        "Line: drag from the first value to the last, straight (fades, sweeps). Drag right-to-left works too.",
        "Sine: drag along the time axis. It swings around the height you pressed at (Rate = one cycle, Depth = how far).\nA click without dragging stamps one cycle.",
        "Triangle: like Sine, with straight slopes.",
        "Saw: rises over each cycle, then drops back to the bottom.",
        "Ramp: falls over each cycle, then jumps back to the top.",
        "Square: jumps between the top and the bottom (on a Sustain lane: pedal up and down, pumping).",
        "Random: a new random value every quarter of a cycle. Every drag makes a new pattern.",
    };
    static const char* RATE_NAMES[] = { "1/16", "1/8", "1/4", "1/2", "1 bar", "2 bars", "4 bars", "Fit" };
    const int64_t RATE_TICKS[] = { PPQ / 4, PPQ / 2, PPQ, PPQ * 2, (int64_t)ts_bar_ticks(), (int64_t)ts_bar_ticks() * 2, (int64_t)ts_bar_ticks() * 4, 0 };

    const ImGuiIO& io = ImGui::GetIO();
    const bool running  = g_transport_running.load();
    const bool can_edit = !running && !s.recording;

    // ---- shortcuts (before a reference into a track is taken: undo can change the selected channel) ----
    if (can_edit && drag == 0 && !io.WantTextInput) {
        int cmd = pending;
        if (io.KeyCtrl) {
            if (ImGui::IsKeyPressed(ImGuiKey_Z)) cmd = io.KeyShift ? 2 : 1;
            if (ImGui::IsKeyPressed(ImGuiKey_Y)) cmd = 2;
        }
        if (lane == LANE_TEMPO)    { if (cmd == 1) s.tempo_undo(); else if (cmd == 2) s.tempo_redo(); }
        else if (lane == LANE_VEL) { if (cmd == 1) s.undo();       else if (cmd == 2) s.redo(); }       // velocities are notes: the notes' own undo
        else                       { if (cmd == 1) s.ctl_undo();   else if (cmd == 2) s.ctl_redo(); }
    }
    pending = 0;
    if (drag != 0 && (!can_edit || drag_lane != lane || drag_ch != s.channel)) drag = 0;

    Track& t = s.tracks[s.channel];
    static std::vector<CtlEvent> tempo_L;                  // the tempo map as a lane (rebuilt every frame: the map is the truth)
    static std::vector<CtlEvent> no_L;                     // the Velocity lane has no controller points
    const bool is_tempo = (lane == LANE_TEMPO);
    const bool is_vel   = (lane == LANE_VEL);
    if (is_tempo) tempo_L = tempo_to_lane(g_tempo);
    no_L.clear();
    std::vector<CtlEvent>& L = is_tempo ? tempo_L : is_vel ? no_L : t.ctl[lane];
    const CtlLaneInfo& info = lane_info(lane);
    int& snap_idx = g_prefs.snap_idx;
    float& ppb = g_prefs.zoom;
    const int cstep = ctl_draw_step(SNAP_TICKS[snap_idx], ppb / PPQ);       // drawn points sit on this grid (1/32 at the finest; Snap Off: a point per pixel)

    // ---- toolbar ----
    auto tip = [](const char* text) { if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", text); };
    const TbWrap tb;                                       // the toolbar wraps (see TbWrap)
    for (int k = 0; k <= LANE_TEMPO + 1; ++k) {            // Velocity first, then the controller lanes and Tempo
        const int i = k == 0 ? LANE_VEL : k - 1;
        if (k) tb.next(TbWrap::btn(lane_info(i).name));
        const bool on = (i == lane);
        if (TextButton(lane_info(i).name, on)) lane = i;
        if (i == LANE_VEL) tip("The velocity of every note of this channel: one bar per note, as high as it is loud.\nThe same data as the notes in the piano roll (and its strip), so Undo here is the notes' undo.");
        if (i == LANE_TEMPO) tip("The tempo of the whole song (the same for every channel), as a graph. Editable while stopped.\nExact numbers: the Tempo points list under the graph.");
        // a dot in the lane's colour when this channel has data in it (Tempo: when the song has tempo changes)
        if (i == LANE_VEL ? false : i == LANE_TEMPO ? g_tempo.size() > 1 : !t.ctl[i].empty()) {
            const ImVec2 a = ImGui::GetItemRectMax();
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(a.x - 3.0f, ImGui::GetItemRectMin().y + 6.0f), 2.5f, lane_info(i).color);
        }
    }
    tb.sep(icon_btn_w(IC_UNDO, "Undo"));
    ImGui::BeginDisabled(!can_edit || (is_tempo ? s.tempo_undo_stack.empty() : is_vel ? s.undo_stack.empty() : s.ctl_undo_stack.empty()));
    if (IconButton("undo", IC_UNDO, "Undo")) pending = 1;
    ImGui::EndDisabled();
    tip(is_tempo ? "Undo (Ctrl+Z). Tempo edits only (this lane, the Tempo points list and the BPM box)."
                 : is_vel ? "Undo (Ctrl+Z). The notes' undo (the same as in the piano roll): it also undoes note edits made there."
                          : "Undo (Ctrl+Z). Controller edits only: notes have their own undo in the piano roll.");
    tb.next(icon_btn_w(IC_REDO, "Redo"));
    ImGui::BeginDisabled(!can_edit || (is_tempo ? s.tempo_redo_stack.empty() : is_vel ? s.redo_stack.empty() : s.ctl_redo_stack.empty()));
    if (IconButton("redo", IC_REDO, "Redo")) pending = 2;
    ImGui::EndDisabled();
    tip("Redo (Ctrl+Y or Ctrl+Shift+Z)");
    tb.next(icon_btn_w(IC_CLEAR, "Clear lane"));
    ImGui::BeginDisabled(!can_edit || is_vel || L.empty() || (is_tempo && L.size() <= 1));
    if (IconButton("clearlane", IC_CLEAR, "Clear lane")) {
        if (is_tempo) { s.push_tempo_undo();  s.tempo_apply(std::vector<TempoPoint>{ g_tempo[0] }); }   // every tempo change goes, the start tempo stays
        else          { s.push_ctl_undo(s.channel);  L.clear(); }
        drag = 0;
    }
    ImGui::EndDisabled();
    tip(is_tempo ? "Clear lane: remove every tempo change (the starting tempo stays). Undo brings them back."
                 : is_vel ? "Clear lane: not for velocity, every note needs one. Draw or stamp a level over the notes instead."
                          : "Clear lane: remove every point of this lane on this channel (Undo brings them back).");
    tb.sep(label_icon_w(IC_SNAP, "Snap:") + ImGui::GetStyle().ItemSpacing.x + 70.0f);
    LabelIcon(IC_SNAP, "Snap:", "Snap: the grid that drawn points snap to (shared with the piano roll).");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    ImGui::Combo("##ctlsnap", &snap_idx, SNAP_NAMES, IM_ARRAYSIZE(SNAP_NAMES));
    tip("Grid for the points you draw (shared with the piano roll; 1/32 is the finest, Off = one point per pixel, so zooming in draws finer). On the Velocity lane it sets how finely a shape steps.");
    tb.next(label_icon_w(IC_ZOOM, "Zoom:") + ImGui::GetStyle().ItemSpacing.x + 120.0f);
    LabelIcon(IC_ZOOM, "Zoom:", "Zoom: pixels per beat (shared with the piano roll).");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::SliderFloat("##ctlzoom", &ppb, 20.0f, 300.0f, "%.0f px/beat");
    tb.next(follow_btn_w());
    follow_button("##ctlfollow");
    {
        char note[40];
        if (!can_edit) std::snprintf(note, sizeof note, "%s", s.recording ? "locked while recording" : "locked while playing");
        else if (is_vel) std::snprintf(note, sizeof note, "%zu notes", t.notes.size());
        else           std::snprintf(note, sizeof note, "%zu points", L.size());
        tb.next(TbWrap::txt(note));
        ImGui::TextDisabled("%s", note);
    }

    // second row: the drawing tools
    static const Icon TOOL_ICONS[SHAPE_COUNT] = { IC_PENCIL, IC_LINE, IC_SINE, IC_TRIANGLE, IC_SAW, IC_RAMP, IC_SQUARE, IC_RANDOM };
    for (int i = 0; i < SHAPE_COUNT; ++i) {
        if (i) tb.next(icon_btn_w(TOOL_ICONS[i], TOOL_NAMES[i]));
        const bool on = (i == tool);
        char tid[16];  std::snprintf(tid, sizeof tid, "tool%d", i);
        if (IconButton(tid, TOOL_ICONS[i], TOOL_NAMES[i], on)) tool = i;
        tip(TOOL_HELP[i]);
    }
    const bool wave = tool >= SHAPE_SINE;
    tb.sep(TbWrap::txt("Rate:") + ImGui::GetStyle().ItemSpacing.x + 70.0f);
    ImGui::BeginDisabled(!wave);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Rate:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    ImGui::Combo("##ctlrate", &rate_idx, RATE_NAMES, IM_ARRAYSIZE(RATE_NAMES));
    ImGui::EndDisabled();
    tip("How long one cycle lasts (1/4 = one beat). Fit: one cycle over the whole drag.");
    tb.next(TbWrap::txt("Depth:") + ImGui::GetStyle().ItemSpacing.x + 90.0f);
    ImGui::BeginDisabled(!wave || lane == CTL_SUSTAIN);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Depth:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    float depth_pct = depth * 100.0f;
    if (ImGui::SliderFloat("##ctldepth", &depth_pct, 1.0f, 100.0f, "%.0f%%")) depth = depth_pct / 100.0f;
    ImGui::EndDisabled();
    tip("How far the wave swings around the height you press at (100% = half the lane each way).");
    tb.next(icon_btn_w(IC_HELP, "(?)"));
    IconButton("##tbhelp", IC_HELP, "(?)");
    if (ImGui::IsItemHovered())
        WrappedTooltip("%s lane %s. Zoom and scroll are shared with the piano roll.\n"
                          "Left-drag on empty space: draw with the chosen tool (replaces what it covers)\n"
                          "Pencil: a click adds one point; drag a point to move it\n"
                          "Shapes: press where the wave should be centred, drag right for its length\n"
                          "Right-click or right-drag: erase points\n"
                          "Sustain is drawn as bars: drag to add a bar, right-drag to cut one\n"
                          "Bend and Pan snap to the centre (hold Alt for free values)\n"
                          "Click or drag on the ruler: set the start position\n"
                          "Right-drag on the ruler: mark the loop region; right-click on the ruler clears it\n"
                          "Velocity lane: one bar per note. Drag a bar to set it (selected notes move together), Pencil: drag over empty space\n"
                          "to set the notes you pass; a shape stamps its curve over the notes it covers. Ctrl+Z is the notes' undo\n"
                          "Wheel: scroll sideways. Ctrl+wheel: zoom\n"
                          "Ctrl+Z / Ctrl+Y: undo / redo controller edits\n"
                          "Recording writes into these lanes when you stop (pad, pedal, volume and pan knobs).\n"
                          "Tempo: one lane for the whole song, 10-400 BPM in half steps; the point at the start can only move up and down.",
                          is_tempo ? "Whole song," : (ch_text(s, s.channel) + ",").c_str(), info.name);

    // ---- canvas ----
    const int64_t cur_tick = frames_to_ticks(g_song_pos.load());
    const int64_t total_ticks = canvas_ticks(t, running, cur_tick, ppb / PPQ);
    const float key_w = roll_key_w();
    roll_view_bar(s, ppb, total_ticks, cur_tick, key_w);
    const float tick_px = ppb / PPQ;
    const float canvas_w = key_w + total_ticks * tick_px;

    static bool tp_open = true;                            // Tempo lane: the list of tempo points under the graph
    float tp_h = 0.0f, bottom_h = 0.0f;
    if (is_tempo) {
        tp_h = ImGui::GetFrameHeightWithSpacing() * 7.0f;
        bottom_h = ImGui::GetFrameHeightWithSpacing() + (tp_open ? tp_h + ImGui::GetStyle().ItemSpacing.y : 0.0f);
    }
    if (g_view_req_x >= 0.0f) { ImGui::SetNextWindowScroll(ImVec2(g_view_req_x, -1.0f));  g_view_req_x = -1.0f; }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool child_ok = ImGui::BeginChild("##ctl", ImVec2(0, -bottom_h), ImGuiChildFlags_Borders,
                                            ImGuiWindowFlags_NoScrollWithMouse);                // no horizontal scroll bar: the view bar scrolls
    ImGui::PopStyleVar();
    if (!child_ok) { ImGui::EndChild(); return; }
    g_roll_view_w = ImGui::GetContentRegionAvail().x - key_w;
    if (ImGui::IsWindowAppearing()) { ImGui::SetScrollX(g_roll_scroll_x);  g_follow_expect = -1.0f; }

    const float canvas_h = std::max(120.0f, ImGui::GetWindowHeight() - 2.0f);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##ctlcanvas", ImVec2(canvas_w, canvas_h), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();

    const ImVec2 view_min(origin.x + ImGui::GetScrollX(), origin.y);
    const ImVec2 view_max(view_min.x + ImGui::GetWindowWidth(), origin.y + canvas_h);
    const float x_tick0 = origin.x + key_w;
    const float x_l = view_min.x + key_w;
    const float x_r = std::min(view_max.x, origin.x + canvas_w);
    const float gy0 = origin.y + ROLL_RULER_H + 8.0f, gy1 = origin.y + canvas_h - 8.0f;       // graph top (max) and bottom (0)
    auto y_of = [&](int v) { return gy1 - (float)v / (float)info.vmax * (gy1 - gy0); };
    auto v_of = [&](float y) { return std::clamp((int)std::lround((gy1 - y) / (gy1 - gy0) * (float)info.vmax), 0, info.vmax); };

    const ImVec2 mp = ImGui::GetMousePos();
    const int64_t m_tick = (int64_t)std::floor((mp.x - x_tick0) / tick_px);
    const bool in_area  = hovered && mp.x > x_l && mp.y > origin.y + ROLL_RULER_H;
    const bool in_mrow  = in_marker_row(mp, origin.y, x_l, hovered);
    const bool in_ruler = hovered && mp.x > x_l && mp.y >= origin.y && mp.y < origin.y + ROLL_RULER_H && !in_mrow;
    if (in_ruler) ui_hint("Ruler: click or drag = start position (jumps while playing) | double-click = time signature from that bar | right-drag = loop region, right-click clears it | Ctrl+wheel zooms");
    else if (in_area && is_vel) ui_hint("Velocity: drag a bar to set that note (selected notes move together) | Pencil: drag over empty space to set the notes you pass | a shape stamps its curve over the notes it covers");
    else if (in_area) ui_hint(lane == CTL_SUSTAIN ? "Sustain: drag to draw an On bar | right-drag removes it | Ctrl+wheel zooms"
                                                  : "Drag to draw (or stamp the shape) | drag a point to move it | right-drag erases | Alt = no snap to centre | Ctrl+wheel zooms");
    int m_val = v_of(mp.y);                                                // what drawing here would write
    if (info.center >= 0 && !io.KeyAlt && std::abs(m_val - info.center) <= info.vmax / 50) m_val = info.center;

    if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f)
        ppb = std::clamp(ppb * (io.MouseWheel > 0 ? 1.15f : 1.0f / 1.15f), 20.0f, 300.0f);
    else if (hovered && io.MouseWheel != 0.0f) {
        follow_user_scrolled();
        ImGui::SetScrollX(std::max(0.0f, ImGui::GetScrollX() - io.MouseWheel * 3.0f * ppb));
    }

    // a point under the mouse (value lanes only)
    int hit = -1;
    if (in_area && lane != CTL_SUSTAIN && drag == 0 && tool == SHAPE_PENCIL) {
        float best = 1.0e9f;
        for (int i = 0; i < (int)L.size(); ++i) {
            const float ex = x_tick0 + L[i].tick * tick_px, ey = y_of(L[i].value);
            if (ex < mp.x - 8.0f) continue;
            if (ex > mp.x + 8.0f) break;
            const float d = std::fabs(ex - mp.x) + std::fabs(ey - mp.y);
            if (std::fabs(ey - mp.y) <= 8.0f && d < best) { best = d; hit = i; }
        }
    }

    // ---- autoscroll while dragging near the left / right edge ----
    if ((drag != 0 || seek_drag) && (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f) || ImGui::IsMouseDragging(ImGuiMouseButton_Right, 3.0f))) {
        const float zone = 28.0f, max_speed = 900.0f;
        float tx = 0.0f;
        if (mp.x < x_l + zone) tx = -std::min(1.0f, (x_l + zone - mp.x) / zone);
        else if (mp.x > view_max.x - zone) tx = std::min(1.0f, (mp.x - (view_max.x - zone)) / zone);
        if (tx != 0.0f) { follow_user_scrolled();  ImGui::SetScrollX(std::max(0.0f, ImGui::GetScrollX() + tx * max_speed * io.DeltaTime)); }
    }

    // ---- seeking on the ruler ----
    if (hovered && mp.x > x_l && mp.y >= origin.y && mp.y < origin.y + ROLL_RULER_H && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) ruler_hover_tip(m_tick, SNAP_TICKS[snap_idx]);
    if (in_ruler) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (in_ruler && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !s.recording) seek_drag = true;
    if (seek_drag) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !s.recording) {
            const int64_t tk = snap_round(m_tick, SNAP_TICKS[snap_idx]);
            if (tk != s.play_from || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { s.seek(tk);  g_follow_paused = false; }
        } else seek_drag = false;
    }
    if (in_ruler && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !s.recording && !g_transport_running.load()) g_ts_edit_bar = g_tsmap.pos(g_tsmap.bar_start(std::max<int64_t>(0, m_tick))).bar;   // double-click: time signature from this bar
    loop_ruler_mouse(s, in_ruler, m_tick);
    marker_ruler_ui(s, in_mrow, mp, x_tick0, tick_px, m_tick);

    // ---- editing ----
    auto commit = [&](std::vector<CtlEvent>&& nl) {                        // store a new lane; the first real change saves the undo step
        if (nl.size() == L.size() && std::equal(nl.begin(), nl.end(), L.begin(), [](const CtlEvent& a, const CtlEvent& b) { return a.tick == b.tick && a.value == b.value; })) return;
        if (!pushed) { if (is_tempo) s.push_tempo_undo(); else s.push_ctl_undo(s.channel);  pushed = true; }
        L = std::move(nl);
        if (is_tempo) {                                                    // the lane is the tempo map: write it back
            s.tempo_apply(lane_to_tempo(L, g_tempo));
            L = tempo_to_lane(g_tempo);
        }
    };
    const int64_t tol = (int64_t)std::ceil(6.0f / tick_px);                // erasing reaches a few pixels either side of the mouse
    int vhit = -1;                                                         // Velocity lane: the bar under the mouse (nearest start within a few pixels)
    static int64_t v_sa = 0, v_sb = 0;                                     // Velocity lane: the range a shape drag covers (drawn as a band)
    if (is_vel) {
        if (drag != 5 || !can_edit || !ImGui::IsMouseDown(ImGuiMouseButton_Left) || vgrab >= (int)t.notes.size() || (vshape && vall.size() != t.notes.size())) {
            vgrab = -1;  vpaint = false;  vshape = false;
            if (drag == 5) drag = 0;
        }
        if (can_edit && in_area && drag == 0 && tool == SHAPE_PENCIL) {
            float best = 1.0e9f;
            for (int i = 0; i < (int)t.notes.size(); ++i) {
                const NoteEvent& n = t.notes[i];
                const float dx = std::fabs(std::floor(x_tick0 + n.start * tick_px) + 0.5f - mp.x);
                if (dx > 4.5f) continue;
                const float score = dx * 100.0f + std::fabs(y_of(n.velocity) - mp.y) * 0.1f;
                if (score <= best) { best = score;  vhit = i; }
            }
        }
        if (can_edit && in_area && (vhit >= 0 || vgrab >= 0)) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if (can_edit && in_area && drag == 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            drag = 5;  drag_lane = lane;  drag_ch = s.channel;  pushed = false;
            if (tool != SHAPE_PENCIL) {
                vshape = true;  shape_a = std::max<int64_t>(0, snap_round(m_tick, cstep));  shape_v0 = std::max(1, m_val);
                shape_seed = (unsigned)(ImGui::GetTime() * 1000.0) | 1u;
                vall.clear();
                for (const NoteEvent& n : t.notes) vall.push_back(n.velocity);
                v_sa = v_sb = shape_a;
            } else if (vhit >= 0) {
                vgrab = vhit;  vgrab_v0 = t.notes[vhit].velocity;
                vidx.clear();  vorig.clear();
                if (t.notes[vhit].selected) {
                    for (int i = 0; i < (int)t.notes.size(); ++i) if (t.notes[i].selected) { vidx.push_back(i);  vorig.push_back(t.notes[i].velocity); }
                } else { vidx.push_back(vhit);  vorig.push_back(t.notes[vhit].velocity); }
            } else { vpaint = true;  vlast_x = mp.x; }
        }
        if (vgrab >= 0) {
            const int v = std::max(1, v_of(mp.y)), delta = v - vgrab_v0;
            bool changed = false;
            for (size_t k = 0; k < vidx.size(); ++k)
                if (std::clamp(vorig[k] + delta, 1, 127) != t.notes[vidx[k]].velocity) { changed = true;  break; }
            if (changed) {
                if (!pushed) { s.push_undo(s.channel);  pushed = true; }
                for (size_t k = 0; k < vidx.size(); ++k) t.notes[vidx[k]].velocity = std::clamp(vorig[k] + delta, 1, 127);
            }
            ImGui::SetTooltip("%d", t.notes[vgrab].velocity);
        } else if (vpaint) {
            const int v = std::max(1, v_of(mp.y));
            const float a = std::min(vlast_x, mp.x) - 2.0f, b = std::max(vlast_x, mp.x) + 2.0f;
            for (NoteEvent& n : t.notes) {
                const float x = std::floor(x_tick0 + n.start * tick_px) + 0.5f;
                if (x < a || x > b || n.velocity == v) continue;
                if (!pushed) { s.push_undo(s.channel);  pushed = true; }
                n.velocity = v;
            }
            vlast_x = mp.x;
            ImGui::SetTooltip("%d", v);
        } else if (vshape) {
            const int64_t tk = std::max<int64_t>(0, snap_round(m_tick, cstep));
            ShapeParams sp;
            sp.shape = tool;  sp.vmax = 127;  sp.depth = depth;  sp.step = cstep;  sp.seed = shape_seed;
            sp.cycle = RATE_TICKS[rate_idx];
            const int64_t lo = std::min(shape_a, tk), hi = std::max(shape_a, tk);
            sp.a = lo;  sp.b = hi;
            if (tool == SHAPE_LINE) {
                sp.v0 = tk >= shape_a ? shape_v0 : std::max(1, m_val);
                sp.v1 = tk >= shape_a ? std::max(1, m_val) : shape_v0;
            } else {
                sp.v0 = shape_v0;
                if (hi - lo < cstep) sp.b = sp.a + (sp.cycle > 0 ? sp.cycle : PPQ);      // a click stamps one cycle
            }
            v_sa = sp.a;  v_sb = sp.b;
            const std::map<int64_t, int> pts = ctl_shape_points(sp);
            std::vector<int> nv = vall;                                    // every note back to what it was, then the shape over the notes it covers
            if (!pts.empty() && vall.size() == t.notes.size()) {
                for (size_t i = 0; i < t.notes.size(); ++i) {
                    const int64_t st = t.notes[i].start;
                    if (st < sp.a || st > sp.b || (tool != SHAPE_LINE && st == sp.b)) continue;
                    auto it = pts.upper_bound(st);
                    if (it != pts.begin()) --it;                           // the last point at or before the note (the first one, if none)
                    nv[i] = std::clamp(it->second, 1, 127);
                }
            }
            bool changed = false;
            for (size_t i = 0; i < nv.size() && i < t.notes.size(); ++i) if (t.notes[i].velocity != nv[i]) { changed = true;  break; }
            if (changed) {
                if (!pushed) { s.push_undo(s.channel);  pushed = true; }
                for (size_t i = 0; i < nv.size() && i < t.notes.size(); ++i) t.notes[i].velocity = nv[i];
            }
        }
    } else if (can_edit) {
        if (in_area && drag == 0) {
            if (hit >= 0) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            const bool lc = ImGui::IsMouseClicked(ImGuiMouseButton_Left), rc = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
            if (lc || rc) {
                drag_lane = lane;  drag_ch = s.channel;  pushed = false;  orig = L;
                const int64_t tk = std::max<int64_t>(0, snap_round(m_tick, cstep));
                if (rc) {
                    drag = 2;  anchor = last_t = std::max<int64_t>(0, m_tick);  sweep_lo = sweep_hi = anchor;
                } else if (hit >= 0) {
                    drag = 3;  move_i = (size_t)hit;
                } else if (tool != SHAPE_PENCIL && (lane != CTL_SUSTAIN || tool == SHAPE_SQUARE)) {
                    drag = 4;  shape_a = tk;  shape_v0 = m_val;  shape_seed = (unsigned)(ImGui::GetTime() * 1000.0) | 1u;
                } else if (lane == CTL_SUSTAIN) {
                    drag = 1;  anchor = last_t = tk;
                } else {
                    drag = 1;  anchor = last_t = tk;  drawn.clear();  drawn[tk] = m_val;  last_v = m_val;  sweep_lo = sweep_hi = tk;
                }
            }
        }
        if (drag == 1) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) drag = 0;
            else {
                const int64_t tk = std::max<int64_t>(0, snap_round(m_tick, cstep));
                if (lane == CTL_SUSTAIN) {
                    std::vector<CtlEvent> nl = orig;
                    const int64_t a = std::min(anchor, tk), b = std::max(anchor, tk);
                    ctl_set_state(nl, a, b > a ? b : a + cstep, 127, 0);
                    commit(std::move(nl));
                } else {
                    if (tk != last_t) {                                    // fill the ticks the mouse skipped, on a straight line
                        const int dir = tk > last_t ? 1 : -1;
                        const int64_t n = std::llabs(tk - last_t) / cstep;
                        for (int64_t i = 1; i <= n; ++i) {
                            const int64_t k = last_t + dir * i * cstep;
                            drawn[k] = (int)std::lround(last_v + (double)(m_val - last_v) * (double)i / (double)n);
                        }
                        last_t = tk;
                    }
                    drawn[tk] = m_val;
                    last_v = m_val;
                    sweep_lo = std::min(sweep_lo, drawn.begin()->first);
                    sweep_hi = std::max(sweep_hi, drawn.rbegin()->first);
                    commit(ctl_replace_range(orig, sweep_lo, sweep_hi, drawn));
                }
            }
        } else if (drag == 2) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Right)) drag = 0;
            else {
                const int64_t mt = std::max<int64_t>(0, m_tick);
                sweep_lo = std::min(sweep_lo, mt);  sweep_hi = std::max(sweep_hi, mt);
                std::vector<CtlEvent> nl = orig;
                if (lane == CTL_SUSTAIN) ctl_set_state(nl, sweep_lo, sweep_hi > sweep_lo ? sweep_hi : sweep_lo + cstep, 0, 0);
                else ctl_erase_range(nl, sweep_lo - tol, sweep_hi + tol);
                commit(std::move(nl));
            }
        } else if (drag == 4) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) drag = 0;
            else {
                const int64_t tk = std::max<int64_t>(0, snap_round(m_tick, cstep));
                ShapeParams sp;
                sp.shape = tool;  sp.vmax = info.vmax;  sp.depth = depth;  sp.step = cstep;  sp.seed = shape_seed;
                sp.onoff = (lane == CTL_SUSTAIN);
                sp.cycle = RATE_TICKS[rate_idx];
                const int64_t lo = std::min(shape_a, tk), hi = std::max(shape_a, tk);
                sp.a = lo;  sp.b = hi;
                if (tool == SHAPE_LINE) {                                  // ends are where the mouse went down and where it is now
                    sp.v0 = tk >= shape_a ? shape_v0 : m_val;
                    sp.v1 = tk >= shape_a ? m_val : shape_v0;
                } else {
                    sp.v0 = shape_v0;
                    if (hi - lo < cstep) sp.b = sp.a + (sp.cycle > 0 ? sp.cycle : PPQ);      // a click stamps one cycle
                    sp.close = ctl_value_before(orig, sp.a, ctl_initial(s, s.channel, lane)); // back to what it was before
                }
                if (tool == SHAPE_LINE && sp.b <= sp.a) sp.b = sp.a;       // a click makes nothing
                const std::map<int64_t, int> pts = ctl_shape_points(sp);
                if (!pts.empty()) commit(ctl_replace_range(orig, sp.a, sp.b, pts));
            }
        } else if (drag == 3) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) drag = 0;
            else {
                std::vector<CtlEvent> nl = orig;
                ctl_move(nl, move_i, is_tempo && move_i == 0 ? 0 : snap_round(m_tick, cstep), m_val);   // the start tempo stays at tick 0
                commit(std::move(nl));
            }
        }
    } else drag = 0;

    // ---- draw: background, guides, grid ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(x_l, origin.y + ROLL_RULER_H), ImVec2(x_r, origin.y + canvas_h), IM_COL32(26, 26, 30, 255));
    for (int q = 0; q <= 4; ++q) {
        const int v = is_vel ? (q == 4 ? 127 : q * 32) : info.vmax * q / 4;
        const float y = std::floor(y_of(v));
        dl->AddLine(ImVec2(x_l, y), ImVec2(x_r, y), IM_COL32(48, 48, 56, 255));
    }
    if (info.center >= 0) {
        const float y = std::floor(y_of(info.center));
        dl->AddLine(ImVec2(x_l, y), ImVec2(x_r, y), IM_COL32(100, 100, 115, 255));
    }
    int grid = std::max(SNAP_TICKS[snap_idx], 1);
    const int64_t t_first = std::max<int64_t>(0, (int64_t)std::floor((x_l - x_tick0) / tick_px));
    const int64_t t_last  = std::min<int64_t>(total_ticks, (int64_t)std::ceil((x_r - x_tick0) / tick_px));
    draw_grid_lines(dl, t_first, t_last, grid, tick_px, x_tick0, origin.y + ROLL_RULER_H, origin.y + canvas_h);

    // ---- draw: the lane ----
    dl->PushClipRect(ImVec2(x_l, origin.y + ROLL_RULER_H), ImVec2(x_r, origin.y + canvas_h), true);
    const ImU32 col = info.color;
    const ImU32 col_fill = (col & 0x00FFFFFF) | (60u << 24);
    const ImU32 col_dim  = (col & 0x00FFFFFF) | (110u << 24);
    // first event that matters: the last one before the view (it sets the level the view starts at)
    size_t i0 = std::lower_bound(L.begin(), L.end(), t_first, [](const CtlEvent& e, int64_t tk) { return e.tick < tk; }) - L.begin();
    if (i0 > 0) --i0;
    if (is_vel) {
        const float hue = (float)s.channel / 16.0f;                        // the channel's colour, like the piano roll
        if (drag == 5 && vshape && v_sb > v_sa)                            // the range a shape is stamping over
            dl->AddRectFilled(ImVec2(x_tick0 + v_sa * tick_px, gy0), ImVec2(x_tick0 + v_sb * tick_px, gy1), IM_COL32(255, 255, 255, 22));
        for (int pass = 0; pass < 2; ++pass)                               // selected bars on top
            for (int i = 0; i < (int)t.notes.size(); ++i) {
                const NoteEvent& n = t.notes[i];
                if (n.selected != (pass == 1)) continue;
                const float x = std::floor(x_tick0 + n.start * tick_px);
                if (x < x_l - 4.0f || x > x_r + 4.0f) continue;
                const float y = std::floor(y_of(n.velocity));
                const bool active = i == vhit || (vgrab >= 0 && std::find(vidx.begin(), vidx.end(), i) != vidx.end());
                ImU32 c = ImColor::HSV(hue, 0.80f, 0.55f + 0.45f * n.velocity / 127.0f);
                if (n.selected) c = n.pasted ? ImColor::HSV(0.38f, 0.55f, 1.0f) : ImColor::HSV(hue, 0.4f, 1.0f);
                if (active) c = IM_COL32(255, 255, 255, 255);
                dl->AddRectFilled(ImVec2(x - 1.0f, y), ImVec2(x + 2.0f, gy1), c & 0xDDFFFFFF);          // stem
                dl->AddRectFilled(ImVec2(x - 3.0f, y - 1.0f), ImVec2(x + 4.0f, y + 3.0f), c);           // head
            }
        if (t.notes.empty())
            dl->AddText(ImVec2(x_l + 8.0f, gy0 + 4.0f), IM_COL32(150, 150, 165, 200), "No notes on this channel yet: add some in the piano roll or the rack");
    } else if (lane == CTL_SUSTAIN) {
        bool on = i0 < L.size() && L[i0].tick < t_first ? L[i0].value >= 64 : false;
        float x_on = x_l;
        for (size_t i = (i0 < L.size() && L[i0].tick < t_first) ? i0 + 1 : i0; i <= L.size(); ++i) {
            const bool end = (i == L.size());
            const float x = end ? x_r : x_tick0 + L[i].tick * tick_px;
            if (!end && x > x_r) { if (on) dl->AddRectFilled(ImVec2(x_on, gy0), ImVec2(x_r, gy1), col_fill); on = false; break; }
            const bool v = end ? on : L[i].value >= 64;
            if (!on && v) { x_on = x; on = true; }
            else if (on && !v) {
                dl->AddRectFilled(ImVec2(x_on, gy0), ImVec2(x, gy1), col_fill);
                dl->AddRect(ImVec2(x_on, gy0), ImVec2(x, gy1), col, 3.0f);
                on = false;
            }
            if (end && on) { dl->AddRectFilled(ImVec2(x_on, gy0), ImVec2(x_r, gy1), col_fill); dl->AddRect(ImVec2(x_on, gy0), ImVec2(x_r + 4.0f, gy1), col, 3.0f); }
        }
        if (L.empty() && s.ch[s.channel].sustain)
            dl->AddText(ImVec2(x_l + 8.0f, gy0 + 4.0f), IM_COL32(190, 130, 255, 200), "Sustain button is latched on: the pedal is down for the whole song");
    } else {
        const float base = info.center >= 0 ? y_of(info.center) : gy1;
        const int init = ctl_initial(s, s.channel, lane);
        float px = x_tick0, py = y_of(init);                               // where the path is now
        bool open = (L.empty() || L.front().tick > 0);
        if (i0 < L.size() && L[i0].tick < t_first) { px = x_l; py = y_of(L[i0].value); open = false; ++i0; }
        auto seg = [&](float x1, float y_level, bool dim) {                // horizontal piece from px to x1 at py, with its fill
            const float a = std::max(px, x_l), b = std::min(x1, x_r);
            if (b > a) {
                dl->AddRectFilled(ImVec2(a, std::min(py, base)), ImVec2(b, std::max(py, base)), col_fill);
                dl->AddLine(ImVec2(a, py), ImVec2(b, py), dim ? col_dim : col, 2.0f);
            }
            (void)y_level;
        };
        for (size_t i = i0; i < L.size(); ++i) {
            const float x = x_tick0 + L[i].tick * tick_px, y = y_of(L[i].value);
            if (x > x_r + 40.0f) { seg(x_r, py, open); px = x_r; i = L.size(); break; }
            seg(x, py, open);
            if (x >= x_l && x <= x_r) dl->AddLine(ImVec2(x, py), ImVec2(x, y), col, 2.0f);
            px = x;  py = y;  open = false;
        }
        seg(x_r, py, open);
        for (size_t i = i0; i < L.size(); ++i) {                           // the points
            const float x = x_tick0 + L[i].tick * tick_px;
            if (x < x_l - 6.0f) continue;
            if (x > x_r + 6.0f) break;
            const bool hot = ((int)i == hit) || (drag == 3 && i == move_i);
            dl->AddCircleFilled(ImVec2(x, y_of(L[i].value)), hot ? 5.5f : 3.5f, hot ? IM_COL32(255, 255, 255, 255) : col);
            dl->AddCircle(ImVec2(x, y_of(L[i].value)), hot ? 5.5f : 3.5f, IM_COL32(15, 15, 18, 255));
        }
    }
    // a ghost of what a click would write
    if (can_edit && in_area && drag == 0 && hit < 0 && lane != CTL_SUSTAIN && !is_vel && tool == SHAPE_PENCIL) {
        const float gx = x_tick0 + std::max<int64_t>(0, snap_round(m_tick, cstep)) * tick_px;
        dl->AddCircle(ImVec2(gx, y_of(m_val)), 4.5f, IM_COL32(255, 255, 255, 150), 0, 1.5f);
    }
    dl->PopClipRect();

    if (can_edit && in_area && drag == 0) {                                // tooltip: where, and what is there
        char vb[24], bb[64];
        const int shown = is_vel ? (vhit >= 0 ? t.notes[vhit].velocity : std::max(1, m_val))
                        : hit >= 0 ? L[hit].value : lane == CTL_SUSTAIN ? ctl_value_at(L, m_tick, ctl_initial(s, s.channel, lane)) : m_val;
        ctl_format(lane, shown, s.cur().bend_range, vb, sizeof vb);
        const int64_t tk = std::max<int64_t>(0, is_vel ? (vhit >= 0 ? t.notes[vhit].start : m_tick) : hit >= 0 ? L[hit].tick : m_tick);
        std::snprintf(bb, sizeof bb, "%s  bar %s", vb, ts_pos_name(tk).c_str());
        ImGui::SetTooltip("%s", bb);
    }

    draw_marker_lines(dl, s, x_tick0, tick_px, x_l, x_r, origin.y + ROLL_RULER_H, origin.y + canvas_h);
    draw_loop_band(dl, s, false, x_tick0, tick_px, x_l, x_r, origin.y + ROLL_RULER_H, origin.y + canvas_h);

    // ---- start position and playhead ----
    if (s.play_from > 0) {
        const float x = x_tick0 + s.play_from * tick_px;
        dl->AddLine(ImVec2(x, origin.y + ROLL_RULER_H), ImVec2(x, origin.y + canvas_h), IM_COL32(90, 170, 255, 200), 1.0f);
    }
    if (running) {
        const float x = playhead_x(x_tick0, x_l, tick_px, cur_tick, ImGui::GetScrollX(), view_lane_w(key_w), key_w);
        dl->AddLine(ImVec2(x, view_min.y), ImVec2(x, view_max.y), IM_COL32(230, 70, 60, 255), 2.0f);
        follow_scroll(tick_px, key_w, cur_tick);
    }

    // ---- ruler ----
    dl->PushClipRect(ImVec2(x_l, view_min.y), ImVec2(view_max.x, view_min.y + ROLL_RULER_H), true);
    dl->AddRectFilled(ImVec2(x_l, view_min.y), ImVec2(view_max.x, view_min.y + ROLL_RULER_H), IM_COL32(30, 30, 36, 255));
    draw_loop_band(dl, s, true, x_tick0, tick_px, x_l, x_r, view_min.y, view_min.y + ROLL_RULER_H);
    draw_marker_flags(dl, s, x_tick0, tick_px, x_l, x_r, view_min.y);
    draw_bar_numbers(dl, t_first, t_last, tick_px, x_tick0, view_min.y);
    for (const TempoPoint& tp : g_tempo) {
        const float x = std::floor(x_tick0 + tp.tick * tick_px);
        if (x < x_l - 60.0f || x > x_r) continue;
        char b[16];  std::snprintf(b, sizeof b, "%.4g", tp.bpm);
        dl->AddLine(ImVec2(x, view_min.y), ImVec2(x, view_min.y + ROLL_RULER_H), IM_COL32(255, 160, 60, 255), 2.0f);
        dl->AddText(ImVec2(x + tempo_label_dx(tp.tick), view_min.y + 2.0f), IM_COL32(255, 170, 70, 255), b);
    }
    {
        const float x = x_tick0 + s.play_from * tick_px, y = view_min.y + ROLL_RULER_H;
        dl->AddTriangleFilled(ImVec2(x - 5.0f, y - 10.0f), ImVec2(x + 5.0f, y - 10.0f), ImVec2(x, y - 1.0f), IM_COL32(90, 170, 255, 255));
    }
    dl->PopClipRect();

    // ---- fixed label column on the left: the lane's scale ----
    dl->PushClipRect(view_min, ImVec2(x_l, view_max.y), true);
    dl->AddRectFilled(view_min, ImVec2(x_l, view_max.y), IM_COL32(30, 30, 36, 255));
    {
        const int bend_range = s.cur().bend_range;
        auto label = [&](int v, float y) {
            char b[24];  ctl_format(lane, v, bend_range, b, sizeof b, true);
            const float w = ImGui::CalcTextSize(b).x;
            dl->AddText(ImVec2(x_l - 6.0f - w, std::clamp(y - ImGui::GetTextLineHeight() * 0.5f, gy0 - 6.0f, gy1 - ImGui::GetTextLineHeight() + 6.0f)), IM_COL32(190, 190, 200, 255), b);
        };
        if (lane == CTL_SUSTAIN) { label(127, gy0 + 8.0f); label(0, gy1 - 8.0f); }
        else {
            label(info.vmax, y_of(info.vmax));
            const int mid = info.center >= 0 ? info.center : is_vel ? 64 : info.vmax / 2;
            label(mid, y_of(mid));
            label(0, y_of(0));
        }
        dl->AddText(ImVec2(view_min.x + 4.0f, view_min.y + 3.0f), col, info.name);
    }
    dl->PopClipRect();
    dl->AddRectFilled(view_min, ImVec2(x_l, view_min.y + ROLL_RULER_H), IM_COL32(30, 30, 36, 255));
    dl->AddText(ImVec2(view_min.x + 4.0f, view_min.y + 3.0f), col, info.name);

    g_roll_scroll_x = ImGui::GetScrollX();
    ImGui::EndChild();

    if (is_tempo) {
        if (icon_available(IC_TEMPO_POINTS)) { if (IconButton("tempopts", IC_TEMPO_POINTS, "Tempo points", tp_open)) tp_open = !tp_open; }
        else ImGui::Checkbox("Tempo points", &tp_open);
        tip("The exact tempo changes of the song as a list: edit the BPM, remove a change, or add one at a bar and beat.");
        if (tp_open) draw_tempo_panel(s, tp_h);
    }
}

// ---------------------------------------------------------------- project tab (in-app file browser)

static ImGui::FileBrowser fb_open(ImGuiFileBrowserFlags_CloseOnEsc);
static ImGui::FileBrowser fb_import(ImGuiFileBrowserFlags_CloseOnEsc);
static ImGui::FileBrowser fb_save(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir |
ImGuiFileBrowserFlags_CloseOnEsc);
static ImGui::FileBrowser fb_midi(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir |
ImGuiFileBrowserFlags_CloseOnEsc);
static ImGui::FileBrowser fb_wav(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir |
ImGuiFileBrowserFlags_CloseOnEsc);
static ImGui::FileBrowser fb_eq_import(ImGuiFileBrowserFlags_CloseOnEsc);                         // an equalizer preset file to import
static ImGui::FileBrowser fb_eq_export(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir | ImGuiFileBrowserFlags_CloseOnEsc);
static fs::path g_eq_io_dir;                                                                       // where those two open (where the last one was)
static ImGui::FileBrowser fb_pkg_save(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir | ImGuiFileBrowserFlags_CloseOnEsc);   // Export package
static ImGui::FileBrowser fb_pkg_open(ImGuiFileBrowserFlags_CloseOnEsc);                                                                         // Import package
static ImGui::FileBrowser fb_pads_save(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir | ImGuiFileBrowserFlags_CloseOnEsc);   // Presets: Save as file
static ImGui::FileBrowser fb_pads_open(ImGuiFileBrowserFlags_CloseOnEsc);                                                                         // Presets: Open file
static fs::path    g_pads_io_dir;                         // where the preset file browsers open
static std::string g_preset_current;                      // the preset loaded or saved last (marked in the Presets list)
static std::string g_pads_export_name;                    // the preset the file browser saves ("" = the pads as they are now)
enum SaveKind { SAVE_PROJECT, SAVE_MIDI, SAVE_WAV, SAVE_EQ, SAVE_PACKAGE, SAVE_PADS };
static pkg::Job g_pkg;                                    // the package being made or opened (a background thread; the box is drawn in package_poll)
static bool     g_pkg_open_popup = false;
static bool     pending_pkg = false;                      // the "Discard changes?" box is for opening a package

static fs::path pending_path;             // a save target that already exists, waiting for "Replace?"
static bool     pending_new  = false;     // ... or "New" is what waits for it
static ImGui::FileBrowser fb_sample(ImGuiFileBrowserFlags_CloseOnEsc);       // the sample for a pad
static int      g_sample_bank = 0, g_sample_idx = 0;                          // the pad it is for
static fs::path g_sample_dir;                                                 // where the browser opens (where the last sample came from)
static std::string g_drop_path;                                               // a file dropped on the window, waiting for the Pads tab
static int      g_drop_x = 0, g_drop_y = 0;
static int      g_pads_frame = -1;                                            // the frame the Pads tab was drawn in
void ui_file_dropped(const std::string& path, int x, int y) { g_drop_path = path;  g_drop_x = x;  g_drop_y = y; }

static bool sample_extension_ok(const fs::path& p) {
    std::string e = p.extension().string();
    for (char& c : e) c = (char)std::tolower((unsigned char)c);
    return e == ".wav" || e == ".flac" || e == ".mp3";
}

// Puts the file on a pad as a sample (the pad keeps its mode / start / volume when it already was a sample pad) and loads it now.
static void apply_pad_sample(Synth& s, int bank, int idx, const fs::path& p, bool quiet = false) {
    Pad& pd = s.pads.pad[bank][idx];
    if (pd.type != PAD_SAMPLE) { pd = Pad{};  pd.type = PAD_SAMPLE; }
    pd.path = p.string();
    g_sample_dir = p.parent_path();
    audio_sample_set_sends(bank * PAD_COUNT + idx, pd.send_rev, pd.send_cho);
    std::string msg;  double secs = 0.0;
    const int st = audio_sample_ensure(bank * PAD_COUNT + idx, pd.path, &msg, &secs);
    char t[200];
    if (quiet && st != 2) return;                                                  // Collect samples: one summary at the end
    if (st == 2) ui_toast(msg, true);
    else if (!msg.empty()) ui_toast(msg, false);                                  // a warning (cut at 120 s)
    else { std::snprintf(t, sizeof t, "Pad %d, bank %c: %s (%.1f s)", idx + 1, 'A' + bank, p.filename().string().c_str(), secs);  ui_toast(t, false); }
}

// The samples folder: a file for a pad is copied into ~/AverageSynthSoftware/samples/ first (a background copy, with a progress box when it
// takes more than a moment), and the pad uses the copy. A file that already is in the folder, or the setting being off, uses the file as it is.
static smpdir::Copier g_copy;
static double g_copy_t0 = 0.0;
static bool   g_copy_popup = false;

void ui_sample_copy_shutdown() { g_copy.cancel();  g_copy.join(); }

static void set_pad_sample(Synth& s, int bank, int idx, const fs::path& p) {
    g_sample_dir = p.parent_path();
    if (!g_prefs.smp_copy || smpdir::inside(p)) { apply_pad_sample(s, bank, idx, p);  return; }
    std::string err;
    if (g_copy.running()) { ui_toast("Still copying " + g_copy.src().filename().string() + ", try again in a moment", true);  return; }
    g_copy.finish();
    if (!g_copy.start(p, bank, idx, err)) { ui_toast(err + " - using the file where it is", true);  apply_pad_sample(s, bank, idx, p);  return; }
    g_copy_t0 = ImGui::GetTime();  g_copy_popup = false;  g_sample_copy_busy = true;
}

// Collect samples (Pads tab): every sample pad whose file is outside the samples folder gets a copy there and uses it. One file at a time through
// g_copy; a file that already has an identical copy in the folder is reused, and so is the copy of an earlier pad with the same file.
struct CollectJob {
    bool on = false, open_popup = false;
    std::vector<std::pair<int, int>> todo;          // (bank, pad) still to do
    int total = 0, copied = 0, reused = 0, missing = 0, failed = 0;
    bool cancelled = false;
};
static CollectJob g_col;

static void collect_start(Synth& s) {
    if (g_col.on) return;
    if (g_copy.running() || smpdir::dir().empty()) { ui_toast("Can't collect samples now", true);  return; }
    g_col = CollectJob();
    for (int b = 0; b < PAD_BANKS; ++b)
        for (int i = 0; i < PAD_COUNT; ++i) {
            const Pad& p = s.pads.pad[b][i];
            if (p.type == PAD_SAMPLE && !p.path.empty() && !smpdir::inside(p.path)) g_col.todo.push_back({ b, i });
        }
    g_col.total = (int)g_col.todo.size();
    if (g_col.total == 0) { ui_toast("Nothing to collect: every sample is already in the samples folder", false);  return; }
    std::reverse(g_col.todo.begin(), g_col.todo.end());                          // popped from the back, in pad order
    g_col.on = true;  g_col.open_popup = true;  g_sample_copy_busy = true;
}

static void collect_finish() {
    char t[240];
    std::string extra;
    if (g_col.missing) extra += ", " + std::to_string(g_col.missing) + " file(s) not found";
    if (g_col.failed)  extra += ", " + std::to_string(g_col.failed) + " failed";
    std::snprintf(t, sizeof t, "%s: %d copied, %d already there%s", g_col.cancelled ? "Collect cancelled" : "Samples collected", g_col.copied, g_col.reused, extra.c_str());
    ui_toast(t, g_col.failed > 0);
    g_col.on = false;  g_sample_copy_busy = false;
}

// Starts the next pad's copy (or reuses / skips); returns when a copy is running or the list is empty.
static void collect_next(Synth& s) {
    while (!g_col.todo.empty()) {
        const auto [b, i] = g_col.todo.back();
        g_col.todo.pop_back();
        const fs::path src = s.pads.pad[b][i].path;
        std::error_code ec;
        if (smpdir::inside(src)) continue;                                       // changed meanwhile
        if (!fs::is_regular_file(src, ec)) { ++g_col.missing;  continue; }
        const fs::path same = smpdir::find_identical(smpdir::dir(), src);
        if (!same.empty()) { apply_pad_sample(s, b, i, same, true);  ++g_col.reused;  continue; }
        std::string err;
        if (g_copy.start(src, b, i, err)) return;
        ++g_col.failed;
    }
}

static void collect_poll(Synth& s) {
    if (!g_col.on) return;
    if (g_col.open_popup) { ImGui::OpenPopup("Collecting samples");  g_col.open_popup = false; }
    const int st = g_copy.state();
    if (st == smpdir::Copier::DONE || st == smpdir::Copier::FAILED || st == smpdir::Copier::CANCELLED) {
        const int bank = g_copy.bank(), idx = g_copy.idx();
        const fs::path dst = g_copy.dst();
        g_copy.finish();
        if (st == smpdir::Copier::DONE)        { apply_pad_sample(s, bank, idx, dst, true);  ++g_col.copied; }
        else if (st == smpdir::Copier::FAILED) ++g_col.failed;
        else                                   { g_col.cancelled = true;  g_col.todo.clear(); }
    }
    if (g_copy.state() == smpdir::Copier::IDLE) {
        collect_next(s);
        if (g_copy.state() == smpdir::Copier::IDLE) {                            // nothing left
            if (ImGui::BeginPopupModal("Collecting samples", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) { ImGui::CloseCurrentPopup();  ImGui::EndPopup(); }
            collect_finish();
            return;
        }
    }
    const ImVec2 c = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(c, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Collecting samples", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        const int done = g_col.total - (int)g_col.todo.size();
        ImGui::Text("Copying %s into the samples folder (%d of %d)", g_copy.src().filename().string().c_str(), done, g_col.total);
        ImGui::ProgressBar((float)g_copy.fraction(), ImVec2(380.0f, 0.0f));
        if (ImGui::Button("Cancel")) g_copy.cancel();
        ImGui::EndPopup();
    }
}

static void open_project(Synth& s, const fs::path& p);

// Makes `np` the pad layout (what is switched on, the bank and the channel stay as they are) and loads its samples.
static void apply_pad_set(Synth& s, PadSet np) {
    np.enabled = s.pads.enabled;  np.bank = s.pads.bank;  np.channel = s.pads.channel;
    for (int slot = 0; slot < PAD_BANKS * PAD_COUNT; ++slot) audio_sample_ensure(slot, "");
    s.pads = np;
    for (int b = 0; b < PAD_BANKS; ++b)
        for (int i = 0; i < PAD_COUNT; ++i) {
            const Pad& p = s.pads.pad[b][i];
            if (p.type != PAD_SAMPLE) continue;
            audio_sample_set_sends(b * PAD_COUNT + i, p.send_rev, p.send_cho);
            audio_sample_ensure(b * PAD_COUNT + i, p.path);
        }
}

static void start_package_import(Synth& s, const fs::path& zip) {
    (void)s;
    pkg::ImportSpec is;
    is.zip = zip;  is.projects_dir = project_dir();  is.samples_dir = smpdir::dir();
    std::string m;
    if (is.samples_dir.empty()) { ui_toast("No home folder for the samples folder", true);  return; }
    if (!g_pkg.start_import(is, m)) ui_toast(m, true);
    else { g_pkg_open_popup = true;  g_sample_copy_busy = true; }
}

// Every frame (top level): the package progress box, and what happens when it ends.
static void package_poll(Synth& s) {
    if (g_pkg.state() == pkg::Job::IDLE) return;
    if (g_pkg_open_popup) { ImGui::OpenPopup("Package");  g_pkg_open_popup = false; }
    const int st = g_pkg.state();
    const ImVec2 c = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(c, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Package", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        ImGui::Text(g_pkg.is_export() ? "Making the package: %s" : "Opening the package: %s", g_pkg.what().c_str());
        ImGui::ProgressBar((float)g_pkg.fraction(), ImVec2(380.0f, 0.0f));
        if (ImGui::Button("Cancel")) g_pkg.cancel();
        if (st != pkg::Job::RUNNING) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (st == pkg::Job::RUNNING) return;
    const bool exporting = g_pkg.is_export();
    const std::string msg = g_pkg.message();
    const pkg::ImportResult res = g_pkg.import_result();
    g_pkg.finish();  g_sample_copy_busy = false;
    if (st != pkg::Job::DONE) { ui_toast(msg, st == pkg::Job::FAILED);  return; }
    ui_toast(msg, false);
    if (exporting) return;
    apply_pad_set(s, res.pads);
    if (res.has_pads) {                                            // the package's pads are also kept as a pads preset (Pads tab > Presets)
        const std::string pn = padpreset::save_unique(res.name, res.pads);
        if (!pn.empty()) ui_toast("Pads saved as the preset \"" + pn + "\"", false);
    }
    open_project(s, res.project);
}

// Every frame (top level): the progress box, and what happens when the copy ends.
static void sample_copy_poll(Synth& s) {
    if (g_col.on) { collect_poll(s);  return; }
    const int st = g_copy.state();
    if (st == smpdir::Copier::IDLE) return;
    if (st == smpdir::Copier::RUNNING && !g_copy_popup && ImGui::GetTime() - g_copy_t0 > 0.3) { ImGui::OpenPopup("Copying sample");  g_copy_popup = true; }
    if (g_copy_popup) {
        const ImVec2 c = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(c, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal("Copying sample", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
            ImGui::Text("Copying %s into the samples folder", g_copy.src().filename().string().c_str());
            ImGui::ProgressBar((float)g_copy.fraction(), ImVec2(340.0f, 0.0f));
            if (ImGui::Button("Cancel")) g_copy.cancel();
            if (st != smpdir::Copier::RUNNING) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    if (st == smpdir::Copier::RUNNING) return;
    const int bank = g_copy.bank(), idx = g_copy.idx();
    const fs::path src = g_copy.src(), dst = g_copy.dst();
    const std::string err = g_copy.error();
    g_copy.finish();  g_copy_popup = false;  g_sample_copy_busy = false;
    if (st == smpdir::Copier::DONE) apply_pad_sample(s, bank, idx, dst);
    else if (st == smpdir::Copier::FAILED) { ui_toast(err + " - using the file where it is", true);  apply_pad_sample(s, bank, idx, src); }
    else ui_toast("Copy cancelled, the pad is unchanged", false);
}

static bool     want_new     = false;     // the New button was pressed (handled in draw_file_dialogs, at the top level)
static bool     want_save    = false;     // Save on the open project was pressed (same reason)
static bool     save_quit    = false;     // ... and the program should quit once it is saved (the quit dialog's Save)
static SaveKind pending_kind = SAVE_PROJECT;
static fs::path pending_open;             // a project (or .mid file) to open, waiting for "Discard changes?"
static bool     pending_midi = false;     // ... and it is a .mid file to import
static bool     quit_after_save = false;  // quit dialog > Save on a never-saved project: quit once the Save As finished
static bool     quit_save_seen  = false;  // ... and the Save As browser has been seen open
static bool     recover_shown   = false;  // the "Recover work?" dialog was opened (once per start)

static void open_browser(ImGui::FileBrowser& fb, const char* title, const std::string& ext,
                         const fs::path& dir, const std::string& name = "") {
    fb.SetTitle(title);
    fb.SetWindowSize(520, 330);
    fb.SetTypeFilters({ ext });
    fb.SetDirectory(dir);
    if (!name.empty()) fb.SetInputName(name);                 // only for the "save" browsers
    fb.Open();
}

// "with soundfont": after a successful Save, the soundfont goes beside the project (background copy; the result comes as a toast).
static void copy_font_after_save(Synth& s, const fs::path& project_file) {
    if (!g_prefs.project_font) return;
    std::string cm;
    const bool started = project_copy_font_start(s, project_file, cm);
    if (!cm.empty()) ui_toast(cm, !started);
}

// The file type chosen in the Project tab: 0 .wav, 1 .flac, 2 .mp3, 3 .ogg
static int audio_type() { return g_prefs.audio_lossy ? 1 + g_prefs.audio_lossy : g_prefs.audio_flac ? 1 : 0; }
static const char* audio_ext() { static const char* const E[] = { ".wav", ".flac", ".mp3", ".ogg" };  return E[audio_type()]; }

static void do_save(Synth& s, const fs::path& p, SaveKind kind) {
    std::string m;
    if (kind == SAVE_MIDI) {
        const bool ok = export_midi(s, p, m, g_prefs.copy_font, g_prefs.mid_format);
        ui_toast(m, !ok);
    } else if (kind == SAVE_WAV) {                                 // renders on a background thread; the progress box follows
        AudioExportOptions o;
        o.format = (WavFormat)std::clamp(g_prefs.wav_format, 0, 2);
        o.flac = p.extension() == ".flac";                         // the file name decides (a typed .flac wins over the box)
        o.lossy = p.extension() == ".mp3" ? 1 : p.extension() == ".ogg" ? 2 : 0;
        o.kbps = g_prefs.audio_kbps;
        o.sample_rate = g_prefs.wav_rate;
        o.normalize = g_prefs.wav_normalize;
        o.speed = std::clamp(g_prefs.export_speed / 100.0, PLAY_SPEED_MIN, PLAY_SPEED_MAX);
        if (!audio_export_start(s, p, o, m)) ui_toast(m, true);
    } else if (kind == SAVE_PADS) {                                // a pads preset (or the pads as they are) as a file to share
        std::string text;
        if (g_pads_export_name.empty() || !padpreset::read_text(g_pads_export_name, text)) text = padpreset::to_text(s.pads);
        const bool ok = padpreset::write_file(p, text, m);
        ui_toast(ok ? "Saved the pads preset " + p.filename().string() : m, !ok);
    } else if (kind == SAVE_PACKAGE) {                             // a background job; the progress box follows
        pkg::ExportSpec es;
        es.zip = p;
        es.project_name = (s.project_path.empty() ? p.stem() : s.project_path.stem()).string() + ".asproj";
        es.project_text = project_to_text(s);
        es.pads = s.pads;
        if (g_prefs.pkg_font && s.font_index >= 0 && s.font_index < (int)s.fonts.size()) es.font = s.fonts[(size_t)s.font_index];
        if (!g_pkg.start_export(es, m)) ui_toast(m, true);
        else { g_pkg_open_popup = true;  g_sample_copy_busy = true; }
    } else if (kind == SAVE_EQ) {                                  // the equalizer bands as they are now
        FxSettings f;  fx_get(f);
        const bool ok = eqp::write_file(p, g_eq_target < 0 ? f.eq : f.ch_eq[g_eq_target], m);
        g_eq_io_dir = p.parent_path();
        ui_toast(ok ? "Exported equalizer preset " + p.filename().string() : m, !ok);
    } else if (save_project(s, p, m)) {
        s.project_path = p;
        copy_font_after_save(s, p);
        if (quit_after_save) { quit_after_save = false;  quit_save_seen = false;  s.quit_now = true; }
    }
    s.status = m;
}

// Writes the open project to its own file (the soundfont check happens before, in draw_file_dialogs).
static void save_current(Synth& s) {
    std::string m;
    const bool ok = save_project(s, s.project_path, m);
    s.status = m;
    if (ok) copy_font_after_save(s, s.project_path);
    if (ok && save_quit) s.quit_now = true;
    save_quit = false;
}

static void do_new(Synth& s) {
    std::string m;
    new_project(s, m);
    s.status = m;
}

static MidiImportOpts g_imp_opts;          // the last choice in the Import MIDI box
static fs::path       g_imp_file;          // the file picked, while the box is open
static bool           g_imp_open = false, g_imp_discard = false;

static void do_import(Synth& s, const fs::path& p) {
    std::string m;
    const bool ok = import_midi(s, p, m, g_imp_opts);
    s.status = m;
    if (!ok) ui_toast(m, true);
}

static void open_project(Synth& s, const fs::path& p) {
    const int idx = project_font_index(s, p);                      // the file needs another (installed) soundfont: that load is slow
    if (idx >= 0) {                                                // so show the "Loading ..." box first; the main loop opens it afterwards
        s.pending_project = p;
        s.pending_font = idx;
        s.pending_font_shown = false;
        return;
    }
    project_open(s, p);
}

// Adds the extension if the user left it off, and asks before replacing an existing file.
static void request_save(Synth& s, fs::path p, SaveKind kind) {
    const char* ext = kind == SAVE_PADS ? padpreset::EXT : kind == SAVE_PACKAGE ? ".zip" : kind == SAVE_MIDI ? ".mid" : kind == SAVE_WAV ? audio_ext() : kind == SAVE_EQ ? eqp::EXT : ".asproj";
    if (kind == SAVE_WAV && (p.extension() == ".wav" || p.extension() == ".flac" || p.extension() == ".mp3" || p.extension() == ".ogg")) { /* the name decides */ }
    else if (p.extension() != ext) p += ext;
    std::error_code ec;
    if (fs::exists(p, ec)) {
        pending_path = p;
        pending_kind = kind;
        ImGui::OpenPopup("Replace file?");
    } else {
        do_save(s, p, kind);
    }
}

// ---- toast: a small message in the bottom-right corner that fades out ----
static std::string g_toast_text;
static bool        g_toast_error = false;
static double      g_toast_until = 0.0;
static constexpr double TOAST_SECONDS = 4.5;

void ui_toast(const std::string& text, bool error) {
    if (text.empty()) return;
    g_toast_text = text;
    g_toast_error = error;
    g_toast_until = ImGui::GetTime() + (error ? TOAST_SECONDS + 2.0 : TOAST_SECONDS);
}

bool ui_toast_active() { return !g_toast_text.empty() && ImGui::GetTime() < g_toast_until; }

// The status messages the program writes (s.status) are shown as notifications, not in the footer. A message that is only the transport state, which
// the Play / Rec buttons already show, is left out; a refusal or a failure is red and stays a little longer.
static void status_to_toast(const Synth& s) {
    static std::string last = s.status;                    // the first frame: what is there already is not news
    if (s.status == last) return;
    last = s.status;
    if (last.empty() || last == "Playing..." || last == "Recording..." || last == "Finished playing") return;
    static const char* PROBLEM[] = { "Failed", "Could not", "Too many", "That is too", "Nothing", "Move the playhead", "This kit has no sound", "Recording:" };
    bool problem = false;
    for (const char* p : PROBLEM) if (last.compare(0, std::strlen(p), p) == 0) problem = true;
    if (g_toast_text == last && ui_toast_active()) return;   // the code that set the status already raised this one (with its own colour)
    ui_toast(last, problem);
    if (!problem) g_toast_until = ImGui::GetTime() + 2.5;   // short ones (a volume step, an octave) go quickly
}

static void draw_toast() {
    if (!ui_toast_active()) return;
    const double left = g_toast_until - ImGui::GetTime();
    const float alpha = (float)std::clamp(left / 0.6, 0.0, 1.0);          // fades during the last 0.6 s
    const ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();                       // above every window, the footer included
    const float wrap = io.DisplaySize.x * 0.6f;
    const ImVec2 ts = ImGui::CalcTextSize(g_toast_text.c_str(), nullptr, false, wrap);
    const ImVec2 sz(ts.x + 24.0f, ts.y + 16.0f);
    const ImVec2 p1(io.DisplaySize.x - 14.0f, io.DisplaySize.y - 44.0f), p0(p1.x - sz.x, p1.y - sz.y);
    auto a8 = [&](float f) { return (int)(255.0f * f * alpha); };
    dl->AddRectFilled(p0, p1, IM_COL32(20, 21, 26, a8(0.95f)), 4.0f);
    dl->AddRect(p0, p1, g_toast_error ? IM_COL32(217, 77, 71, a8(1)) : IM_COL32(77, 166, 102, a8(1)), 4.0f);
    dl->AddText(nullptr, 0.0f, ImVec2(p0.x + 12.0f, p0.y + 8.0f), g_toast_error ? IM_COL32(255, 191, 184, a8(1)) : IM_COL32(217, 255, 224, a8(1)),
                g_toast_text.c_str(), nullptr, wrap);
}

// ---- audio export: picks up the result, and shows the progress box while it renders ----
static void draw_export_modal(Synth& s) {
    std::string msg;
    bool ok = false;
    if (audio_export_poll(msg, ok)) { s.status = msg; ui_toast(msg, !ok); }
    if (project_copy_font_poll(msg, ok)) ui_toast(msg, !ok);
    static bool shown = false;
    if (audio_export_running() && !shown) { ImGui::OpenPopup("Exporting audio"); shown = true; }
    center_next_window();
    if (ImGui::BeginPopupModal("Exporting audio", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        if (!audio_export_running()) {
            ImGui::CloseCurrentPopup();
            shown = false;
        } else {
            ImGui::Text("Rendering %s", audio_export_file().c_str());
            ImGui::Spacing();
            const float p = audio_export_progress();
            char label[16];
            std::snprintf(label, sizeof label, "%.0f%%", p * 100.0f);
            ImGui::ProgressBar(p, ImVec2(ImGui::GetFontSize() * 22.0f, 0.0f), label);
            ImGui::Spacing();
            ImGui::TextDisabled("It renders much faster than the song plays.");
            if (ImGui::Button("Cancel", ImVec2(100, 0))) audio_export_cancel();
        }
        ImGui::EndPopup();
    }
}

// Call once per frame at the top level of the window (not inside a child).
static void draw_file_dialogs(Synth& s) {
    fb_open.Display();
    fb_import.Display();
    fb_save.Display();
    fb_midi.Display();
    fb_wav.Display();
    fb_eq_import.Display();
    fb_eq_export.Display();
    fb_pkg_save.Display();
    fb_pkg_open.Display();
    fb_pads_save.Display();
    fb_pads_open.Display();
    fb_sample.Display();
    if (fb_sample.HasSelected()) {
        const fs::path p = fb_sample.GetSelected();
        fb_sample.ClearSelected();
        if (sample_extension_ok(p)) set_pad_sample(s, g_sample_bank, g_sample_idx, p);
        else ui_toast("Use a WAV, FLAC or MP3 file", true);
    }
    sample_copy_poll(s);
    package_poll(s);

    if (fb_pads_save.HasSelected()) {
        const fs::path p = fb_pads_save.GetSelected();
        fb_pads_save.ClearSelected();
        request_save(s, p, SAVE_PADS);
    }
    if (fb_pads_open.HasSelected()) {                              // a .pads file: kept in the presets and loaded
        const fs::path p = fb_pads_open.GetSelected();
        fb_pads_open.ClearSelected();
        PadSet np;  int missing = 0;  std::string err;
        const std::string name = padpreset::import_file(p, np, missing, err);
        if (name.empty()) ui_toast(err, true);
        else {
            apply_pad_set(s, np);
            g_preset_current = name;
            ui_toast("Pads: " + name + (missing ? " (" + std::to_string(missing) + " sample file(s) not found)" : std::string()), missing > 0);
        }
    }
    if (fb_pkg_save.HasSelected()) {
        const fs::path p = fb_pkg_save.GetSelected();
        fb_pkg_save.ClearSelected();
        request_save(s, p, SAVE_PACKAGE);
    }
    if (fb_pkg_open.HasSelected()) {
        const fs::path p = fb_pkg_open.GetSelected();
        fb_pkg_open.ClearSelected();
        project_tick(s, true);
        if (s.dirty) { pending_open = p;  pending_new = false;  pending_midi = false;  pending_pkg = true;  ImGui::OpenPopup("Discard changes?"); }
        else start_package_import(s, p);
    }

    if (fb_open.HasSelected()) {
        const fs::path p = fb_open.GetSelected();
        fb_open.ClearSelected();
        project_tick(s, true);                                        // are there unsaved changes right now?
        if (s.dirty) { pending_open = p;  pending_new = false;  pending_midi = false;  pending_pkg = false;  ImGui::OpenPopup("Discard changes?"); }
        else open_project(s, p);
    }
    if (fb_import.HasSelected()) {
        const fs::path p = fb_import.GetSelected();
        fb_import.ClearSelected();
        project_tick(s, true);
        g_imp_file = p;  g_imp_open = true;                       // Replace or Add: asked in the box below
    }
    if (want_save) {
        want_save = false;
        if (!s.lost_font.empty()) ImGui::OpenPopup("Replace soundfont?");   // the file names a soundfont this computer lacks
        else save_current(s);
    }
    center_next_window();
    if (ImGui::BeginPopupModal("Replace soundfont?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const std::string now = s.font_index >= 0 ? s.fonts[s.font_index].filename().string() : std::string("the current soundfont");
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextWrapped("This project was made with the soundfont \"%s\", which is not installed.", s.lost_font.c_str());
        ImGui::Spacing();
        ImGui::TextWrapped("Saving will replace it with \"%s\" in %s.", now.c_str(), s.project_path.filename().string().c_str());
        ImGui::TextDisabled("Use Save As to keep the original file as it is.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::Button("Save anyway", ImVec2(110, 0))) { save_current(s);  ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110, 0))) { save_quit = false;  ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
    if (want_new) {
        want_new = false;
        project_tick(s, true);
        if (s.dirty) { pending_new = true;  pending_midi = false;  pending_pkg = false;  ImGui::OpenPopup("Discard changes?"); }
        else do_new(s);
    }
    if (fb_save.HasSelected()) {
        const fs::path p = fb_save.GetSelected();
        fb_save.ClearSelected();
        request_save(s, p, SAVE_PROJECT);
    }
    if (fb_midi.HasSelected()) {
        const fs::path p = fb_midi.GetSelected();
        fb_midi.ClearSelected();
        request_save(s, p, SAVE_MIDI);
    }
    if (fb_wav.HasSelected()) {
        const fs::path p = fb_wav.GetSelected();
        fb_wav.ClearSelected();
        request_save(s, p, SAVE_WAV);
    }
    if (fb_eq_export.HasSelected()) {
        const fs::path p = fb_eq_export.GetSelected();
        fb_eq_export.ClearSelected();
        request_save(s, p, SAVE_EQ);
    }
    if (fb_eq_import.HasSelected()) {                              // the file's bands go into the equalizer (it is switched on) and are kept in the preset list
        const fs::path p = fb_eq_import.GetSelected();
        fb_eq_import.ClearSelected();
        g_eq_io_dir = p.parent_path();
        FxSettings f;  fx_get(f);
        std::string m;
        fx::EqParams& tgt = g_eq_target < 0 ? f.eq : f.ch_eq[g_eq_target];
        if (eqp::read_file(p, tgt, m)) {
            tgt.on = true;  fx_set(f);
            std::string nm = eqp::clean_name(p.stem().string());
            if (nm.empty()) nm = "Imported";
            nm = eqp::free_name(nm);
            std::string m2;
            ui_toast(eqp::save(nm, tgt, m2) ? "Imported equalizer preset as \"" + nm + "\"" : "Imported the equalizer preset, but could not keep a copy: " + m2, false);
        } else ui_toast(m, true);
    }
    draw_export_modal(s);

    // quit dialog's "Save" on a never-saved project: forget the quit if the Save As was cancelled
    if (quit_after_save) {
        if (fb_save.IsOpened()) quit_save_seen = true;
        else if (quit_save_seen && !ImGui::IsPopupOpen("Replace file?")) { quit_after_save = false;  quit_save_seen = false; }
    }

    // a soundfont change would lose wished instruments: list them, then Apply (the nearest / the default sounds, the wish is kept) or Cancel
    if (s.font_ask >= 0 && !ImGui::IsPopupOpen("Instruments missing")) ImGui::OpenPopup("Instruments missing");
    center_next_window();
    if (ImGui::BeginPopupModal("Instruments missing", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) { s.font_ask = -1;  ImGui::CloseCurrentPopup(); }
        const std::string name = s.font_ask >= 0 && s.font_ask < (int)s.fonts.size() ? s.fonts[s.font_ask].filename().string() : std::string("The soundfont");
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
        ImGui::TextWrapped("\"%s\" does not have %d of the instruments in use:", name.c_str(), (int)s.font_ask_list.size());
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::BeginTable("##missing", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY,
                              ImVec2(0, std::min(10.0f, (float)s.font_ask_list.size() + 1.0f) * ImGui::GetFrameHeightWithSpacing()))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Channel", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Channel 16 (empty)").x + 12.0f);
            ImGui::TableSetupColumn("Instrument now", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 14.0f);
            ImGui::TableSetupColumn("Will sound like", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 14.0f);
            ImGui::TableHeadersRow();
            for (const Synth::InstrMiss& m : s.font_ask_list) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%s%s", ch_text(s, m.channel).c_str(), s.tracks[m.channel].notes.empty() ? " (empty)" : "");
                ImGui::TableNextColumn();
                if (m.want_name.empty()) ImGui::Text("%s %d", m.bank == 128 ? "Drum kit" : "Program", m.prog);
                else                     ImGui::TextUnformatted(m.want_name.c_str());
                ImGui::TableNextColumn();
                const char* kind = m.substituted ? "nearest: " : "default: ";
                if (m.to_name.empty()) ImGui::Text("%sthe first instrument", kind);
                else                   ImGui::Text("%s%s", kind, m.to_name.c_str());
            }
            ImGui::EndTable();
        }
        ImGui::Spacing();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
        ImGui::TextDisabled("Apply loads the soundfont and gives those channels the instrument shown. Your choices are kept: switching back to "
                            "a soundfont that has them brings them back. Cancel leaves everything as it is.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::Button("Apply", ImVec2(110, 0))) {
            const int next = s.font_ask;
            s.font_ask = -1;
            s.request_soundfont(next, true);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110, 0))) { s.font_ask = -1;  ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }

    // a project asked for a soundfont that is not installed: it was opened with the current one instead
    static std::string font_notice;
    if (!s.missing_font.empty()) { font_notice = s.missing_font;  s.missing_font.clear();  ImGui::OpenPopup("Soundfont missing"); }
    center_next_window();
    if (ImGui::BeginPopupModal("Soundfont missing", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const std::string now = s.font_index >= 0 ? s.fonts[s.font_index].filename().string() : std::string("the current soundfont");
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextWrapped("This project uses the soundfont \"%s\", which is not installed on this computer.", font_notice.c_str());
        ImGui::Spacing();
        ImGui::TextWrapped("It was opened with \"%s\" instead, so the instruments may sound different.", now.c_str());
        ImGui::Spacing();
        ImGui::TextDisabled("The project is marked as having unsaved changes. Install the soundfont and open the project again to hear it as it was made.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::Button("OK", ImVec2(110, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // window closed (or Esc) with unsaved changes
    if (s.ask_quit) { s.ask_quit = false;  ImGui::OpenPopup("Unsaved changes"); }
    center_next_window();
    if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const bool running = g_transport_running.load();
        ImGui::Text("%s has changes that are not saved.", s.project_path.empty() ? "This project" : s.project_path.filename().string().c_str());
        if (running) ImGui::TextDisabled("Stop playing or recording to save.");
        ImGui::Spacing();
        ImGui::BeginDisabled(running);
        if (ImGui::Button("Save", ImVec2(110, 0))) {
            if (!s.project_path.empty()) {
                want_save = true;  save_quit = true;                      // saved (and quit) at the top level, after the soundfont check
            } else {
                quit_after_save = true;  quit_save_seen = false;
                open_browser(fb_save, "Save project", ".asproj", project_dir(), "untitled.asproj");
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Don't save", ImVec2(110, 0))) { s.quit_now = true;  ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // Import .mid: replace the song, or add the file to it
    if (g_imp_open) { ImGui::OpenPopup("Import MIDI##opts");  g_imp_open = false; }
    if (g_imp_discard) { ImGui::OpenPopup("Discard changes?");  g_imp_discard = false; }
    center_next_window();
    if (ImGui::BeginPopupModal("Import MIDI##opts", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s", g_imp_file.filename().string().c_str());
        ImGui::Spacing();
        int mode = g_imp_opts.add ? 1 : 0;
        ImGui::RadioButton("Replace the song", &mode, 0);
        ImGui::RadioButton("Add to the song", &mode, 1);
        g_imp_opts.add = mode == 1;
        if (g_imp_opts.add) {
            ImGui::Indent(ImGui::GetFrameHeight() * 1.4f);
            int tgt = g_imp_opts.channel + 1;                         // 0 = each on its own channel
            char cur[48];
            if (tgt == 0) snprintf(cur, sizeof cur, "Their own channels");
            else          snprintf(cur, sizeof cur, "Channel %d", tgt);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
            if (ImGui::BeginCombo("Put notes on", cur)) {
                if (ImGui::Selectable("Their own channels", tgt == 0)) g_imp_opts.channel = -1;
                for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
                    char lb[64];
                    const std::string& nm = s.ch[c].name;
                    if (nm.empty()) snprintf(lb, sizeof lb, "Channel %d", c + 1);
                    else            snprintf(lb, sizeof lb, "Channel %d  %s", c + 1, nm.c_str());
                    if (ImGui::Selectable(lb, tgt == c + 1)) g_imp_opts.channel = c;
                }
                ImGui::EndCombo();
            }
            ImGui::Checkbox("Start at the play position", &g_imp_opts.at_play_from);
            ImGui::TextDisabled("Tempo, time signature and loop stay. A channel that already has notes keeps its instrument.");
            ImGui::Unindent(ImGui::GetFrameHeight() * 1.4f);
        } else {
            ImGui::TextDisabled("Everything comes from the file: notes, tempo, time signature, instruments.");
        }
        ImGui::Spacing();
        if (ImGui::Button("Import", ImVec2(110, 0))) {
            if (!g_imp_opts.add && s.dirty) { pending_open = g_imp_file;  pending_new = false;  pending_midi = true;  pending_pkg = false;  g_imp_discard = true;  ImGui::CloseCurrentPopup(); }
            else { do_import(s, g_imp_file);  ImGui::CloseCurrentPopup(); }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // Open... while the current project has unsaved changes
    center_next_window();
    if (ImGui::BeginPopupModal("Discard changes?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("The current project has changes that are not saved.");
        if (pending_new) ImGui::Text("Start a new project anyway?");
        else             ImGui::Text(pending_midi ? "Import %s anyway?" : "Open %s anyway?", pending_open.filename().string().c_str());
        if (pending_pkg && !pending_new) ImGui::TextDisabled("Its pads replace yours.");
        ImGui::Spacing();
        if (ImGui::Button(pending_new ? "Start new" : pending_midi ? "Import anyway" : "Open anyway", ImVec2(110, 0))) {
            if (pending_new)       do_new(s);
            else if (pending_midi) do_import(s, pending_open);
            else if (pending_pkg)  start_package_import(s, pending_open);
            else                   open_project(s, pending_open);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // an autosave was left behind by a run that did not end normally
    if (!s.recover_file.empty() && !recover_shown) { recover_shown = true;  ImGui::OpenPopup("Recover work?"); }
    center_next_window();
    if (ImGui::BeginPopupModal("Recover work?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("The last session did not close normally.");
        ImGui::Text("Recover the unsaved work from %s ?", s.recover_file.filename().string().c_str());
        ImGui::Spacing();
        if (ImGui::Button("Recover", ImVec2(110, 0))) {
            std::string m;
            project_recover(s, s.recover_file, m);
            s.status = m;
            s.recover_file.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard", ImVec2(110, 0))) {
            std::error_code ec;
            fs::remove(s.recover_file, ec);
            s.recover_file.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    center_next_window();
    if (ImGui::BeginPopupModal("Replace file?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s already exists.", pending_path.filename().string().c_str());
        ImGui::Text("Replace it?");
        ImGui::Spacing();
        if (ImGui::Button("Replace", ImVec2(100, 0))) { do_save(s, pending_path, pending_kind); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

static void draw_project_tab(Synth& s) {
    static const fs::path default_dir = project_dir();         // ~/AverageSynthSoftware, created once
    const bool locked = g_transport_running.load();
    const fs::path dir = s.project_path.empty() ? default_dir : s.project_path.parent_path();
    const std::string stem = s.project_path.empty() ? "untitled" : s.project_path.stem().string();

    ImGui::Text("Project: %s%s", s.project_path.empty() ? "(not saved yet)" : s.project_path.filename().string().c_str(),
                s.dirty ? "  *  unsaved changes" : "");
    ImGui::Spacing();
    ImGui::SeparatorText("Project");
    ImGui::BeginDisabled(locked);
    if (IconLabelButton(IC_PROJECT_FILE, "New")) want_new = true;
    if (IconLabelButton(IC_PROJECT_FILE, "Open..."))
        open_browser(fb_open, "Open project", ".asproj", dir);
    if (IconLabelButton(IC_PROJECT_FILE, "Save")) {
        if (!s.project_path.empty()) want_save = true;
        else open_browser(fb_save, "Save project", ".asproj", dir, stem + ".asproj");
    }
    if (IconLabelButton(IC_PROJECT_FILE, "Save As..."))
        open_browser(fb_save, "Save project as", ".asproj", dir, stem + ".asproj");
    ImGui::Indent(ImGui::GetFrameHeight() * 1.4f);
    ImGui::Checkbox("with soundfont##proj", &g_prefs.project_font);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("When saving, also copy the soundfont (.sf2) next to the project file (a big file is copied in the background;\n"
        "nothing is copied when it is already there). Opening a project whose soundfont is not installed\n"
        "looks next to the project first, so the project plays the same on another computer.");
    ImGui::Unindent(ImGui::GetFrameHeight() * 1.4f);
    if (IconLabelButton(IC_PROJECT_FILE, "Export package..."))
        open_browser(fb_pkg_save, "Export package", ".zip", dir, stem + ".zip");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("One .zip with the project, the pad layout and every sample the pads use (and the soundfont, when ticked),\nto move the song to another computer. Import package puts it all back.");
    ImGui::Indent(ImGui::GetFrameHeight() * 1.4f);
    ImGui::Checkbox("with soundfont##pkg", &g_prefs.pkg_font);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Put the soundfont (.sf2) into the package too. It can be hundreds of MB, so it is off by default;\nwithout it the project opens with an installed soundfont (or asks for one).");
    ImGui::Unindent(ImGui::GetFrameHeight() * 1.4f);
    if (IconLabelButton(IC_PROJECT_FILE, "Import package..."))
        open_browser(fb_pkg_open, "Import package", ".zip", dir);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Opens a package made by Export package: its samples go into the samples folder (a file that is already there is reused),\nits pads replace your pads, and the project opens from <projects>/packages/<name>/ (with its soundfont, if it has one).");
    ImGui::EndDisabled();

    ImGui::Spacing();
    ImGui::SeparatorText("MIDI");
    ImGui::BeginDisabled(locked);
    if (IconLabelButton(IC_MID_FILE, "Import .mid...")) {
        open_browser(fb_import, "Import MIDI", ".mid", dir);
        fb_import.SetTypeFilters({ ".mid", ".midi", ".MID", ".MIDI" });
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Replaces the song with a MIDI file (or adds it to the song, your choice): notes, tempo changes, time signature, instruments, volume, pan, bend,\nmodulation, sustain, reverb / chorus send (CC91 / CC93), tuning and loop markers. Drums (MIDI channel 10) go to a drum kit channel.\nThe effect settings stay as they are. Things this synth cannot play (filter, aftertouch, ...) are listed in the message.\nAsks first when there are unsaved changes.");
    if (IconLabelButton(IC_MID_FILE, "Export .mid..."))
        open_browser(fb_midi, "Export MIDI", ".mid", dir, stem + ".mid");
    ImGui::Indent(ImGui::GetFrameHeight() * 1.4f);
    {   // which MIDI file format
        static const char* const MID_FORMATS[] = { "Format 0 (one track)", "Format 1 (a track per channel)" };
        g_prefs.mid_format = g_prefs.mid_format == 0 ? 0 : 1;
        ImGui::SetNextItemWidth(ImGui::CalcTextSize(MID_FORMATS[1]).x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);
        if (ImGui::BeginCombo("##midfmt", MID_FORMATS[g_prefs.mid_format])) {
            for (int i = 1; i >= 0; --i)
                if (ImGui::Selectable(MID_FORMATS[i], i == g_prefs.mid_format)) g_prefs.mid_format = i;
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Format 1: a tempo track and one track per channel, with names and instruments. What DAWs and editors write\n"
            "and expect: best for editing and for sharing with other software.\n"
            "Format 0: everything in a single track. The most compatible: pick it when a player or hardware\n"
            "(some keyboards, ringtone and karaoke players, game engines) will not play format 1.");
    }
    ImGui::Checkbox("with soundfont", &g_prefs.copy_font);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Also copy the soundfont (.sf2) next to the .mid.\n"
        "A .mid can't contain the sounds, so another player needs this file to sound the same.\n"
        "A .mid has no master volume: players apply their own gain, and some are much quieter than this program\n"
        "(fluidsynth starts at 0.2, about 14 dB lower; run it with -g 1 to match).");
    ImGui::Unindent(ImGui::GetFrameHeight() * 1.4f);
    ImGui::EndDisabled();

    ImGui::Spacing();
    ImGui::SeparatorText("Audio");
    ImGui::BeginDisabled(audio_export_running());
    const char* const aext = audio_ext();
    const bool lossy_on = g_prefs.audio_lossy != 0;
    if (IconLabelButton(IC_WAV_FILE, (std::string("Export ") + aext + "...").c_str()))
        open_browser(fb_wav, "Export audio", aext, dir, stem + aext);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Renders the whole song to an audio file, faster than playing it.\n"
        "It sounds like playback: channel settings, mute and solo, master volume and the limiter.\n"
        "The metronome is not included.");
    ImGui::Indent(ImGui::GetFrameHeight() * 1.4f);
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("32-bit float").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);
    {   // file type: .wav, .flac (lossless, smaller), .mp3 or .ogg (lossy; the encoder comes from the system)
        static const char* const FILE_TYPES[] = { ".wav", ".flac", ".mp3", ".ogg" };
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("32-bit float").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);
        if (ImGui::BeginCombo("##audtype", FILE_TYPES[audio_type()])) {
            for (int i = 0; i < 4; ++i) {
                std::string why;
                const bool ok = i < 2 || lossy::available(i - 1, &why);
                ImGui::BeginDisabled(!ok);
                if (ImGui::Selectable(FILE_TYPES[i], i == audio_type())) { g_prefs.audio_lossy = i >= 2 ? i - 1 : 0;  g_prefs.audio_flac = i == 1; }
                ImGui::EndDisabled();
                if (!ok && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", why.c_str());
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("File type of the exported audio.\n.wav: uncompressed, opens everywhere. .flac: lossless, about half the size (16 or 24 bit).\n.mp3 / .ogg: much smaller, lossy (pick the bit rate); they need libmp3lame / libvorbis on the system.\nTyping .wav, .flac, .mp3 or .ogg at the end of the file name in the save box picks the type too.");
    }
    if (lossy_on) {   // lossy: a bit rate instead of a sample format
        static const int KBPS[] = { 96, 128, 160, 192, 256, 320 };
        char cur[24];  std::snprintf(cur, sizeof cur, "%d kbps", g_prefs.audio_kbps);
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("32-bit float").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);
        if (ImGui::BeginCombo("##audkbps", cur)) {
            for (int v : KBPS) {
                char b[24];  std::snprintf(b, sizeof b, "%d kbps", v);
                if (ImGui::Selectable(b, v == g_prefs.audio_kbps)) g_prefs.audio_kbps = v;
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bit rate of the .mp3 / .ogg: higher is closer to the original and bigger.\n192 kbps is good for most music, 320 kbps is the most an .mp3 can have.");
    }
    static const char* const WAV_FORMATS[] = { "16-bit", "24-bit", "32-bit float" };
    g_prefs.wav_format = std::clamp(g_prefs.wav_format, 0, 2);
    if (g_prefs.audio_flac && g_prefs.wav_format == 2) g_prefs.wav_format = 1;       // FLAC has no float format: 24-bit
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("32-bit float").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);
    if (lossy_on) {}
    else if (ImGui::BeginCombo("##wavfmt", WAV_FORMATS[g_prefs.wav_format])) {
        for (int i = 0; i < (g_prefs.audio_flac ? 2 : 3); ++i)
            if (ImGui::Selectable(WAV_FORMATS[i], i == g_prefs.wav_format)) g_prefs.wav_format = i;
        ImGui::EndCombo();
    }
    if (!lossy_on && ImGui::IsItemHovered()) ImGui::SetTooltip("Sample format of the file (stereo).\n16-bit gets a little dither; 32-bit float (.wav only) keeps everything.");
    {   // sample rate of the file: the song is rendered at 44.1 kHz and converted when it is written
        static const int   RATES[]      = { 44100, 48000, 88200, 96000 };
        static const char* const RATE_NAMES[] = { "44.1 kHz", "48 kHz", "88.2 kHz", "96 kHz" };
        int ri = 0;
        const int nrates = g_prefs.audio_lossy ? 2 : 4;                             // .mp3 / .ogg: at most 48 kHz
        for (int i = 0; i < 4; ++i) if (g_prefs.wav_rate == RATES[i]) ri = i;
        if (ri >= nrates) ri = nrates - 1;
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("32-bit float").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);   // as wide as the format box above
        if (ImGui::BeginCombo("##wavrate", RATE_NAMES[ri])) {
            for (int i = 0; i < nrates; ++i)
                if (ImGui::Selectable(RATE_NAMES[i], i == ri)) g_prefs.wav_rate = RATES[i];
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sample rate of the .wav file. The song is always rendered at 44.1 kHz; for the other rates the\nfile is converted when it is written (a high-quality filter, nothing is shifted).\nUse 48 kHz for video or when your sound card runs at 48 kHz.");
    }
    ImGui::Checkbox("normalize", &g_prefs.wav_normalize);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Scale the file so its loudest sample is at -1 dB (it renders twice, so it takes longer).");
    {   // song speed of the file: slower or faster than the song is written (the .mid is not affected)
        static const int SPEEDS[] = { 25, 50, 75, 90, 100, 125, 150, 200 };
        char cur[16];  std::snprintf(cur, sizeof cur, "%d%%", g_prefs.export_speed);
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("32-bit float").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);
        if (g_prefs.export_speed != 100) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 190, 50, 255));
        const bool open_sp = ImGui::BeginCombo("##expspeed", cur);
        if (g_prefs.export_speed != 100) ImGui::PopStyleColor();
        if (open_sp) {
            for (int v : SPEEDS) {
                char b[16];  std::snprintf(b, sizeof b, "%d%%", v);
                if (ImGui::Selectable(b, v == g_prefs.export_speed)) g_prefs.export_speed = v;
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("song speed");
        if (ImGui::IsItemHovered() || ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Song speed of the exported audio file: 50%% is twice as long, 200%% half as long. The tempo in the song is not changed,\nthe notes keep their pitch (like Playback speed next to the BPM, which this does not follow). Not used by the .mid export.");
    }
    {   // silence the export adds around the song (saved in the project; playing is not affected)
        const float w = ImGui::CalcTextSize("Delay start").x + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::GetFontSize() * 7.0f;
        float ds = g_export_delay_start.load(), de = g_export_delay_end.load();
        ImGui::SetNextItemWidth(w - ImGui::CalcTextSize("Delay start").x);
        if (ImGui::DragFloat("Delay start", &ds, 0.05f, 0.0f, EXPORT_DELAY_MAX, "%.1f s", ImGuiSliderFlags_AlwaysClamp)) g_export_delay_start = std::clamp(ds, 0.0f, EXPORT_DELAY_MAX);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Silence at the start of the exported .wav, before the first note (0 = none).\nDrag, or double-click to type. Saved in the project.");
        ImGui::SetNextItemWidth(w - ImGui::CalcTextSize("Delay start").x);
        if (ImGui::DragFloat("Delay end", &de, 0.05f, 0.0f, EXPORT_DELAY_MAX, "%.1f s", ImGuiSliderFlags_AlwaysClamp)) g_export_delay_end = std::clamp(de, 0.0f, EXPORT_DELAY_MAX);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Silence at the end of the exported .wav, after the last note and its reverb tail (0 = none).\nThe exported .mid ends that long after the last note too, so a player keeps the reverb tail.\nDrag, or double-click to type. Saved in the project.");
    }
    ImGui::Unindent(ImGui::GetFrameHeight() * 1.4f);
    ImGui::EndDisabled();

    ImGui::Spacing();
    if (locked) ImGui::TextDisabled("Stop playing or recording to save or open.");
    else        ImGui::TextDisabled("Save writes to the current project. The result shows in the status line below.");
}

// ---------------------------------------------------------------- tempo points (under the Tempo lane of the Control tab)

static void draw_tempo_panel(Synth& s, float h) {
    static int   add_bar  = 2;
    static int   add_beat = 1;
    static float add_bpm  = 120.0f;
    static bool  tempo_pushed = false;                                     // the drag in progress has saved its undo step
    const bool locked = g_transport_running.load();

    if (!begin_fixed_child("##tempopanel", ImVec2(0, h), ImGuiChildFlags_Borders)) { ImGui::EndChild(); return; }
    // Each row takes over at its position and lasts until the next row. Notes are stored in beats, so a change moves everything
    // after it in time, not in beats.
    if (locked) ImGui::TextDisabled("Locked while playing or recording.");
    ImGui::BeginDisabled(locked);

    const ImGuiStyle& gs = ImGui::GetStyle();
    const std::vector<TempoPoint> pts = g_tempo;                          // a copy: the buttons below edit g_tempo
    const float add_h = ImGui::GetFrameHeightWithSpacing() + gs.ItemSpacing.y;
    if (ImGui::BeginTable("##tempo", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV,
                          ImVec2(0, -add_h))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Position (bar.beat.tick)", ImGuiTableColumnFlags_WidthFixed, 190.0f);
        ImGui::TableSetupColumn("Tempo", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed, 80.0f);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < pts.size(); ++i) {
            ImGui::PushID((int)i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if (i == 0) ImGui::TextUnformatted("Start");
            else { char b[32]; fmt_pos(b, sizeof b, pts[i].tick); ImGui::TextUnformatted(b); }
            ImGui::TableNextColumn();
            float v = (float)pts[i].bpm;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::DragFloat("##bpm", &v, 0.5f, (float)BPM_MIN, (float)BPM_MAX, "%.1f BPM", ImGuiSliderFlags_AlwaysClamp)) {
                if (!tempo_pushed) { s.push_tempo_undo();  tempo_pushed = true; }       // one undo step per drag
                s.set_tempo_at(pts[i].tick, v);
            }
            if (ImGui::IsItemDeactivated()) tempo_pushed = false;
            ImGui::TableNextColumn();
            if (i > 0) {
                if (IconButton("rmtempo", IC_REMOVE, "Remove")) { s.push_tempo_undo();  s.remove_tempo_at(pts[i].tick); }
                if (icon_available(IC_REMOVE) && ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this tempo change.");
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    ImGui::AlignTextToFramePadding();
    ImGui::Text("Add a change at bar");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    ImGui::InputInt("##addbar", &add_bar, 1, 4);
    ImGui::SameLine();
    ImGui::Text("beat");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    ImGui::InputInt("##addbeat", &add_beat, 1, 1);
    add_bar  = std::max(1, add_bar);
    add_beat = std::clamp(add_beat, 1, g_tsmap.beats_per_bar_at(g_tsmap.bar_to_tick(add_bar - 1)));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f);
    ImGui::DragFloat("##addbpm", &add_bpm, 0.5f, (float)BPM_MIN, (float)BPM_MAX, "%.1f BPM", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    if (IconButton("addtempo", IC_ADD, "Add")) s.push_tempo_undo(), s.set_tempo_at(g_tsmap.bar_to_tick(add_bar - 1) + (int64_t)(add_beat - 1) * g_tsmap.beat_ticks_at(g_tsmap.bar_to_tick(add_bar - 1)), add_bpm);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bar 1 beat 1 changes the starting tempo. An existing change at that spot is replaced.");
    ImGui::EndDisabled();
    ImGui::EndChild();
}

static void settings_note(const char* text) {                                  // grey explanation under a setting
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

// ---------------------------------------------------------------- pads tab

// Numpad 1-9 as pads (7 8 9 on top, like the keys), three banks (Numpad 0 switches). Left-click a pad to play it, right-click to program it.
static std::string fit_text(float size, float max_w, std::string text);   // (defined further down)

static std::vector<std::string> g_preset_names;                       // the pads presets listed in the Presets box (refreshed when it opens)

static void draw_pads_tab(Synth& s) {
    ImGuiIO& io = ImGui::GetIO();
    const ImGuiStyle& gs = ImGui::GetStyle();
    PadSet& ps = s.pads;
    static int edit_idx = 0;
    g_pads_frame = ImGui::GetFrameCount();
    ImVec2 pad_min[PAD_COUNT], pad_max[PAD_COUNT];                         // where each pad is drawn now (for a dropped file)

    const TbWrap tb;                                                       // the rows wrap (see TbWrap)
    if (icon_available(IC_NUMPAD)) { if (IconButton("numpadon", IC_NUMPAD, "Numpad pads on", ps.enabled, IM_COL32(120, 200, 255, 255))) ps.enabled = !ps.enabled; }
    else ImGui::Checkbox("Numpad pads on", &ps.enabled);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Numpad 1-9 play the pads of the current bank, Numpad 0 switches to the next bank.\nTurn off to leave the Numpad free.");
    tb.next(TbWrap::txt("Bank:"));
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Bank:");
    for (int b = 0; b < PAD_BANKS; ++b) {
        static const Icon BANK_ICONS[3] = { IC_BANK_A, IC_BANK_B, IC_BANK_C };
        const Icon bic = b < 3 ? BANK_ICONS[b] : IC_BANK_A;
        char bl[4] = { (char)('A' + b), 0, 0, 0 };
        tb.next(icon_btn_w(bic, "A"));
        char bid[16];  std::snprintf(bid, sizeof bid, "bank%d", b);
        if (IconButton(bid, bic, bl, ps.bank == b)) ps.bank = b;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bank %c", 'A' + b);
    }
    tb.next(TbWrap::txt("(Numpad 0: next bank)"));
    ImGui::TextDisabled("(Numpad 0: next bank)");

    // where the notes sound
    float row2_right = 0.0f;                                               // right edge of the last item of this row (a combo list changes "the last item")
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Notes sound on:");
    ImGui::SameLine();
    {
        const int now = s.pad_channel_now();
        char prev[120];
        if (ps.channel == -1)      std::snprintf(prev, sizeof prev, "Auto: channel %d", now + 1);
        else if (ps.channel == -2) std::snprintf(prev, sizeof prev, "Selected channel (%d)", s.channel + 1);
        else                       std::snprintf(prev, sizeof prev, "%s", ch_text(s, ps.channel).c_str());
        ImGui::SetNextItemWidth(220.0f);
        const bool padch_open = ImGui::BeginCombo("##padch", prev);
        row2_right = ImGui::GetItemRectMax().x;
        if (padch_open) {
            if (ImGui::Selectable("Auto (first drum kit, else channel 10)", ps.channel == -1)) ps.channel = -1;
            if (ImGui::Selectable("Selected channel", ps.channel == -2)) ps.channel = -2;
            for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
                const int p = s.ch[c].preset;
                const std::string item = ch_item(s, c, std::string(p < (int)s.preset_names.size() ? s.preset_names[p].c_str() : "?") + (s.is_drum_channel(c) ? "  (drum kit)" : ""));
                if (ImGui::Selectable(item.c_str(), ps.channel == c)) ps.channel = c;
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The channel the drum pads play on (and record onto). Auto picks the first channel that has a drum kit selected.");
        if (!s.is_drum_channel(now)) {
            char warn[48];  std::snprintf(warn, sizeof warn, "channel %d is not a drum kit", now + 1);
            tb.next(TbWrap::txt(warn), row2_right);
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "%s", warn);
            row2_right = ImGui::GetItemRectMax().x;
        }
    }
    tb.next(icon_btn_w(IC_RESET_PADS, "Reset pads"), row2_right);
    if (IconButton("resetpads", IC_RESET_PADS, "Reset pads")) {
        const bool en = ps.enabled; const int ch = ps.channel;  ps = PadSet();  ps.enabled = en;  ps.channel = ch;
        for (int slot = 0; slot < PAD_BANKS * PAD_COUNT; ++slot) audio_sample_ensure(slot, "");        // the samples are let go
        g_preset_current = "Default";
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Back to the General MIDI drum template and the three banks as they came (sample pads are emptied)."); 
    {
        bool any_outside = false;
        for (int b = 0; b < PAD_BANKS && !any_outside; ++b)
            for (int i = 0; i < PAD_COUNT; ++i) { const Pad& p = ps.pad[b][i]; if (p.type == PAD_SAMPLE && !p.path.empty() && !smpdir::inside(p.path)) { any_outside = true; break; } }
        tb.next(TbWrap::btn("Presets..."));
        if (ImGui::Button("Presets...")) { ImGui::OpenPopup("##padpresets");  g_preset_names = padpreset::list(); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pad presets: whole pad layouts kept in ~/AverageSynthSoftware/pads. Load one, or save the pads as they are now.\nImporting a package saves its pads here too.");
        if (ImGui::BeginPopup("##padpresets")) {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
            static PadSet before;  static bool have_before = false;       // the pads before the last load: "Undo load"
            auto load_set = [&](const PadSet& np, const std::string& label, int missing) {
                before = s.pads;  have_before = true;
                apply_pad_set(s, np);
                g_preset_current = label;
                ui_toast("Pads: " + label + (missing ? " (" + std::to_string(missing) + " sample file(s) not found)" : std::string()), missing > 0);
            };
            ImGui::TextDisabled("Load a preset (right-click: rename, save as file, delete)");
            if (ImGui::BeginChild("##presetlist", ImVec2(ImGui::CalcTextSize("A fairly long preset name here").x + 40.0f, std::min(12.0f, (float)g_preset_names.size() + 1.0f) * ImGui::GetFrameHeightWithSpacing()), ImGuiChildFlags_None)) {
                if (ImGui::Selectable("Default (General MIDI drums)", g_preset_current == "Default")) {
                    PadSet d;  load_set(d, "Default", 0);  ImGui::CloseCurrentPopup();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The pads as they came: the General MIDI drum template in banks A and B, the actions in bank C (the same as Reset pads).");
                std::string to_delete, to_rename_from, to_rename_to;
                for (const std::string& n : g_preset_names) {
                    if (ImGui::Selectable(n.c_str(), g_preset_current == n)) {
                        PadSet np;  int missing = 0;  std::string err;
                        if (padpreset::load(n, np, missing, err)) load_set(np, n, missing);
                        else ui_toast(err, true);
                        ImGui::CloseCurrentPopup();
                    }
                    if (ImGui::IsItemHovered()) {
                        int sp = 0, ms = 0;
                        if (padpreset::summary(n, sp, ms)) ImGui::SetTooltip("%d sample pad(s)%s", sp, ms ? (", " + std::to_string(ms) + " file(s) not found").c_str() : "");
                    }
                    if (ImGui::BeginPopupContextItem(("##pd" + n).c_str())) {
                        static char rn[80];
                        if (ImGui::IsWindowAppearing()) { std::snprintf(rn, sizeof rn, "%s", n.c_str());  ImGui::SetKeyboardFocusHere(); }
                        ImGui::SetNextItemWidth(180.0f);
                        const bool enter = ImGui::InputText("##rename", rn, sizeof rn, ImGuiInputTextFlags_EnterReturnsTrue);
                        ImGui::SameLine();
                        if (ImGui::Button("Rename") || enter) { to_rename_from = n;  to_rename_to = rn;  ImGui::CloseCurrentPopup(); }
                        if (ImGui::MenuItem("Save as file...")) { g_pads_export_name = n;  open_browser(fb_pads_save, "Save pads preset as a file", padpreset::EXT, g_pads_io_dir.empty() ? project_dir() : g_pads_io_dir, n + padpreset::EXT);  ImGui::CloseCurrentPopup(); }
                        if (ImGui::MenuItem("Delete preset")) to_delete = n;
                        ImGui::EndPopup();
                    }
                }
                if (!to_delete.empty()) { padpreset::remove(to_delete);  if (g_preset_current == to_delete) g_preset_current.clear();  g_preset_names = padpreset::list(); }
                if (!to_rename_from.empty()) {
                    std::string err;
                    if (padpreset::rename(to_rename_from, to_rename_to, err)) {
                        if (g_preset_current == to_rename_from) g_preset_current = padpreset::clean_name(to_rename_to);
                        g_preset_names = padpreset::list();
                    } else ui_toast(err, true);
                }
            }
            ImGui::EndChild();
            if (ImGui::Button("Open file...")) { open_browser(fb_pads_open, "Open a pads preset file", padpreset::EXT, g_pads_io_dir.empty() ? project_dir() : g_pads_io_dir);  ImGui::CloseCurrentPopup(); }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Load a .pads file somebody sent you. It is kept in your presets too.\nIts samples must be in your samples folder (a package brings them).");
            ImGui::SameLine();
            if (ImGui::Button("Save as file...")) { g_pads_export_name.clear();  open_browser(fb_pads_save, "Save the pads as a file", padpreset::EXT, g_pads_io_dir.empty() ? project_dir() : g_pads_io_dir, "pads" + std::string(padpreset::EXT));  ImGui::CloseCurrentPopup(); }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Write the pads as they are now into a .pads file to share (right-click a preset to save that one).\nSamples are not inside it: use Export package for those.");
            ImGui::SameLine();
            ImGui::BeginDisabled(!have_before);
            if (ImGui::Button("Undo load")) { apply_pad_set(s, before);  have_before = false;  g_preset_current.clear();  ImGui::CloseCurrentPopup(); }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Put back the pads you had before the last preset was loaded (this session).");
            ImGui::Separator();
            static char name[80] = "";
            ImGui::SetNextItemWidth(180.0f);
            ImGui::InputTextWithHint("##presetname", "name for the current pads", name, sizeof name);
            ImGui::SameLine();
            const bool exists = std::find(g_preset_names.begin(), g_preset_names.end(), padpreset::clean_name(name)) != g_preset_names.end();
            ImGui::BeginDisabled(padpreset::clean_name(name).empty());
            if (ImGui::Button(exists ? "Replace" : "Save")) {
                std::string err;
                if (padpreset::save(name, ps, err)) { g_preset_current = padpreset::clean_name(name);  ui_toast("Pads saved as the preset \"" + g_preset_current + "\"", false);  g_preset_names = padpreset::list();  name[0] = 0; }
                else ui_toast(err, true);
            }
            ImGui::EndDisabled();
            ImGui::EndPopup();
        }
        tb.next(TbWrap::btn("Collect samples"));
        ImGui::BeginDisabled(!any_outside || g_col.on || g_copy.running());
        if (ImGui::Button("Collect samples")) collect_start(s);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Copy the samples of all pads (every bank) that are not in the samples folder yet into it, and let the pads use the copies,\nso the sounds stay even if the originals are moved or deleted. A file that is already there is reused.%s",
                              any_outside ? "" : "\nNothing to collect: every sample pad already uses a file in the samples folder.");
    }
    ImGui::Spacing();

    // the grid: 7 8 9 / 4 5 6 / 1 2 3
    const float gap = gs.ItemSpacing.x * 1.5f;
    const float pw = std::clamp((ImGui::GetContentRegionAvail().x - 2.0f * gap) / 3.0f, 70.0f, 170.0f);
    const float ph = std::clamp(ImGui::GetContentRegionAvail().y / 3.5f, 44.0f, 80.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    bool hovered_any = false, open_edit = false;
    static bool choose_sample = false;
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            const int idx = (2 - row) * 3 + col;                           // top row = pads 7 8 9 (index 6..8)
            const Pad& p = ps.pad[ps.bank][idx];
            if (col > 0) ImGui::SameLine(0.0f, gap);
            ImGui::PushID(idx);
            ImGui::InvisibleButton("##pad", ImVec2(pw, ph));
            if (ImGui::IsItemActivated()) s.pad_press(idx, true);          // the mouse plays it like the key
            if (ImGui::IsItemDeactivated()) s.pad_press(idx, false);
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { edit_idx = idx;  open_edit = true; }   // opened below, outside PushID: the popup id must match BeginPopup
            const bool hov = ImGui::IsItemHovered();
            hovered_any |= hov;
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            const bool down = s.pad_down[idx];
            pad_min[idx] = a;  pad_max[idx] = b;
            const int slot = ps.bank * PAD_COUNT + idx;
            int smp_status = 0, smp_state = 0;                             // a sample pad: 0 empty, 1 loaded, 2 failed; idle / armed / playing
            if (p.type == PAD_SAMPLE) {
                smp_status = p.path.empty() ? 0 : audio_sample_ensure(slot, p.path);   // (cached: it only reads the file when the path is new)
                smp_state = audio_sample_state(slot);
            }
            ImU32 fill = p.type == PAD_NOTE ? IM_COL32(150, 80, 45, 255) : p.type == PAD_ACTION ? IM_COL32(50, 100, 165, 255)
                       : p.type == PAD_SAMPLE ? (smp_status == 2 ? IM_COL32(120, 40, 40, 255) : smp_status == 1 ? IM_COL32(32, 108, 88, 255) : IM_COL32(40, 70, 64, 255))
                       : IM_COL32(48, 48, 56, 255);
            if (hov) fill = ImColor(ImGui::ColorConvertU32ToFloat4(fill).x + 0.07f, ImGui::ColorConvertU32ToFloat4(fill).y + 0.07f, ImGui::ColorConvertU32ToFloat4(fill).z + 0.07f, 1.0f);
            if (down) fill = p.type == PAD_ACTION ? IM_COL32(110, 170, 240, 255) : p.type == PAD_SAMPLE ? IM_COL32(90, 220, 180, 255) : IM_COL32(255, 175, 100, 255);
            else if (smp_state == smp::PLAYING) fill = IM_COL32(48, 150, 120, 255);
            else if (smp_state == smp::ARMED && std::fmod(ImGui::GetTime(), 0.5) < 0.25) fill = IM_COL32(200, 160, 60, 255);   // waiting for the beat: blinks
            dl->AddRectFilled(a, b, fill, 6.0f);
            dl->AddRect(a, b, down ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 255, 255, 50), 6.0f, 0, down ? 2.0f : 1.0f);
            char num[16];  std::snprintf(num, sizeof num, "%d", idx + 1);
            dl->AddText(ImVec2(a.x + 7.0f, a.y + 4.0f), IM_COL32(255, 255, 255, 150), num);
            const bool light = down && p.type != PAD_ACTION;               // a bright pad gets dark text
            if (p.type == PAD_SAMPLE && smp_status == 1) {                 // the waveform, and a line where the sample is now
                const std::vector<float>& pk = audio_sample_peaks(slot);
                if (!pk.empty()) {
                    const float x0 = a.x + 6.0f, x1 = b.x - 6.0f, my = (a.y + b.y) * 0.5f - 2.0f, hh = std::max(4.0f, (b.y - a.y) * 0.30f);
                    const int cols = std::max(2, (int)(x1 - x0));
                    const ImU32 wc = light ? IM_COL32(10, 40, 30, 150) : IM_COL32(255, 255, 255, 80);
                    for (int i = 0; i < cols; ++i) {
                        const int k = std::min((int)pk.size() - 1, (int)((long long)i * (int)pk.size() / cols));
                        const float h = std::max(0.5f, std::min(1.0f, pk[(size_t)k] * 1.2f) * hh);      // (a little boosted: quiet samples stay visible)
                        dl->AddLine(ImVec2(x0 + (float)i, my - h), ImVec2(x0 + (float)i, my + h), wc);
                    }
                    if (smp_state == smp::PLAYING) {
                        const float px = x0 + (x1 - x0) * audio_sample_progress(slot);
                        dl->AddLine(ImVec2(px, a.y + 3.0f), ImVec2(px, b.y - 3.0f), IM_COL32(255, 255, 255, 230), 2.0f);
                    }
                }
            }
            if (p.type == PAD_SAMPLE && smp_status != 0) {                 // small tag: the mode, and when it starts
                static const char* MT[3] = { "ONE", "HOLD", "LOOP" };  static const char* ST[3] = { "", " beat", " bar" };
                char tag[24];  std::snprintf(tag, sizeof tag, "%s%s", MT[std::clamp(p.mode, 0, 2)], ST[std::clamp(p.sync, 0, 2)]);
                dl->AddText(ImVec2(b.x - 6.0f - ImGui::CalcTextSize(tag).x, a.y + 4.0f), light ? IM_COL32(10, 40, 30, 200) : IM_COL32(255, 255, 255, 140), tag);
            }
            const char* lab = pad_label(p);                                // shrinks to fit
            if (p.type == PAD_SAMPLE && smp_status == 2) lab = "missing";
            else if (p.type == PAD_SAMPLE && p.path.empty()) lab = "Sample: right-click";
            ImFont* font = ImGui::GetFont();
            const float base = ImGui::GetFontSize();
            const ImVec2 full = font->CalcTextSizeA(base, FLT_MAX, 0.0f, lab);
            const float size = full.x > pw - 12.0f ? std::max(8.0f, base * (pw - 12.0f) / full.x) : base;
            const ImVec2 sz = font->CalcTextSizeA(size, FLT_MAX, 0.0f, lab);
            const float ty = p.type == PAD_SAMPLE && smp_status == 1 ? b.y - sz.y - 4.0f : (a.y + b.y - sz.y) * 0.5f + 4.0f;   // a loaded sample: the name under its waveform
            dl->AddText(font, size, ImVec2((a.x + b.x - sz.x) * 0.5f, ty), down && p.type != PAD_ACTION ? IM_COL32(20, 20, 22, 255) : IM_COL32(255, 255, 255, 240), lab);
            if (p.type == PAD_NOTE) {
                char n2[8];  std::snprintf(n2, sizeof n2, "%d", p.value);
                dl->AddText(ImVec2(b.x - 6.0f - ImGui::CalcTextSize(n2).x, a.y + 4.0f), IM_COL32(255, 255, 255, 110), n2);
            }
            ImGui::PopID();
        }
    }
    if (open_edit) ImGui::OpenPopup("##padedit");
    if (hovered_any) ui_hint("Pad: click plays it | right-click programs it | drop a WAV, FLAC or MP3 file on a pad to load it | Numpad 1-9 play, Numpad 0 = next bank");

    // a file dropped on the window: the sample of the pad under the pointer
    if (!g_drop_path.empty()) {
        const fs::path dp = g_drop_path;
        const ImVec2 mp((float)g_drop_x, (float)g_drop_y);
        g_drop_path.clear();
        int hit = -1;
        for (int i = 0; i < PAD_COUNT; ++i) if (mp.x >= pad_min[i].x && mp.x < pad_max[i].x && mp.y >= pad_min[i].y && mp.y < pad_max[i].y) hit = i;
        if (!sample_extension_ok(dp)) ui_toast("Use a WAV, FLAC or MP3 file", true);
        else if (hit < 0) ui_toast("Drop the file onto one of the pads", true);
        else { edit_idx = hit;  set_pad_sample(s, ps.bank, hit, dp); }
    }

    // programming one pad
    if (ImGui::BeginPopup("##padedit")) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();   // Esc closes it (the program takes the key from ImGui otherwise)
        Pad& p = ps.pad[ps.bank][edit_idx];
        ImGui::TextDisabled("Pad %d, bank %c", edit_idx + 1, 'A' + ps.bank);
        int type = p.type;
        ImGui::SetNextItemWidth(160.0f);
        const int edit_slot = ps.bank * PAD_COUNT + edit_idx;
        if (ImGui::Combo("##padtype", &type, "Empty\0Drum / note\0Action\0Sample\0")) {
            if (type != p.type) {
                if (p.type == PAD_SAMPLE) audio_sample_ensure(edit_slot, "");               // the old sample is let go
                if (type == PAD_SAMPLE) { p = Pad{};  p.type = PAD_SAMPLE; }
                else { p.type = type;  p.value = type == PAD_NOTE ? 36 : 0; }
            }
        }
        if (p.type == PAD_NOTE) {
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::BeginCombo("##paddrum", pad_drum_name(p.value))) {
                for (int n = 35; n <= 81; ++n) {
                    char it[48];  std::snprintf(it, sizeof it, "%d  %s", n, pad_drum_name(n));
                    if (ImGui::Selectable(it, n == p.value)) p.value = n;
                    if (n == p.value) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::SetNextItemWidth(110.0f);
            ImGui::InputInt("note", &p.value, 1, 12);
            p.value = std::clamp(p.value, 0, 127);
        } else if (p.type == PAD_ACTION) {
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::BeginCombo("##padact", pad_action_name(p.value))) {
                for (int a = 0; a < PA_COUNT; ++a) if (ImGui::Selectable(pad_action_name(a), a == p.value)) p.value = a;
                ImGui::EndCombo();
            }
        } else if (p.type == PAD_SAMPLE) {
            std::string smsg;  double secs = 0.0;
            const int st = p.path.empty() ? 0 : audio_sample_ensure(edit_slot, p.path, &smsg, &secs);
            if (ImGui::Button("Choose file...", ImVec2(160.0f, 0))) choose_sample = true;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pick a WAV, FLAC or MP3 file (120 seconds at most).\nYou can also drop a file on the pad.");
            if (st == 1) {
                ImGui::TextDisabled("%s", fit_text(ImGui::GetFontSize(), 220.0f, pad_label(p)).c_str());
                ImGui::TextDisabled("%.1f seconds", secs);
                if (!smsg.empty()) ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "%s", smsg.c_str());
            } else if (st == 2) {
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 18.0f);
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.40f, 1.0f), "%s", smsg.c_str());
                ImGui::TextDisabled("%s", p.path.c_str());
                ImGui::PopTextWrapPos();
                if (ImGui::Button("Try again")) { audio_sample_reload(edit_slot);  audio_sample_ensure(edit_slot, p.path); }
                if (ImGui::IsItemHovered()) ui_hint("Reads the file again (after you put it back)");
            }
            ImGui::SetNextItemWidth(160.0f);
            ImGui::Combo("##padmode", &p.mode, "One-shot\0Hold\0Loop\0");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("One-shot: plays to the end (press again to restart).\nHold: plays while the key is down.\nLoop: press to start, press again to stop.");
            ImGui::SetNextItemWidth(160.0f);
            ImGui::Combo("##padsync", &p.sync, "Start at once\0Start on the next beat\0Start on the next bar\0");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("While the song plays, the sample can wait for the next beat or bar so it stays in time.\nWhen the song is stopped it always starts at once.");
            float pct = p.gain * 100.0f;
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::SliderFloat("##padgain", &pct, 0.0f, 100.0f, "Volume %.0f%%", ImGuiSliderFlags_AlwaysClamp)) p.gain = pct / 100.0f;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Volume of this sample (the master volume comes on top).");
            {                                                                    // reverb / chorus sends, like the bars on a Mixer strip
                FxSettings fxs;  fx_get(fxs);
                const float bh = ImGui::GetFrameHeight();
                send_bar("##padrev", ImGui::GetCursorScreenPos(), 160.0f, bh, &p.send_rev, "Rev", IM_COL32(90, 150, 240, 255), fxs.reverb_on);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Reverb send: how much of this sample goes into the reverb%s.\nDrag or click to set, wheel = 5 %% (Shift 1 %%), double-click = 0.\nThe reverb itself is set in the Effects tab.", fxs.reverb_on ? "" : " (it is off in the Effects tab now)");
                send_bar("##padcho", ImGui::GetCursorScreenPos(), 160.0f, bh, &p.send_cho, "Cho", IM_COL32(170, 120, 240, 255), fxs.chorus_on);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Chorus send: how much of this sample goes into the chorus%s.\nDrag or click to set, wheel = 5 %% (Shift 1 %%), double-click = 0.\nThe chorus itself is set in the Effects tab.", fxs.chorus_on ? "" : " (it is off in the Effects tab now)");
                audio_sample_set_sends(edit_slot, p.send_rev, p.send_cho);                   // live: a playing loop follows it
            }
        }
        ImGui::EndPopup();
    }
    if (choose_sample) {                                                   // the file browser opens outside the popup
        g_sample_bank = ps.bank;  g_sample_idx = edit_idx;
        fb_sample.SetTitle("Choose a sample (WAV, FLAC, MP3)");
        fb_sample.SetWindowSize(520, 330);
        fb_sample.SetTypeFilters({ ".wav", ".flac", ".mp3" });
        std::error_code ec;
        if (g_sample_dir.empty() || !fs::is_directory(g_sample_dir, ec)) { const char* home = std::getenv("HOME"); g_sample_dir = home ? fs::path(home) : fs::current_path(ec); }
        fb_sample.SetDirectory(g_sample_dir);
        fb_sample.Open();
        choose_sample = false;
    }
    (void)io;

    ImGui::Spacing();
    ImGui::PushTextWrapPos(0.0f);                                          // long notes wrap instead of running out of the window
    ImGui::TextDisabled("Left-click a pad to play it, right-click to program it. The pads are saved with the program settings, not with a project.");
    ImGui::TextDisabled("A drum pad plays the note on the channel above at that channel's velocity; with recording on it is recorded there.");
    ImGui::TextDisabled("A sample pad plays a WAV, FLAC or MP3 file (right-click > Sample, or drop a file on the pad). Samples go through the master volume, EQ and limiter; they are not recorded and not in the WAV export."); 
    ImGui::PopTextWrapPos();
}

// ---- Effects tab: the equalizer (graph + live spectrum) ----
static ImU32 eq_band_color(int i, int alpha = 255) {
    static const ImU32 c[fx::EQ_MAX_BANDS] = {
        IM_COL32(255, 110, 110, 255), IM_COL32(255, 175, 80, 255), IM_COL32(240, 220, 90, 255), IM_COL32(130, 220, 110, 255),
        IM_COL32(90, 210, 200, 255),  IM_COL32(100, 160, 255, 255), IM_COL32(170, 130, 255, 255), IM_COL32(240, 130, 220, 255) };
    ImU32 v = c[std::clamp(i, 0, (int)fx::EQ_MAX_BANDS - 1)];
    return (v & 0x00FFFFFFu) | ((ImU32)alpha << 24);
}

static void draw_eq_graph(fx::EqParams& eq, float width, float height, int spectrum_src, int& sel) {      // spectrum_src: -2 none, -1 final output, 0..15 one channel
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float sr = (float)g_sample_rate;
    const float lh = ImGui::GetTextLineHeight();
    const float left = ImGui::CalcTextSize("+18").x + 8.0f, bottom = lh + 6.0f;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const ImVec2 p0(o.x + left, o.y + 4.0f), p1(o.x + width - 6.0f, o.y + height - bottom);
    const float W = std::max(1.0f, p1.x - p0.x), H = std::max(1.0f, p1.y - p0.y), mid = p0.y + H * 0.5f;
    const float alpha = eq.on ? 1.0f : 0.45f;
    auto fx_to_x = [&](float f) { return p0.x + W * std::log10(std::max(f, 1.0f) / fx::EQ_FMIN) / 3.0f; };            // 20 Hz .. 20 kHz = 3 decades
    auto x_to_f  = [&](float x) { return fx::EQ_FMIN * std::pow(10.0f, 3.0f * std::clamp((x - p0.x) / W, 0.0f, 1.0f)); };
    auto g_to_y  = [&](float g) { return mid - g / fx::EQ_GAIN_MAX * (H * 0.5f); };
    auto y_to_g  = [&](float y) { return std::clamp((mid - y) / (H * 0.5f) * fx::EQ_GAIN_MAX, -fx::EQ_GAIN_MAX, fx::EQ_GAIN_MAX); };

    dl->AddRectFilled(p0, p1, IM_COL32(18, 20, 26, 255), 3.0f);
    dl->PushClipRect(p0, p1, true);

    // spectrum of the final output (or of the chosen channel, after its equalizer), behind everything (floor -80 dB, a full-scale sine reaches the top)
    if (spectrum_src >= -1) {
        static float raw[fx::SPECTRUM_N], db[fx::SPECTRUM_N / 2], sm[fx::SPECTRUM_N / 2];
        static bool first = true;
        static int last_src = -2;
        if (spectrum_src != last_src) { first = true;  last_src = spectrum_src; }          // another source: start the bars afresh
        spectrum_get(raw, spectrum_src);
        fx::spectrum_db(raw, db);
        const float fall = 45.0f * io.DeltaTime;                                  // dB per frame the bars fall
        for (int k = 0; k < fx::SPECTRUM_N / 2; ++k) { sm[k] = first ? db[k] : std::max(db[k], sm[k] - fall);  }
        first = false;
        const int cols = (int)W;
        const float bin_hz = sr / (float)fx::SPECTRUM_N;
        for (int i = 0; i < cols; ++i) {
            const float f0 = fx::EQ_FMIN * std::pow(10.0f, 3.0f * (float)i / (float)cols);
            const float f1 = fx::EQ_FMIN * std::pow(10.0f, 3.0f * (float)(i + 1) / (float)cols);
            const float k0 = f0 / bin_hz, k1 = f1 / bin_hz;
            float v;
            if (k1 - k0 < 1.0f) {                                                    // narrower than a bin: interpolate
                const float kc = 0.5f * (k0 + k1);
                const int a = std::clamp((int)kc, 0, fx::SPECTRUM_N / 2 - 2);
                const float t = kc - (float)a;
                v = sm[a] * (1.0f - t) + sm[a + 1] * t;
            } else {
                v = -200.0f;
                for (int k = std::max(0, (int)k0); k <= std::min(fx::SPECTRUM_N / 2 - 1, (int)k1); ++k) v = std::max(v, sm[k]);
            }
            const float h = std::clamp((v + 80.0f) / 80.0f, 0.0f, 1.0f) * H;
            if (h > 0.5f) dl->AddRectFilled(ImVec2(p0.x + (float)i, p1.y - h), ImVec2(p0.x + (float)i + 1.0f, p1.y), IM_COL32(90, 150, 230, 70));
        }
    }

    // grid
    static const float fgrid[] = { 50, 100, 200, 500, 1000, 2000, 5000, 10000 };
    for (float f : fgrid) dl->AddLine(ImVec2(fx_to_x(f), p0.y), ImVec2(fx_to_x(f), p1.y), IM_COL32(255, 255, 255, 18));
    for (int g = -18; g <= 18; g += 6) dl->AddLine(ImVec2(p0.x, g_to_y((float)g)), ImVec2(p1.x, g_to_y((float)g)), g == 0 ? IM_COL32(255, 255, 255, 70) : IM_COL32(255, 255, 255, 18));

    // the curve (sum of all bands), filled towards 0 dB
    constexpr int NPTS = 256;
    ImVec2 pts[NPTS];
    for (int i = 0; i < NPTS; ++i) {
        const float f = fx::EQ_FMIN * std::pow(10.0f, 3.0f * (float)i / (float)(NPTS - 1));
        float g = 0.0f;
        for (int b = 0; b < eq.bands; ++b) g += fx::eq_band_db(eq.b[b], f, sr);
        pts[i] = ImVec2(p0.x + W * (float)i / (float)(NPTS - 1), g_to_y(std::clamp(g, -fx::EQ_GAIN_MAX * 1.5f, fx::EQ_GAIN_MAX * 1.5f)));
    }
    const int curve_mode = std::clamp(g_prefs.eq_curve, 0, 2);                      // 0 total, 1 each band, 2 both
    if (curve_mode != 0) {                                                          // every band's own curve, in the band's colour
        for (int b = 0; b < eq.bands; ++b) {
            ImVec2 bp[NPTS];
            for (int i = 0; i < NPTS; ++i) {
                const float f = fx::EQ_FMIN * std::pow(10.0f, 3.0f * (float)i / (float)(NPTS - 1));
                const float g = fx::eq_band_db(eq.b[b], f, sr);
                bp[i] = ImVec2(p0.x + W * (float)i / (float)(NPTS - 1), g_to_y(std::clamp(g, -fx::EQ_GAIN_MAX * 1.5f, fx::EQ_GAIN_MAX * 1.5f)));
            }
            const bool is_sel = b == sel;
            if (curve_mode == 1)
                for (int i = 0; i + 1 < NPTS; ++i)
                    dl->AddQuadFilled(ImVec2(bp[i].x, mid), bp[i], bp[i + 1], ImVec2(bp[i + 1].x, mid), eq_band_color(b, (int)((is_sel ? 55 : 28) * alpha)));
            dl->AddPolyline(bp, NPTS, eq_band_color(b, (int)((is_sel ? 255 : 190) * alpha)), ImDrawFlags_None, is_sel ? 2.2f : 1.4f);
        }
    }
    if (curve_mode != 1) {                                                          // the sum of all bands, filled towards 0 dB
        for (int i = 0; i + 1 < NPTS; ++i) {
            const ImVec2 a = pts[i], b = pts[i + 1];
            dl->AddQuadFilled(ImVec2(a.x, mid), a, b, ImVec2(b.x, mid), IM_COL32(120, 200, 255, (int)(40 * alpha)));
        }
        dl->AddPolyline(pts, NPTS, IM_COL32(150, 215, 255, (int)(255 * alpha)), ImDrawFlags_None, 2.0f);
    }
    dl->PopClipRect();
    dl->AddRect(p0, p1, IM_COL32(255, 255, 255, 40), 3.0f);

    // labels
    static const struct { float f; const char* t; } fl[] = { {50,"50"}, {100,"100"}, {200,"200"}, {500,"500"}, {1000,"1k"}, {2000,"2k"}, {5000,"5k"}, {10000,"10k"} };
    for (auto& e : fl) {
        const float tw = ImGui::CalcTextSize(e.t).x, x = fx_to_x(e.f) - tw * 0.5f;
        if (x > p0.x && x + tw < p1.x) dl->AddText(ImVec2(x, p1.y + 3.0f), IM_COL32(150, 155, 170, 255), e.t);
    }
    for (int g = -18; g <= 18; g += 6) {
        char t[8];  std::snprintf(t, sizeof t, g == 0 ? "0" : "%+d", g);
        dl->AddText(ImVec2(p0.x - 4.0f - ImGui::CalcTextSize(t).x, g_to_y((float)g) - lh * 0.5f), IM_COL32(150, 155, 170, 255), t);
    }

    // interaction: drag a dot (frequency + gain), wheel over a dot = Q, double-click a dot = gain back to 0
    ImGui::InvisibleButton("##eqplot", ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    static int drag = -1;
    int hot = -1;
    if (hovered || drag >= 0) {
        float best = 14.0f * 14.0f;
        for (int b = 0; b < eq.bands; ++b) {
            const float bx = fx_to_x(eq.b[b].freq), by = fx::eq_type_has_gain(eq.b[b].type) ? g_to_y(eq.b[b].gain) : mid;
            const float d = (io.MousePos.x - bx) * (io.MousePos.x - bx) + (io.MousePos.y - by) * (io.MousePos.y - by);
            if (d < best) { best = d;  hot = b; }
        }
    }
    if (hot >= 0) ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);                   // the wheel over a dot changes its Q, it must not scroll the tab
    if (ImGui::IsItemActivated() && hot >= 0) { drag = hot;  sel = hot; }
    if (!ImGui::IsItemActive()) drag = -1;
    if (drag >= 0) {
        fx::EqBand& k = eq.b[drag];
        k.freq = x_to_f(io.MousePos.x);
        if (fx::eq_type_has_gain(k.type)) k.gain = y_to_g(io.MousePos.y);
        eq.on = true;
        hot = drag;
    } else if (hot >= 0 && hovered) {
        fx::EqBand& k = eq.b[hot];
        if (ImGui::IsMouseDoubleClicked(0) && fx::eq_type_has_gain(k.type)) { k.gain = 0.0f; eq.on = true; }
        if (io.MouseWheel != 0.0f) {                                              // keeps the wheel from also scrolling the page
            if (fx::eq_type_has_q(k.type)) k.q = std::clamp(k.q * std::pow(io.KeyShift ? 1.03f : 1.12f, io.MouseWheel), fx::EQ_Q_MIN, fx::EQ_Q_MAX);
            io.MouseWheel = 0.0f;  sel = hot;  eq.on = true;
        }
    }
    if (hovered || drag >= 0) ui_hint("Equalizer: drag a dot = frequency and gain | wheel over a dot = Q (Shift = finer) | double-click a dot = gain back to 0 dB");
    if (hot >= 0) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    // dots, drawn above the curve
    for (int b = 0; b < eq.bands; ++b) {
        const fx::EqBand& k = eq.b[b];
        const float bx = fx_to_x(k.freq), by = fx::eq_type_has_gain(k.type) ? g_to_y(k.gain) : mid;
        const bool on = b == hot || b == sel;
        dl->AddCircleFilled(ImVec2(bx, by), on ? 7.5f : 6.0f, eq_band_color(b, (int)(255 * alpha)));
        dl->AddCircle(ImVec2(bx, by), on ? 7.5f : 6.0f, b == sel ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 160), 0, b == sel ? 2.0f : 1.0f);
        char n[16];  std::snprintf(n, sizeof n, "%d", b + 1);
        const ImVec2 ts = ImGui::CalcTextSize(n);
        dl->AddText(ImVec2(bx - ts.x * 0.5f, by - ts.y * 0.5f), IM_COL32(20, 20, 24, 255), n);
    }
    if (hot >= 0) {
        const fx::EqBand& k = eq.b[hot];
        if (fx::eq_type_has_q(k.type)) ImGui::SetTooltip("Band %d: %s\n%.0f Hz   %+.1f dB   Q %.2f", hot + 1, fx::eq_type_name(k.type), k.freq, fx::eq_type_has_gain(k.type) ? k.gain : 0.0f, k.q);
        else ImGui::SetTooltip("Band %d: %s\n%.0f Hz", hot + 1, fx::eq_type_name(k.type), k.freq);
    }
}

// "Presets..." next to the equalizer's Reset button: a popup with the saved presets (click = load, x = delete), a name box to save the
// current bands, and Import / Export of a preset file. Loading a preset switches the equalizer on.
static void eq_presets_button(fx::EqParams& eq, int& sel) {
    static std::vector<std::string> names;
    static char nm[64];
    static std::string del_pending;                                               // the preset whose x was clicked once
    if (ImGui::Button("Presets...##eq")) { names = eqp::list();  del_pending.clear();  ImGui::OpenPopup("##eqpresets"); }
    if (ImGui::IsItemHovered()) ui_hint("Save the bands as a preset, load a saved one, or import / export a preset file");
    if (!ImGui::BeginPopup("##eqpresets")) return;
    const float w = 300.0f;
    ImGui::TextDisabled("Built-in presets");
    if (ImGui::BeginChild("##eqbuiltin", ImVec2(w, 6.0f * ImGui::GetFrameHeightWithSpacing() + 4.0f), ImGuiChildFlags_Borders)) {
        const auto& bl = eqp::builtins();
        for (size_t i = 0; i < bl.size(); ++i) {
            ImGui::PushID(1000 + (int)i);
            if (ImGui::Selectable(bl[i].name)) {
                eq = bl[i].p;  eq.on = true;  sel = 0;
                ui_toast(std::string("Equalizer preset: ") + bl[i].name, false);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Load \"%s\" into the equalizer (%d bands). Change it and use Save to keep your own version.", bl[i].name, bl[i].p.bands);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::TextDisabled("Saved presets");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Kept as plain text files in\n%s", eqp::dir().string().c_str());
    bool began = false;                                                           // BeginChild was called: EndChild is due, even if the list became empty by a delete
    if (names.empty()) ImGui::TextDisabled("(none yet)");
    else if (began = true, ImGui::BeginChild("##eqplist", ImVec2(w, std::min((float)names.size(), 8.0f) * ImGui::GetFrameHeightWithSpacing() + 4.0f), ImGuiChildFlags_Borders)) {
        for (size_t i = 0; i < names.size(); ++i) {
            ImGui::PushID((int)i);
            const std::string name = names[i];
            const float bw = ImGui::CalcTextSize("Delete?").x + 12.0f;
            if (ImGui::Selectable(name.c_str(), false, ImGuiSelectableFlags_None, ImVec2(w - bw - 24.0f, 0))) {
                fx::EqParams q = eq;  std::string m;
                if (eqp::load(name, q, m)) { eq = q;  eq.on = true;  sel = 0;  std::snprintf(nm, sizeof nm, "%s", name.c_str());  ui_toast("Equalizer preset: " + name, false);  ImGui::CloseCurrentPopup(); }
                else ui_toast(m, true);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Load \"%s\" into the equalizer.", name.c_str());
            ImGui::SameLine();
            const bool ask = del_pending == name;
            if (ImGui::SmallButton(ask ? "Delete?" : "x")) {
                if (ask) { eqp::remove(name);  names = eqp::list();  del_pending.clear(); }
                else del_pending = name;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(ask ? "Click again to delete the preset file." : "Delete this preset (asks once more).");
            ImGui::PopID();
            if (i < names.size() && names[i] != name) break;                      // the list changed under us
        }
    }
    if (began) ImGui::EndChild();
    ImGui::Separator();
    ImGui::TextUnformatted("Save the current bands as:");
    ImGui::SetNextItemWidth(w - 60.0f);
    bool save = ImGui::InputTextWithHint("##eqpname", "name", nm, sizeof nm, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Save##eqp")) save = true;
    const std::string clean = eqp::clean_name(nm);
    if (!clean.empty() && eqp::exists(clean)) ImGui::TextDisabled("A preset with this name is replaced.");
    if (save) {
        std::string m;
        if (clean.empty()) ui_toast("Type a name for the preset", true);
        else if (eqp::save(clean, eq, m)) { names = eqp::list();  ui_toast("Saved equalizer preset \"" + clean + "\"", false);  std::snprintf(nm, sizeof nm, "%s", clean.c_str()); }
        else ui_toast(m, true);
    }
    ImGui::Separator();
    auto io_dir = []() { if (g_eq_io_dir.empty()) { const char* h = std::getenv("HOME");  g_eq_io_dir = h && *h ? fs::path(h) : fs::path("."); }  return g_eq_io_dir; };
    if (ImGui::Button("Import...##eqp")) { open_browser(fb_eq_import, "Import equalizer preset", ".*", io_dir());  ImGui::CloseCurrentPopup(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Read a preset file: its bands go into the equalizer, and a copy is kept in the saved presets.");
    ImGui::SameLine();
    if (ImGui::Button("Export...##eqp")) {
        const std::string stem = clean.empty() ? std::string("equalizer") : clean;
        open_browser(fb_eq_export, "Export equalizer preset", eqp::EXT, io_dir(), stem + eqp::EXT);
        ImGui::CloseCurrentPopup();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Write the current bands to a preset file you can share.");
    ImGui::EndPopup();
}

static void draw_effects_tab(Synth& s) {
    static bool show_spectrum = true;
    static int sel = 0;
    static int last_target = -1;
    FxSettings f;  fx_get(f);
    const FxSettings before = f;
    g_eq_target = std::clamp(g_eq_target, -1, AUDIO_CHANNELS - 1);
    if (g_eq_target != last_target) { sel = 0;  last_target = g_eq_target; }
    fx::EqParams& eq = g_eq_target < 0 ? f.eq : f.ch_eq[g_eq_target];
    sel = std::clamp(sel, 0, eq.bands - 1);

    // ---- Reverb and Chorus: send effects. Each channel decides how much it sends (the Rev / Cho bars on its Mixer strip). ----
    {
        const float W = ImGui::GetContentRegionAvail().x, gapx = ImGui::GetStyle().ItemSpacing.x;
        const float rev_w = std::floor((W - gapx) * 0.60f), cho_w = W - gapx - rev_w;
        const float kd = std::floor(40.0f * g_prefs.knob_scale / 100.0f);
        char tx[16];
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(1.0f, 1.0f, 1.0f, 0.045f));
        if (ImGui::BeginChild("##fxrev", ImVec2(rev_w, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
            ImGui::Checkbox("Reverb", &f.reverb_on);
            if (ImGui::IsItemHovered()) ui_hint("Reverb: the sound of a room. Each channel sends some of itself to it (the Rev bar on its Mixer strip); nothing is heard until a channel sends");
            fx::ReverbParams& r = f.reverb;
            {   // how long the tail rings (it falls by 60 dB in this time; with DAMP up the highs die sooner)
                char tl[32];  std::snprintf(tl, sizeof tl, "Tail: about %.1f s", fx::reverb_tail_seconds(r));
                ImGui::SameLine();
                ImGui::TextDisabled("%s", tl);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("How long the reverb rings on after the sound stops: the time it takes to fall by 60 dB\n(the lows; with DAMP up the highs die sooner). Set by SIZE and PRE.");
            }
            const fx::ReverbParams d;
            ImGui::BeginDisabled(!f.reverb_on);
            std::snprintf(tx, sizeof tx, "%.0f", r.size * 100.0f);
            Knob("##rsize", "SIZE", &r.size, 0.0f, 1.0f, d.size, tx, kd);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Room size: how long the tail rings (0 = a small booth, 100 = a hall).\nDouble-click to reset.");
            ImGui::SameLine();
            std::snprintf(tx, sizeof tx, "%.0f", r.damp * 100.0f);
            Knob("##rdamp", "DAMP", &r.damp, 0.0f, 1.0f, d.damp, tx, kd);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Damping: how fast the highs die away in the tail (more = darker, softer).\nDouble-click to reset.");
            ImGui::SameLine();
            std::snprintf(tx, sizeof tx, "%.0f", r.width * 100.0f);
            Knob("##rwidth", "WIDTH", &r.width, 0.0f, 1.0f, d.width, tx, kd);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Stereo width of the tail (0 = mono, 100 = full stereo).\nDouble-click to reset.");
            ImGui::SameLine();
            std::snprintf(tx, sizeof tx, "%.0f", r.predelay_ms);
            Knob("##rpre", "PRE", &r.predelay_ms, 0.0f, 100.0f, d.predelay_ms, tx, kd, false, 1.0f);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Pre-delay in milliseconds: a gap before the reverb starts, which keeps the dry sound clear.\nDouble-click to reset.");
            ImGui::SameLine();
            std::snprintf(tx, sizeof tx, "%.0f", r.mix * 100.0f);
            Knob("##rmix", "MIX", &r.mix, 0.0f, 1.0f, d.mix, tx, kd);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("How loud the reverb is in the output (on top of each channel's send).\nDouble-click to reset.");
            ImGui::EndDisabled();
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild("##fxcho", ImVec2(cho_w, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
            ImGui::Checkbox("Chorus", &f.chorus_on);
            if (ImGui::IsItemHovered()) ui_hint("Chorus: a slow, wide shimmer that thickens a sound. Each channel sends some of itself to it (the Cho bar on its Mixer strip)");
            fx::ChorusParams& ch = f.chorus;
            const fx::ChorusParams d;
            ImGui::BeginDisabled(!f.chorus_on);
            std::snprintf(tx, sizeof tx, "%.1f", ch.rate);
            Knob("##crate", "RATE", &ch.rate, 0.1f, 5.0f, d.rate, tx, kd);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Speed of the wobble in Hz (0.1 - 5).\nDouble-click to reset.");
            ImGui::SameLine();
            std::snprintf(tx, sizeof tx, "%.0f", ch.depth * 100.0f);
            Knob("##cdepth", "DEPTH", &ch.depth, 0.0f, 1.0f, d.depth, tx, kd);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("How much the pitch wobbles (more = stronger, more seasick).\nDouble-click to reset.");
            ImGui::SameLine();
            std::snprintf(tx, sizeof tx, "%.0f", ch.mix * 100.0f);
            Knob("##cmix", "MIX", &ch.mix, 0.0f, 1.0f, d.mix, tx, kd);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("How loud the chorus is in the output (on top of each channel's send).\nDouble-click to reset.");
            ImGui::EndDisabled();
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    ImGui::SeparatorText("Equalizer");
    {   // which equalizer: the master (the whole output) or one channel's own
        std::string cur = g_eq_target < 0 ? std::string("Master (whole output)") : ch_item(s, g_eq_target, "");
        if (g_eq_target >= 0 && f.ch_eq[g_eq_target].on) cur += "  [on]";
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Equalizer for");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(260.0f);
        if (ImGui::BeginCombo("##eqtarget", cur.c_str())) {
            if (ImGui::Selectable("Master (whole output)", g_eq_target < 0)) g_eq_target = -1;
            for (int c = 0; c < AUDIO_CHANNELS; ++c) {
                std::string t = ch_item(s, c, "");
                if (f.ch_eq[c].on) t += "  [on]";
                ImGui::PushID(c);
                if (ImGui::Selectable(t.c_str(), g_eq_target == c)) g_eq_target = c;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The master equalizer works on the whole output. A channel's own equalizer works on that channel alone,\nbefore its Rev / Cho sends (use it to fix one instrument). Channel equalizers are off until you switch them on.");
    }
    ImGui::Checkbox("On##eq", &eq.on);
    if (ImGui::IsItemHovered()) ui_hint(g_eq_target < 0 ? "Equalizer on the whole output, before the master volume. Off = the sound goes through untouched"
                                                       : "This channel's own equalizer (off = the channel goes through untouched)");
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::Checkbox("Spectrum", &show_spectrum);
    ImGui::SameLine();
    {
        static const char* CURVES[] = { "Total curve", "Each band", "Total + bands" };
        ImGui::SetNextItemWidth(120.0f);
        ImGui::Combo("##eqcurve", &g_prefs.eq_curve, CURVES, 3);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("What the graph draws: the total response of all bands, the curve of each band on its own (in the band's colour), or both.");
    }
    if (ImGui::IsItemHovered()) ui_hint("Live spectrum behind the curve (20 Hz - 20 kHz, floor -80 dB): the final output for the master, the channel's own sound (after its equalizer) for a channel");
    ImGui::SameLine(0.0f, 16.0f);
    if (ImGui::Button("Reset##eq")) { const bool was = eq.on; eq.reset(); eq.on = was; }
    if (ImGui::IsItemHovered()) ui_hint("Put all bands back to flat (0 dB) at their default frequencies");
    ImGui::SameLine(0.0f, 16.0f);
    eq_presets_button(eq, sel);
    ImGui::SameLine();
    {   // copy the shown equalizer (the master's or a channel's) onto other channels
        static bool pick[AUDIO_CHANNELS];
        if (ImGui::Button("Copy to...##eq")) {
            for (int c = 0; c < AUDIO_CHANNELS; ++c) pick[c] = false;
            ImGui::OpenPopup("##eqcopy");
        }
        if (ImGui::IsItemHovered()) ui_hint("Copy this equalizer (bands and on / off) onto other channels, replacing theirs");
        if (ImGui::BeginPopup("##eqcopy")) {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
            ImGui::TextDisabled("Copy %s to:", g_eq_target < 0 ? "the master equalizer" : ch_text(s, g_eq_target).c_str());
            const float cw = ImGui::CalcTextSize("00  A long channel name").x + ImGui::GetFrameHeight() + 8.0f;
            int picked = 0;
            for (int c = 0; c < AUDIO_CHANNELS; ++c) {
                if (c % 2) ImGui::SameLine(cw + 8.0f);
                ImGui::BeginDisabled(c == g_eq_target);                                 // not onto itself
                ImGui::PushID(c);
                std::string t = ch_item(s, c, "");
                if (f.ch_eq[c].on) t += " [on]";
                ImGui::Checkbox(t.c_str(), &pick[c]);
                ImGui::PopID();
                ImGui::EndDisabled();
                if (pick[c] && c != g_eq_target) ++picked;
            }
            if (ImGui::SmallButton("All")) for (int c = 0; c < AUDIO_CHANNELS; ++c) pick[c] = c != g_eq_target;
            ImGui::SameLine();
            if (ImGui::SmallButton("None")) for (int c = 0; c < AUDIO_CHANNELS; ++c) pick[c] = false;
            ImGui::Separator();
            ImGui::BeginDisabled(picked == 0);
            char lab[48];  std::snprintf(lab, sizeof lab, picked == 1 ? "Copy to 1 channel" : "Copy to %d channels", picked);
            if (ImGui::Button(lab)) {
                for (int c = 0; c < AUDIO_CHANNELS; ++c) if (pick[c] && c != g_eq_target) f.ch_eq[c] = eq;
                ui_toast(std::string("Copied the equalizer to ") + std::to_string(picked) + (picked == 1 ? " channel" : " channels"), false);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::BeginDisabled(eq.bands >= fx::EQ_MAX_BANDS);
    if (IconButton("eqadd", IC_ADD, "Add band")) { eq.b[eq.bands] = fx::EqParams::default_band(eq.bands);  sel = eq.bands;  ++eq.bands;  eq.on = true; }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ui_hint("Add a band (up to 8): a flat peak you then drag where you want it");
        if (icon_available(IC_ADD)) ImGui::SetTooltip("Add a band (up to %d).", (int)fx::EQ_MAX_BANDS);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(eq.bands <= fx::EQ_MIN_BANDS);
    if (IconButton("eqrem", IC_REMOVE, "Remove band")) {                            // the selected band goes, the ones above it move down
        for (int i = sel; i + 1 < eq.bands; ++i) eq.b[i] = eq.b[i + 1];
        --eq.bands;  eq.b[eq.bands] = fx::EqParams::default_band(eq.bands);
        sel = std::clamp(sel, 0, eq.bands - 1);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ui_hint("Remove the selected band (click a dot or a row to select one); at least 3 stay");
        if (icon_available(IC_REMOVE)) ImGui::SetTooltip("Remove the selected band (at least %d stay).", (int)fx::EQ_MIN_BANDS);
    }
    ImGui::EndDisabled();

    const float row_h = ImGui::GetFrameHeightWithSpacing();
    const float table_h = row_h * (float)(eq.bands + 1) + 8.0f;
    const float gh = std::clamp(ImGui::GetContentRegionAvail().y - table_h - 12.0f, 160.0f, 460.0f);
    draw_eq_graph(eq, ImGui::GetContentRegionAvail().x, gh, show_spectrum ? g_eq_target : -2, sel);

    if (ImGui::BeginTable("##eqbands", 5, ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Band", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Band 8").x + 20.0f);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupColumn("Frequency", ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn("Gain", ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn("Q", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableHeadersRow();
        for (int b = 0; b < eq.bands; ++b) {
            fx::EqBand& k = eq.b[b];
            ImGui::PushID(b);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            {
                const ImVec2 c = ImGui::GetCursorScreenPos();
                ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(c.x + 6.0f, c.y + ImGui::GetFrameHeight() * 0.5f), 5.0f, eq_band_color(b));
                ImGui::Dummy(ImVec2(16.0f, 0.0f));  ImGui::SameLine(0.0f, 0.0f);
                char lab[16];  std::snprintf(lab, sizeof lab, "Band %d", b + 1);
                if (ImGui::Selectable(lab, sel == b, ImGuiSelectableFlags_None, ImVec2(0, 0))) sel = b;
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##type", fx::eq_type_name(k.type))) {
                for (int t = 0; t < fx::EQ_TYPE_COUNT; ++t)
                {
                    if (ImGui::Selectable(fx::eq_type_name(t), k.type == t)) { k.type = t; if (!fx::eq_type_has_gain(t)) k.gain = 0.0f; eq.on = true; sel = b; }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", fx::eq_type_help(t));
                }
                ImGui::EndCombo();
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::DragFloat("##freq", &k.freq, k.freq * 0.004f + 0.1f, fx::EQ_FMIN, fx::EQ_FMAX, "%.0f Hz", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp)) { eq.on = true; sel = b; }
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!fx::eq_type_has_gain(k.type));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::DragFloat("##gain", &k.gain, 0.1f, -fx::EQ_GAIN_MAX, fx::EQ_GAIN_MAX, "%+.1f dB", ImGuiSliderFlags_AlwaysClamp)) { eq.on = true; sel = b; }
            ImGui::EndDisabled();
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!fx::eq_type_has_q(k.type));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::DragFloat("##q", &k.q, 0.01f, fx::EQ_Q_MIN, fx::EQ_Q_MAX, "%.2f", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp)) { eq.on = true; sel = b; }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (ImGui::IsItemHovered()) ui_hint("Drag a value to change it | double-click or Ctrl+click to type one");

    if (!(f == before)) { f.eq.clamp();  for (auto& e : f.ch_eq) e.clamp();  fx_set(f); }
}

// A slider with a - and a + button after it (one step each; held down they repeat), so a value can be set exactly.
// Ctrl+click on the slider types a number. True when the value changed.
static bool slider_int_steps(const char* id, int* v, int lo, int hi, const char* fmt, float slider_w) {
    bool changed = false;
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(slider_w);
    if (ImGui::SliderInt("##s", v, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp)) changed = true;
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
    ImGui::SameLine();
    if (IconButton("minus", IC_REMOVE, "-")) { *v = std::max(lo, *v - 1);  changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("One less (hold to repeat)");
    ImGui::SameLine();
    if (IconButton("plus", IC_ADD, "+")) { *v = std::min(hi, *v + 1);  changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("One more (hold to repeat)");
    ImGui::PopItemFlag();
    ImGui::PopID();
    return changed;
}

// The highest voice count lately; it falls by one per frame. Both the Settings tab and the footer show it, so it is updated once per frame.
static int voices_recent_peak() {
    static int peak = 0, frame = -1;
    const int now_v = g_voices.load();
    if (frame != ImGui::GetFrameCount()) {
        frame = ImGui::GetFrameCount();
        peak = std::max(now_v, peak - (peak > now_v ? 1 : 0));
    } else peak = std::max(peak, now_v);
    return peak;
}

static void draw_settings_tab(Synth& s) {
    // ---- Recording
    ImGui::SeparatorText("Recording");
    int ms = g_latency_ms.load();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Latency compensation:");
    ImGui::SameLine();
    if (slider_int_steps("latency", &ms, 0, 250, "%d ms", 180.0f)) g_latency_ms = ms;
    settings_note("What you hear is a little later than the song clock, so notes you play along to the metronome or "
    "to earlier takes are recorded a bit late. This moves recorded notes earlier by that amount.\n\n"
    "To tune it: record a part, then record a second part on the same notes while the first plays back. "
    "In the Piano Roll the two should start together. If the new notes sit late, raise the value; "
    "if they sit early, lower it. The starting value is the audio buffer size, but PipeWire or "
    "PulseAudio often add more.\n\nThe - and + buttons change it by one (hold to repeat); Ctrl+click on the slider types a number.");

    // ---- Graphics
    ImGui::Spacing();
    ImGui::SeparatorText("Graphics");
    {
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Render driver:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(220.0f);
        const bool is_auto = g_prefs.render_driver == "auto";
        if (ImGui::BeginCombo("##renderdrv", is_auto ? "Auto (GPU first)" : g_prefs.render_driver.c_str())) {
            if (ImGui::Selectable("Auto (GPU first)", is_auto)) g_prefs.render_driver = "auto";
            for (const std::string& d : g_render_drivers) {
                const bool sel = g_prefs.render_driver == d;
                const std::string label = d == "software" ? "software (CPU)" : d;
                if (ImGui::Selectable(label.c_str(), sel)) g_prefs.render_driver = d;
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("in use: %s", g_render_active.empty() ? "?" : g_render_active.c_str());
        if (g_prefs.render_driver != "auto" && g_prefs.render_driver != g_render_active) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.78f, 0.35f, 1.0f));
            ImGui::TextUnformatted("Restart the program to use the new driver.");
            ImGui::PopStyleColor();
        } else if (g_prefs.render_driver == "auto" && g_render_active == "software") {
            ImGui::TextDisabled("Auto ended up on the software renderer: no GPU driver could start.");
        }
        {
            bool nat = g_prefs.native_frame;
            if (ImGui::Checkbox("Native window frame", &nat)) g_prefs.native_frame = nat;
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "(own title bar: experimental)");
            settings_note("Experimental. On: the window manager's own title bar. Off: the program draws its own title bar (with the render driver, FPS, help and the "
                          "Minimize / Maximize / Close buttons) in a window without a frame. Drag the bar to move the window, the outer edges to resize it. "
                          "It takes effect at once. Some window managers (and Wayland) don't move or resize a frameless window, and there are no snap or shadow effects: "
                          "switch back here if that happens (Esc, or the Close button, still close the program). "
                          "If the window can't be reached at all, set native_frame 1 in settings.conf.");
        }
        {
            static const int   SCALES[]      = { 0, 75, 90, 100, 110, 125, 150, 175, 200 };
            static const char* SCALE_NAMES[] = { "Auto (display DPI)", "75%", "90%", "100%", "110%", "125%", "150%", "175%", "200%" };
            int si = 3;
            for (int i = 0; i < 9; ++i) if (SCALES[i] == g_prefs.ui_scale) si = i;
            ImGui::AlignTextToFramePadding();
            ImGui::Text("UI scale:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(220.0f);
            if (ImGui::Combo("##uiscale", &si, SCALE_NAMES, 9)) g_prefs.ui_scale = SCALES[si];
            settings_note("Makes the whole window larger or smaller (for a high-resolution or a small screen). It takes effect at once; "
                          "Auto follows the display's DPI. The smallest window size grows with it.");
        }
        {
            const bool have = ui_font_available();
            bool sm = g_prefs.smooth_text && have;
            ImGui::BeginDisabled(!have);
            if (ImGui::Checkbox("Smooth text", &sm)) g_prefs.smooth_text = sm;
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (!have)                                  ImGui::TextDisabled("(no system font found: the built-in font is used)");
            else if (!ui_font_in_use_name().empty())    ImGui::TextDisabled("(using %s)", ui_font_in_use_name().c_str());
            else                                        ImGui::TextDisabled("(off: the built-in font; %s is available)", ui_font_found_name().c_str());
            settings_note("Draws the text with a smooth system font (DejaVu Sans, Noto Sans, Liberation Sans or Ubuntu, whichever is found first) instead of the "
                          "built-in pixel font. It takes effect at once and costs nothing while the program runs. If no such font is installed, "
                          "or one fails to load, the built-in font is used.");
        }
        settings_note("How the window is drawn. Auto uses a GPU driver and only falls back to the software (CPU) renderer when none starts. "
                      "A different choice is used the next time the program starts; if it can't start, the program falls back to Auto and says so. "
                      "Software drawing uses more CPU, which can matter while a lot of notes are playing.");
    }

    // ---- Refresh rate
    ImGui::Spacing();
    ImGui::SeparatorText("Refresh rate");
    {
        static const char* RATES[] = { "30 fps", "60 fps", "Unlimited" };
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Frame rate limit:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::Combo("##fpscap", &g_prefs.fps_mode, RATES, 3);
        ImGui::SameLine(0.0f, 20.0f);
        ImGui::Checkbox("V-sync", &g_prefs.vsync);
        ImGui::SameLine(0.0f, 20.0f);
        ImGui::Checkbox("Power save", &g_prefs.power_save);
        settings_note("How often the window is redrawn while something is happening (playing, moving a control, the meters moving). Unlimited has no cap: it draws as fast as the "
                      "computer allows, which keeps one CPU core busy and is only useful for measuring. V-sync makes each frame wait for the display's refresh, which avoids tearing; "
                      "with it on, the display's rate (for example 144 Hz) is the highest you get, and the limit above still applies. Power save (on by default): when nothing "
                      "is happening the window is redrawn only 10 times a second; off = it keeps drawing at the frame rate limit all the time, which uses more CPU. "
                      "The audio is not affected by any of these.");
    }

    // ---- Playback view
    ImGui::Spacing();
    ImGui::SeparatorText("Playback view");
    {
        static const char* NAMES[] = { "Page", "Smooth", "Off" };
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Playhead follow:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.0f);
        ImGui::Combo("##follow", &g_prefs.follow_mode, NAMES, 3);
        ImGui::SameLine();
        ImGui::BeginDisabled(g_prefs.follow_mode == 2);
        ImGui::SetNextItemWidth(180.0f);
        ImGui::SliderInt("##followpos", &g_prefs.follow_pos, 0, 100, "playhead at %d%%", ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();
        settings_note("What the Channels previews, the Piano Roll and the Control tab do while the song plays. Page: the view jumps when the "
                      "playhead reaches the right edge, and the playhead then sits at the chosen position (a low value shows more of what is ahead). "
                      "In the Piano Roll and the Control tab the percentage is measured over the whole width including the keys, so 50% is the middle of the window. "
                      "Smooth: the view scrolls steadily once the playhead passes that position. Off: the view stays where it is. "
                      "The Follow button next to each Zoom slider changes the mode quickly.");
    }

    // ---- Mixer
    ImGui::Spacing();
    ImGui::SeparatorText("Mixer");
    {
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Bend / mod control:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(190.0f);
        ImGui::Combo("##bmtype", &g_prefs.bm_type, bm_type_names(), BM_TYPES);
        settings_note("How the pitch bend and modulation are controlled on the Mixer strips. Pad: bend sideways: a pad, bend left / right, modulation up. "
                      "Pad: bend up/down: bend up / down, modulation left / right. Sliders: upright: two upright bars, B = bend (the middle line is 0) and M = modulation. "
                      "Sliders: flat: the same two bars lying down. The bend springs back when you let go; the Bend lock button under the control keeps it where it is "
                      "(it can still be moved). Modulation always stays.");
    }

    // ---- Metronome
    ImGui::Spacing();
    ImGui::SeparatorText("Metronome");
    float mv = g_metro_vol.load() * 100.0f;
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Metronome volume:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(180.0f);
    if (ImGui::SliderFloat("##metvol", &mv, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) g_metro_vol = mv / 100.0f;
    {
        static const char* SOUNDS[] = { "Beep", "Wood block", "Click", "Hi-hat" };
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Metronome sound:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(140.0f);
        int ms = g_metro_sound.load();
        if (ImGui::Combo("##metsound", &ms, SOUNDS, 4)) { g_metro_sound = ms;  g_prefs.metro_sound = ms; }
    }
    settings_note("The metronome ignores the master volume and Mute, so you can record silently to the click. The first beat of the bar is accented "
                  "(higher, or louder, depending on the sound). Change the sound while it plays to hear it.");

    // ---- Startup and autosave
    ImGui::Spacing();
    ImGui::SeparatorText("Startup and autosave");
    {
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Octave at start:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.0f);
        ImGui::SliderInt("##octstart", &g_prefs.octave_start, -5, 5, "%+d", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        if (ImGui::Button("Use current")) g_prefs.octave_start = s.octave_shift;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Take the octave the keyboard is on now (Z / X change it).");

        static const int   SECS[]  = { 0, 10, 30, 60, 300, 600 };
        static const char* NAMES[] = { "Off", "10 seconds", "30 seconds", "1 minute", "5 minutes", "10 minutes" };
        int ai = 2;
        for (int i = 0; i < 6; ++i) if (SECS[i] == g_prefs.autosave_secs) ai = i;
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Autosave every:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(140.0f);
        if (ImGui::Combo("##autosave", &ai, NAMES, 6)) g_prefs.autosave_secs = SECS[ai];
        settings_note("Octave at start: the octave the computer keyboard plays when the program starts (0 = the default; each step is one octave). "
                      "Autosave: how often unsaved work is written to the hidden recovery file, which the next start offers back if the program died. "
                      "It only writes when something changed, never while playing or recording. Off = no recovery file (Save still works as always).");
    }

    // ---- Interface
    ImGui::Spacing();
    ImGui::SeparatorText("Interface");
    {
        static const char* TABS[] = { "Channels", "Mixer", "Effects", "Rack", "Piano Roll", "Control", "Notes", "Pads", "Project", "Settings" };
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Start with tab:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(140.0f);
        ImGui::Combo("##starttab", &g_prefs.start_tab, TABS, 10);
        ImGui::SameLine(0.0f, 20.0f);
        ImGui::Checkbox("Reopen the last project", &g_prefs.reopen_last);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("At start, open the project that was open when the program was closed (if its file is still there).");

        ImGui::AlignTextToFramePadding();
        ImGui::Text("Knob size:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160.0f);
        ImGui::SliderInt("##knobsz", &g_prefs.knob_scale, 75, 150, "%d%%", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        if (ImGui::Button("100%##knobsz")) g_prefs.knob_scale = 100;

        ImGui::Checkbox("Seeker", &g_prefs.show_seeker);
        ImGui::SameLine(0.0f, 20.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Thickness:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(100.0f);
        static const char* SIZES[] = { "Thin", "Normal", "Thick" };
        ImGui::Combo("##seeksize", &g_prefs.seeker_size, SIZES, 3);
        ImGui::SameLine(0.0f, 20.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Snaps to:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        static const char* SNAPS[] = { "Anywhere", "Beat", "Bar" };
        ImGui::Combo("##seeksnap", &g_prefs.seeker_snap, SNAPS, 3);
        settings_note("Start with tab: the tab the program opens on. Reopen the last project: at start the project that was open at the last exit comes back (a leftover autosave is offered first, as always). "
                      "Knob size: the knobs in the Mixer strips (as far as the strip is wide) and the Effects tab. "
                      "Seeker: the position bar under the time next to Play; its thickness, and where a click or drag on it lands (anywhere, or the nearest beat or bar).");
    }

    // ---- Note names
    ImGui::Spacing();
    ImGui::SeparatorText("Note names");
    {
        notenames::Naming& nm = notenames::g_naming;
        static const char* STYLES[] = { "Letters (C4)", "Solfege (Do4)", "MIDI number (60)" };
        static const char* MIDDLE[] = { "C3", "C4", "C5" };
        static const char* ACCS[]   = { "Sharps (C#)", "Flats (Db)", "By the song's key" };
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Style:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(150.0f);
        if (ImGui::Combo("##nnstyle", &nm.style, STYLES, 3)) notenames::touch();
        ImGui::BeginDisabled(nm.style == notenames::NUMBER);
        ImGui::SameLine(0.0f, 20.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Middle C is:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70.0f);
        int mi = nm.middle_c - 3;
        if (ImGui::Combo("##nnmid", &mi, MIDDLE, 3)) { nm.middle_c = mi + 3;  notenames::touch(); }
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Black keys:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(170.0f);
        if (ImGui::Combo("##nnacc", &nm.acc, ACCS, 3)) notenames::touch();
        ImGui::EndDisabled();
        ImGui::SameLine(0.0f, 20.0f);
        ImGui::TextDisabled("e.g. %s  %s  %s", notenames::pitch(60).c_str(), notenames::pitch(61).c_str(), notenames::pitch(70).c_str());
        {
            static const char* LABELS[] = { "Only C", "All notes", "White keys", "Black keys" };
            ImGui::AlignTextToFramePadding();
            ImGui::Text("Piano roll shows names of:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(130.0f);
            ImGui::Combo("##rolllabels", &g_prefs.roll_labels, LABELS, 4);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Which keys of the Piano Roll's keyboard (left edge) carry their note name.\nA note with your own name always shows it. Rows too thin for text show only the C.");
        }

        // custom names: one list kept in the project, one default list in the app that a project without its own list uses
        static int target = 0;                                           // 0 = this project, 1 = app default
        notenames::CustomMap& map = target == 0 ? notenames::g_proj : notenames::g_app;
        ImGui::Spacing();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Own names for:");
        ImGui::SameLine();
        ImGui::RadioButton("This project", &target, 0);
        ImGui::SameLine();
        ImGui::RadioButton("App default", &target, 1);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The default list is used by every project that has no names of its own.");

        static char bufs[128][notenames::MAX_CUSTOM_LEN + 1];
        static unsigned buf_gen = 0;  static int buf_target = -1;
        if (buf_gen != notenames::g_gen || buf_target != target) {
            for (int i = 0; i < 128; ++i) { auto it = map.find(i);  std::snprintf(bufs[i], sizeof bufs[i], "%s", it == map.end() ? "" : it->second.c_str()); }
            buf_gen = notenames::g_gen;  buf_target = target;
        }
        if (target == 0 && map.empty() && !notenames::g_app.empty()) {
            ImGui::TextDisabled("This project has no names of its own: the %d default name%s apply.", (int)notenames::g_app.size(), notenames::g_app.size() == 1 ? "" : "s");
            if (ImGui::Button("Start this project's list from the default")) { map = notenames::g_app;  notenames::touch(); }
        }
        const float row_h = ImGui::GetFrameHeightWithSpacing();
        const int shown = std::min<int>((int)map.size(), 7);
        if (!map.empty() && ImGui::BeginChild("##cnames", ImVec2(0, row_h * (float)shown + ImGui::GetStyle().WindowPadding.y * 2.0f), ImGuiChildFlags_Borders)) {
            int remove = -1;
            for (const auto& kv : map) {
                const int n = kv.first;
                ImGui::PushID(n);
                ImGui::AlignTextToFramePadding();
                ImGui::Text("%3d  %-5s", n, notenames::pitch(n).c_str());
                ImGui::SameLine(ImGui::GetFontSize() * 6.5f);
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
                if (ImGui::InputText("##nm", bufs[n], sizeof bufs[n])) {
                    const std::string c = notenames::clean(bufs[n]);
                    if (!c.empty() && c != kv.second) { map[n] = c;  buf_gen = notenames::g_gen + 1; notenames::touch(); buf_gen = notenames::g_gen; }   // the text field keeps what is typed
                }
                if (ImGui::IsItemDeactivated()) { if (notenames::clean(bufs[n]).empty()) remove = n;  else std::snprintf(bufs[n], sizeof bufs[n], "%s", map[n].c_str()); }
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove")) remove = n;
                ImGui::PopID();
            }
            if (remove >= 0) { notenames::set_custom(map, remove, "");  }
        }
        if (!map.empty()) ImGui::EndChild();
        {   // add a name for one more note
            ImGui::AlignTextToFramePadding();
            ImGui::Text("Name another note:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(120.0f);
            if (ImGui::BeginCombo("##nnadd", "choose a note", ImGuiComboFlags_HeightLarge)) {
                for (int n = 127; n >= 0; --n) {
                    if (map.count(n)) continue;
                    char lb[48];  std::snprintf(lb, sizeof lb, "%d  %s", n, notenames::pitch(n).c_str());
                    if (ImGui::Selectable(lb)) notenames::set_custom(map, n, notenames::pitch(n));
                }
                ImGui::EndCombo();
            }
            if (!map.empty()) {
                ImGui::SameLine();
                if (ImGui::Button("Remove all##nn")) { map.clear();  notenames::touch(); }
            }
        }
        settings_note("Style, middle C and black keys: how every note is written (piano keys, piano roll, drum grid, Rack, Notes, MIDI log). "
                      "Own names replace the pitch of single notes everywhere, for example 36 = Kick (up to 16 characters); they are saved in the project, "
                      "or in the app as the default list that projects without names of their own use. "
                      "Pick a note under Name another note, then type its name; clear the box or press Remove to go back to the pitch.");
    }

    // ---- MIDI keyboard
    ImGui::Spacing();
    ImGui::SeparatorText("MIDI keyboard");
    if (!midi_compiled()) {
        ImGui::TextWrapped("This build has no MIDI input. Install the ALSA development files (Debian / Ubuntu: libasound2-dev, Fedora: alsa-lib-devel, Arch: alsa-lib) and run cmake again.");
    } else {
        static std::vector<std::string> ports;
        static double last_scan = -10.0;
        const double now = ImGui::GetTime();
        if (now - last_scan > 1.0) { ports = midi_ports();  last_scan = now; }         // look again every second while this tab is open
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Device:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(std::min(360.0f, std::max(120.0f, ImGui::GetContentRegionAvail().x - 100.0f)));
        if (ImGui::BeginCombo("##mididev", midi_connected() ? midi_device_name().c_str() : "(none)")) {
            if (ImGui::Selectable("(none)", !midi_connected())) { midi_close();  g_prefs.midi_device.clear(); }
            for (const std::string& p : ports)
                if (ImGui::Selectable(p.c_str(), p == midi_device_name())) { if (midi_open(p)) g_prefs.midi_device = p; }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("Refresh")) { ports = midi_ports();  last_scan = now; }
        if (midi_connected()) {
            int n_on = 0, n_off = 0;  midi_counts(n_on, n_off);
            ImGui::TextDisabled("Connected. Last message: %s", midi_last_message().empty() ? "none yet" : midi_last_message().c_str());
            int twice = 0, stray = 0;  midi_counts_odd(twice, stray);
            ImGui::TextDisabled("Keys pressed: %d, released: %d (pressed again without a release: %d, release without a press: %d)", n_on, n_off, twice, stray);
            static bool show_log = false;
            ImGui::Checkbox("Message log", &show_log);
            if (show_log) {
                ImGui::SameLine();
                if (ImGui::Button("Clear##midilog")) midi_log_clear();
                if (ImGui::BeginChild("##midilog", ImVec2(0, 150), ImGuiChildFlags_Borders)) {
                    const std::vector<std::string> lines = midi_log();
                    for (const std::string& l : lines) ImGui::TextUnformatted(l.c_str());
                    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 2.0f) ImGui::SetScrollHereY(1.0f);          // follow the newest line
                }
                ImGui::EndChild();
            }
        } else if (!g_prefs.midi_device.empty()) {
            ImGui::TextDisabled("Waiting for %s ... (it connects by itself when it is plugged in)", g_prefs.midi_device.c_str());
        } else if (ports.empty()) {
            ImGui::TextDisabled("No MIDI device found. Plug the keyboard in; it shows up here.");
        }
        if (!midi_error().empty()) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "%s", midi_error().c_str());

        // MIDI learn: which control of the keyboard moves which function
        ImGui::Spacing();
        ImGui::TextUnformatted("Controls (MIDI learn)");
        if (ImGui::BeginTable("##midimap", 4, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("fn", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Channel volume (selected)").x + 12.0f);
            ImGui::TableSetupColumn("src", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("SysEx master volume").x + 12.0f);
            ImGui::TableSetupColumn("learn", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Move a control ...").x + 20.0f);
            ImGui::TableSetupColumn("reset", ImGuiTableColumnFlags_WidthStretch);
            for (int t = 0; t < MT_COUNT; ++t) {
                ImGui::PushID(t);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(t == MT_CHANNEL_VOLUME || t == MT_CHANNEL_PAN || t == MT_MODULATION || t == MT_PITCH_BEND || t == MT_SUSTAIN
                                           ? (std::string(midi_target_name(t)) + (t == MT_CHANNEL_VOLUME ? " (selected)" : "")).c_str() : midi_target_name(t));
                ImGui::TableNextColumn();
                const bool waiting = midi_learning() == t;
                ImGui::TextDisabled("%s", midi_source_name(midi_target_source(t)).c_str());
                ImGui::TableNextColumn();
                if (waiting) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.78f, 0.55f, 0.10f, 1.0f));
                if (ImGui::Button(waiting ? "Move a control ..." : "Learn", ImVec2(ImGui::CalcTextSize("Move a control ...").x + 14.0f, 0.0f))) {
                    if (waiting) midi_learn_cancel(); else midi_learn_start(t);
                }
                if (waiting) ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(waiting ? "Click to cancel." : "Click, then move the knob, slider or wheel (or press the button) you want for this.");
                ImGui::TableNextColumn();
                if (ImGui::SmallButton("Default")) midi_bind_default(t);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The usual control for this function.");
                ImGui::SameLine();
                if (ImGui::SmallButton("None")) midi_bind_clear(t);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("No control moves this function.");
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        settings_note("Keys play the selected channel, with the velocity of your keys, and are recorded like the computer keyboard. "
                      "Pitch bend and modulation move the Bend / Mod pad of the selected channel (and are recorded in the Control tab), "
                      "CC 7 (volume) the channel volume, and a sustain pedal the Sustain. A volume slider that sends the universal \"master volume\" message moves the master volume. A keyboard's slider sends one of these, depending on its mode; with Learn you choose which control moves which function (a control moves one function). "
                      "The last message above shows what it sends. The device is remembered and connected again when it is plugged in.");
    }

    // ---- Output
    ImGui::Spacing();
    ImGui::SeparatorText("Output");
    {
        bool lim = g_limiter_on.load();
        if (ImGui::Checkbox("Safety limiter on the master output", &lim)) g_limiter_on = lim;
        settings_note("Smoothly holds the master output just under full scale, so many notes or a high master volume don't clip. "
                      "While it works, the readout under the master volume shows how many dB it takes off. It adds about 1.5 ms of delay.");
        static const char* VEL_NAMES[] = { "Linear", "GM (like fluidsynth)" };
        int vc = g_vel_curve.load();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Velocity response:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(190.0f);
        if (ImGui::Combo("##velcurve", &vc, VEL_NAMES, 2)) g_vel_curve = vc;
        settings_note("How a note's velocity sets its loudness. GM: the amplitude follows the velocity squared, as the General MIDI / SoundFont standard "
                      "says (what fluidsynth and most players do): soft notes are clearly softer, and a velocity of 100 is about 2 dB below 127. "
                      "Linear: the amplitude follows the velocity directly (louder soft notes, as in earlier versions). It applies to playing, recording and the .wav export.");
    }

    // ---- Audio buffer (dropouts)
    {
        static const int SIZES[] = { 128, 256, 512, 1024, 2048 };
        static const char* NAMES[] = { "128 (about 3 ms)", "256 (about 6 ms, default)", "512 (about 12 ms)", "1024 (about 23 ms)", "2048 (about 46 ms)" };
        int idx = 1;
        for (int i = 0; i < 5; ++i) if (g_prefs.audio_buffer == SIZES[i]) idx = i;
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Audio buffer:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(230.0f);
        if (ImGui::Combo("##audiobuf", &idx, NAMES, 5)) g_prefs.audio_buffer = SIZES[idx];
        ImGui::SameLine();
        if (g_prefs.audio_buffer != g_audio_buffer.load())                                    // chosen, but the running audio still has the old size
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "Restart required");
        else
            ImGui::TextDisabled("(restart to apply)");
        {   // playback sample rate (the engine renders at it; exports always render at 44.1 kHz and convert)
            static const int   RATES[] = { 44100, 48000 };
            static const char* NAMES[] = { "44.1 kHz (default)", "48 kHz" };
            int ri = g_prefs.sample_rate == 48000 ? 1 : 0;
            ImGui::AlignTextToFramePadding();
            ImGui::Text("Sample rate:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(230.0f);
            if (ImGui::Combo("##srate", &ri, NAMES, 2)) g_prefs.sample_rate = RATES[ri];
            ImGui::SameLine();
            if (g_prefs.sample_rate != g_sample_rate) ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "Restart required");
            else                                      ImGui::TextDisabled("(restart to apply)");
            settings_note("The rate the program plays at. PipeWire and many sound cards run at 48 kHz: choosing it avoids a conversion in the sound system. "
                          "Everything follows it (soundfont notes, effects, pad samples, metronome). Takes effect the next time the program starts. "
                          "Exported .wav / .flac files do not depend on it: they are always rendered at 44.1 kHz and converted to the rate chosen in the Project tab.");
        }
        if (!audio_device_info().empty()) {
            ImGui::TextDisabled("Device: %s.  Since Play: longest burst of callbacks %.1f ms, longest gap %.1f ms, last stall %.1f ms", audio_device_info().c_str(),
                                g_cb_burst_ms.load(), g_cb_gap_ms.load(), g_cb_stall_ms.load());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("What the sound system really gave the program. Some systems (PipeWire's PulseAudio layer) call the program several times in a row\nand then wait: a burst. A gap longer than the burst plus the device buffer is a real dropout (counted as a stall).");
        }
        settings_note("Frames per audio period. A small buffer plays with less delay; a bigger one survives CPU spikes (another program starting or closing) "
                      "without crackle. If you hear dropouts, try the next size. The status bar counts \"late blocks\" (the program was too slow) and \"stalls\" "
                      "(the system did not run the audio in time). Takes effect the next time the program starts. The .wav export does not use it.");
    }

    // ---- Sample pads
    ImGui::Spacing();
    ImGui::SeparatorText("Sample pads");
    {
        ImGui::Checkbox("Copy a sample into the samples folder", &g_prefs.smp_copy);
        const fs::path sd = smpdir::dir();
        settings_note(("When a file is put on a pad (the file browser or drag and drop), a copy goes into " + (sd.empty() ? std::string("the samples folder (no home folder found)") : sd.string()) +
                       " and the pad uses the copy, so the sound stays even if the original is moved or deleted. A file with the same name is kept: the new one becomes \"name (2)\". "
                       "Big files show a progress box with Cancel. Off = the pad uses the file where it is. Pads you set up before keep the path they have.").c_str());
    }

    // ---- Performance
    ImGui::Spacing();
    ImGui::SeparatorText("Performance");
    {
        int mv_n = g_max_voices.load();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Max voices per channel:");
        ImGui::SameLine();
        if (slider_int_steps("maxvoices", &mv_n, MAX_VOICES_MIN, MAX_VOICES_MAX, "%d", 180.0f)) audio_set_max_voices(mv_n);
        const int now_v = g_voices.load();
        const int peak_v = voices_recent_peak();
        ImGui::SameLine();
        ImGui::Text("Sounding now: %d (recent peak %d)", now_v, peak_v);
        settings_note("One note can use several voices (a soundfont layers its samples). When a channel is full, a new note takes over "
                      "the voice that has been fading the longest; if every voice is still held, that note does not sound. "
                      "A lower limit keeps the CPU load in check when you play very fast or hold the pedal. Lowering it cuts notes that are sounding. "
                      "The - and + buttons change it by one (hold to repeat); Ctrl+click on the slider types a number. The footer shows the same count as Voices: now (recent peak).");
    }
}

// ---------------------------------------------------------------- start-up screen and "Loading ..." box
// Cuts the end off and adds "..." until the text is no wider than max_w.
static std::string fit_text(float size, float max_w, std::string text) {
    ImFont* f = ImGui::GetFont();
    while (text.size() > 4 && f->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x > max_w) {
        text.erase(text.size() - 4);
        text += "...";
    }
    return text;
}

// Text centred horizontally at y (shortened if it is wider than the window).
static void centred_text(ImDrawList* dl, float size, float y, ImU32 col, const std::string& text) {
    const float w = ImGui::GetIO().DisplaySize.x;
    const std::string t = fit_text(size, w - 40.0f, text);
    const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, t.c_str());
    dl->AddText(ImGui::GetFont(), size, ImVec2(std::floor((w - ts.x) * 0.5f), std::floor(y)), col, t.c_str());
}

void draw_splash(const std::string& line) {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 sz = ImGui::GetIO().DisplaySize;
    const float  fs = ImGui::GetFontSize();
    const float  top = std::floor(sz.y * 0.14f);
    centred_text(dl, fs * 2.2f, top, IM_COL32(235, 235, 240, 255), APP_NAME);
    centred_text(dl, fs * 1.1f, top + fs * 2.2f + 6.0f, IM_COL32(140, 140, 150, 255), std::string("version ") + APP_VERSION);
    const float ry = std::floor(top + fs * 2.2f + fs * 1.1f + 22.0f);                     // thin rule under the title
    dl->AddLine(ImVec2(std::floor(sz.x * 0.3f), ry), ImVec2(std::floor(sz.x * 0.7f), ry), IM_COL32(70, 70, 80, 255));
    centred_text(dl, fs * 1.3f, std::floor(sz.y * 0.5f - fs * 0.65f), IM_COL32(200, 200, 210, 255), line);
}

// While a soundfont is waiting to load (Synth::pending_font): dim the window and say what is happening. The main loop
// starts the real (blocking) load right after this frame was shown, so the box is on screen while the program is busy.
static void draw_loading_box(Synth& s) {
    if (s.pending_font < 0 || s.pending_font >= (int)s.fonts.size()) return;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 sz = ImGui::GetIO().DisplaySize;
    const float  fs = ImGui::GetFontSize();
    dl->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(0, 0, 0, 150));
    const float  tfs = fs * 1.2f;
    std::string what = "Loading " + s.fonts[s.pending_font].filename().string();
    if (!s.pending_project.empty()) what += " for " + s.pending_project.filename().string();
    const std::string msg = fit_text(tfs, sz.x - 20.0f - 48.0f, what + " ...");
    const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(tfs, FLT_MAX, 0.0f, msg.c_str());
    const float  bw = ts.x + 48.0f, bh = ts.y + 36.0f;
    const ImVec2 p0(std::floor((sz.x - bw) * 0.5f), std::floor((sz.y - bh) * 0.5f));
    const ImVec2 p1(p0.x + bw, p0.y + bh);
    dl->AddRectFilled(p0, p1, IM_COL32(32, 32, 40, 255));
    dl->AddRect(p0, p1, IM_COL32(90, 90, 105, 255));
    dl->AddText(ImGui::GetFont(), tfs, ImVec2(std::floor(p0.x + 24.0f), std::floor(p0.y + 18.0f)), IM_COL32(230, 230, 235, 255), msg.c_str());
    s.pending_font_shown = true;
}

// ---------------------------------------------------------------- custom title bar

// Drawn at the top of the window while Settings > "Native window frame" is off (the window has no frame of its own). The bar is
// dragged by the window manager through the hit test in synth_gui.cpp; this publishes its size for that. Title, FPS, help and the
// window buttons live here.
// The fullscreen glyph: four corner brackets. Outward (corners of a square, arms pointing in) = go fullscreen; inward = leave it.
static void draw_fullscreen_glyph(ImDrawList* dl, ImVec2 c, float r, ImU32 col, bool leave) {
    const float a = std::max(2.0f, r * 0.7f), e = leave ? r * 0.45f : r;
    for (int sx = -1; sx <= 1; sx += 2)
        for (int sy = -1; sy <= 1; sy += 2) {
            const ImVec2 k(c.x + sx * e, c.y + sy * e);
            const float dir = leave ? 1.0f : -1.0f;                                     // arms go outward when leaving, inward when entering
            dl->AddLine(k, ImVec2(k.x + sx * dir * a, k.y), col, 1.0f);
            dl->AddLine(k, ImVec2(k.x, k.y + sy * dir * a), col, 1.0f);
        }
}

static void draw_title_bar(Synth& s, const Stats& st) {
    ImGuiIO& io = ImGui::GetIO();
    const ImGuiStyle& gs = ImGui::GetStyle();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float W = io.DisplaySize.x;
    const float H = ImGui::GetFrameHeight() + 6.0f;
    const float T = ImGui::GetTextLineHeight();
    const float bw = H * 1.5f;                                            // width of a window button
    const bool  maxed = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_MAXIMIZED) != 0;

    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(30, 32, 42, 255));
    dl->AddLine(ImVec2(0, H), ImVec2(W, H), IM_COL32(70, 72, 90, 255));

    // Flat buttons: kind 0 minimize, 1 maximize / restore, 2 close, 3 help
    auto button = [&](const char* id, float x, float w, int kind) {
        ImGui::SetCursorPos(ImVec2(x, 0));
        const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, H));
        const bool hov = ImGui::IsItemHovered(), down = ImGui::IsItemActive();
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        if (hov || down) dl->AddRectFilled(a, b, kind == 2 ? (down ? IM_COL32(190, 55, 55, 255) : IM_COL32(222, 66, 66, 255))
                                                          : IM_COL32(255, 255, 255, down ? 52 : 28));
        const ImVec2 c(std::floor((a.x + b.x) * 0.5f), std::floor((a.y + b.y) * 0.5f));
        if (kind != 4) {   // the icons/ files when there are some (the same four icons the drawn ones below stand in for)
            const Icon ic = kind == 0 ? IC_MINIMIZE : kind == 1 ? (maxed ? IC_RESTORE : IC_MAXIMIZE) : kind == 2 ? IC_CLOSE : IC_HELP;
            if (icon_available(ic)) {
                const float is = std::min(10.0f, H - 8.0f);
                ImVec2 uv0, uv1;  icon_uv(ic, uv0, uv1);
                dl->AddImage(g_icon_tex, ImVec2(c.x - is * 0.5f, c.y - is * 0.5f), ImVec2(c.x + is * 0.5f, c.y + is * 0.5f), uv0, uv1,
                             (hov || down) ? IM_COL32(255, 255, 255, 255) : IM_COL32(200, 204, 214, 255));
                return clicked;
            }
        }
        const float r = std::floor(H * 0.17f);
        const ImU32 col = IM_COL32(228, 228, 236, 255);
        switch (kind) {
            case 0: dl->AddLine(ImVec2(c.x - r, c.y + r * 0.6f), ImVec2(c.x + r, c.y + r * 0.6f), col, 1.0f); break;
            case 1:
                if (!maxed) dl->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), col);
                else {                                                    // restore: two overlapping squares
                    dl->AddRect(ImVec2(c.x - r, c.y - r + 3.0f), ImVec2(c.x + r - 3.0f, c.y + r), col);
                    dl->AddLine(ImVec2(c.x - r + 3.0f, c.y - r), ImVec2(c.x + r, c.y - r), col);
                    dl->AddLine(ImVec2(c.x + r, c.y - r), ImVec2(c.x + r, c.y + r - 3.0f), col);
                    dl->AddLine(ImVec2(c.x - r + 3.0f, c.y - r), ImVec2(c.x - r + 3.0f, c.y - r + 3.0f), col);
                    dl->AddLine(ImVec2(c.x + r - 3.0f, c.y + r - 3.0f), ImVec2(c.x + r, c.y + r - 3.0f), col);
                }
                break;
            case 2:
                dl->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r + 1.0f, c.y + r + 1.0f), col, 1.0f);
                dl->AddLine(ImVec2(c.x - r, c.y + r), ImVec2(c.x + r + 1.0f, c.y - r - 1.0f), col, 1.0f);
                break;
            case 4: draw_fullscreen_glyph(dl, c, r, col, false); break;
            default: dl->AddText(ImVec2(c.x - ImGui::CalcTextSize("?").x * 0.5f, c.y - T * 0.5f), col, "?"); break;
        }
        return clicked;
    };

    const float x_close = W - bw, x_max = x_close - bw, x_min = x_max - bw, x_help = x_min - H, x_full = x_help - H;
    if (button("##tb_close", x_close, bw, 2)) { SDL_Event q{};  q.type = SDL_QUIT;  SDL_PushEvent(&q); }     // the normal close path (asks about unsaved changes)
    ImGui::SetItemTooltip("Close");
    if (button("##tb_max", x_max, bw, 1)) { if (maxed) SDL_RestoreWindow(g_window); else SDL_MaximizeWindow(g_window); }
    ImGui::SetItemTooltip(maxed ? "Restore" : "Maximize");
    if (button("##tb_min", x_min, bw, 0)) SDL_MinimizeWindow(g_window);
    ImGui::SetItemTooltip("Minimize");
    if (button("##tb_help", x_help, H, 3)) s.show_help = !s.show_help;
    ImGui::SetItemTooltip("Keyboard help: every key and what it does (F1)");
    if (button("##tb_full", x_full, H, 4)) toggle_fullscreen(s);
    ImGui::SetItemTooltip("Fullscreen (F11)");

    char fps[16];
    std::snprintf(fps, sizeof fps, "%.0f FPS", st.fps);
    const float fps_x = x_full - gs.ItemSpacing.x - ImGui::CalcTextSize(fps).x;
    dl->AddText(ImVec2(fps_x, (H - T) * 0.5f), IM_COL32(130, 130, 145, 255), fps);

    // Title: "* project - Average Synth Software | render driver" (the * marks unsaved changes)
    std::string title = std::string(s.dirty ? "* " : "") +
        (s.project_path.empty() ? std::string("untitled") : s.project_path.filename().string()) + " - Average Synth Software";
    if (!g_render_active.empty()) title += " | " + g_render_active;
    dl->PushClipRect(ImVec2(0, 0), ImVec2(std::max(0.0f, fps_x - 8.0f), H), true);
    dl->AddText(ImVec2(10.0f, (H - T) * 0.5f), IM_COL32(215, 215, 225, 255), title.c_str());
    dl->PopClipRect();

    // A thin outline, since a borderless window has no edge of its own
    if (!maxed) ImGui::GetForegroundDrawList()->AddRect(ImVec2(0, 0), io.DisplaySize, IM_COL32(80, 82, 100, 255));

    int ww = 0, wh = 0;
    SDL_GetWindowSize(g_window, &ww, &wh);
    const float sc = W > 0.0f ? (float)ww / W : 1.0f;                     // window pixels per UI unit (the UI scale)
    g_tb_h = (int)std::ceil((H + 1.0f) * sc);
    g_tb_nodrag_x = (int)std::floor(x_full * sc);
    g_tb_logical_h = H + 1.0f;
    ImGui::SetCursorPos(ImVec2(gs.WindowPadding.x, H + gs.ItemSpacing.y + 2.0f));
}

void draw_ui(Synth& s, const Stats& st) {
    notenames::g_key_sf = s.key_root < 0 ? 0 : key_to_sf(s.key_root, s.key_minor);          // for "sharps or flats by the song's key"
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::SetNextWindowScroll(ImVec2(0.0f, -1.0f));                       // never scrolls sideways (see begin_fixed_child)
    ImGui::Begin("ASS", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoScrollWithMouse);        // the title bar's buttons reach the window edge, past the padding: without this Shift+wheel slid the whole window

    ui_hint_slot() = nullptr;                                              // hovering widgets set it again below
    s.poll_transport();
    {                                                                      // Play or Stop: follow the playhead again
        static bool was_running = false;
        const bool now_running = g_transport_running.load();
        if (now_running != was_running) { g_follow_paused = false;  g_follow_expect = -1.0f; }
        was_running = now_running;
    }
    project_tick(s);                                                       // unsaved-changes flag and autosave (throttled inside)

    // Space to keep free at the bottom
    const ImGuiStyle& gs = ImGui::GetStyle();
    const float S = gs.ItemSpacing.y;
    const float T = ImGui::GetTextLineHeight();
    const float F = ImGui::GetFrameHeight();
    const float pad = gs.FramePadding.x * 2;

    // Same order as the footer below. Every item adds its height plus one S after it,
    // except the last one, which needs no trailing gap.
    const float footer_h = S        // gap after the child
                        + S         // separator
                        + (F + S)   // octave / toggle button
                        + (F + S)   // status line / panic button
                        + S         // separator
                        + (F + S)   // DSP progress bar
                        + T;  // held notes line / CPU / memory line
    const float keys_h  = ImGui::GetFontSize() * 7.0f;     // key height (91 px at the default font)
    const float piano_h = keys_h + gs.ScrollbarSize;

    // ---- Main area ----
    const bool show_piano = s.show_piano;
    const float piano_total = show_piano ? piano_h + S : 0.0f;
    const bool fullscreen = g_window && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP;   // F11: no title bar of our own
    const bool custom_bar = g_custom_frame.load() && !fullscreen;
    if (custom_bar) draw_title_bar(s, st);
    else if (g_custom_frame.load()) { g_tb_h = 0;  g_tb_nodrag_x = 0;  g_tb_logical_h = 0.0f; }
    if (begin_fixed_child("main", ImVec2(0, -(footer_h + piano_total)), ImGuiChildFlags_None)) {
        // ---- Header/Title ---- (with our own title bar these live in the bar)
        if (!custom_bar) {
        ImGui::Text("Average Synth Software");

        char fps[16];
        std::snprintf(fps, sizeof(fps), "%.0f FPS", st.fps);
        const float help_w = icon_available(IC_HELP) ? icon_btn_w(IC_HELP, "?") : ImGui::CalcTextSize("?").x + gs.FramePadding.x * 2;   // the help button after the FPS
        const float full_w = ImGui::GetFrameHeight();                                                                                  // the fullscreen button between them
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                            std::max(0.0f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(fps).x - 2.0f * gs.ItemSpacing.x - full_w - help_w));
        ImGui::TextDisabled("%s", fps);
        ImGui::SameLine();
        {
            ImGui::InvisibleButton("##hdr_full", ImVec2(full_w, ImGui::GetFrameHeight()));
            const bool hov = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked()) toggle_fullscreen(s);
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            ImDrawList* hdl = ImGui::GetWindowDrawList();
            if (hov) hdl->AddRectFilled(a, b, IM_COL32(255, 255, 255, 28), 3.0f);
            const bool is_full = g_window && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP;
            draw_fullscreen_glyph(hdl, ImVec2(std::floor((a.x + b.x) * 0.5f), std::floor((a.y + b.y) * 0.5f)), std::floor(full_w * 0.26f),
                                  hov ? IM_COL32(255, 255, 255, 255) : IM_COL32(200, 204, 214, 255), is_full);
            ImGui::SetItemTooltip(is_full ? "Leave fullscreen (F11)" : "Fullscreen (F11)");
        }
        ImGui::SameLine();
        if (IconButton("help", IC_HELP, "?")) s.show_help = !s.show_help;
        ImGui::SetItemTooltip("Keyboard help: every key and what it does (F1)");

        ImGui::Separator();
        }

        // SoundFont dropdown
        const std::string current = s.font_index >= 0 ? s.fonts[s.font_index].filename().string() : "(custom)";

        // ---- Master area: SoundFont, master volume, mute and meter in their own tinted box, apart from the channel controls ----
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(1.0f, 1.0f, 1.0f, 0.045f));
        const bool master_ok = begin_fixed_child("##master", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY,
                                                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleColor();
        if (master_ok) {
        // ---- one row: SoundFont, master volume (its background is the level meter), mute ----
        const bool mute_icon = icon_available(IC_MUTE) && icon_available(IC_UNMUTE);
        const float gap = gs.ItemSpacing.x;
        const float mute_w = mute_icon ? icon_btn_w(IC_MUTE, "") : ImGui::CalcTextSize("Master Unmute").x + pad;
        const float row_w = ImGui::GetContentRegionAvail().x;
        const float rest_w = row_w - mute_w - 2.0f * gap;
        const float font_w = std::floor(rest_w * 0.36f), vol_w = rest_w - font_w;

        // the loudest recent level, held for 1.5 s (the Peak readout); the limiter working is shown in amber, a level near clipping in red
        const float ml = g_master_level[0].load(), mr = g_master_level[1].load();
        static float  hold = 0.0f;
        static double hold_t = 0.0;
        {
            const float   now_v = std::max(ml, mr);
            const double  now_t = ImGui::GetTime();
            if (now_v <= 0.0f || now_v >= hold || now_t - hold_t > 1.5) { hold = now_v; hold_t = now_t; }
        }
        const float lim = g_limiter_gr.load();
        const bool  hot = hold >= 0.89f;                                       // -1 dB or louder
        char pk[32];
        if (lim > 0.0f) std::snprintf(pk, sizeof pk, "Limit -%.1f dB", lim);
        else if (hold <= 0.0f) std::snprintf(pk, sizeof pk, "Peak -inf");
        else std::snprintf(pk, sizeof pk, "Peak %.1f dB", 20.0f * std::log10(hold));

        // SoundFont
        ImGui::SetNextItemWidth(font_w);
        if (ImGui::BeginCombo("##soundfont", current.c_str())) {
            for (int i = 0; i < (int)s.fonts.size(); ++i) {
                const bool selected = (i == s.font_index);
                if (ImGui::Selectable(s.fonts[i].filename().string().c_str(), selected))
                    s.request_soundfont(i);
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("SoundFont: the instruments every channel plays.");

        // Master volume
        ImGui::SameLine();
        float vol_db = s.master_db;
        if (s.muted) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.5f);
        {                                                                      // the slider's own background is the level meter
            const ImVec2 a = ImGui::GetCursorScreenPos();
            const float h = ImGui::GetFrameHeight();
            ImDrawList* mdl = ImGui::GetWindowDrawList();
            mdl->AddRectFilled(a, ImVec2(a.x + vol_w, a.y + h), ImGui::GetColorU32(ImGuiCol_FrameBg), gs.FrameRounding);
            mdl->PushClipRect(ImVec2(a.x + 1.0f, a.y + 1.0f), ImVec2(a.x + vol_w - 1.0f, a.y + h - 1.0f), true);
            const float x70 = a.x + vol_w * 0.7f, x90 = a.x + vol_w * 0.9f;
            const float ymid = std::floor(a.y + h * 0.5f);                    // two bars: left on top, right below, like a stereo level meter
            static float ph[2] = {}, pa[2] = {};                              // per bar: the held peak, and how long it has been held
            const float pdt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
            for (int side = 0; side < 2; ++side) {
                const float y0 = side == 0 ? a.y + 1.0f : ymid + 1.0f, y1 = side == 0 ? ymid : a.y + h - 1.0f;
                const float xe = a.x + vol_w * meter_pos(side == 0 ? ml : mr);
                mdl->AddRectFilled(ImVec2(a.x, y0), ImVec2(std::min(xe, x70), y1), IM_COL32(60, 150, 90, 170));
                if (xe > x70) mdl->AddRectFilled(ImVec2(x70, y0), ImVec2(std::min(xe, x90), y1), IM_COL32(200, 170, 50, 180));
                if (xe > x90) mdl->AddRectFilled(ImVec2(x90, y0), ImVec2(xe, y1), IM_COL32(210, 70, 60, 190));
                const float lv = meter_pos(side == 0 ? ml : mr);              // the peak line: holds 1.2 s, then falls like the level bars
                pa[side] += pdt;
                if (lv >= ph[side]) { ph[side] = lv;  pa[side] = 0.0f; }
                else if (pa[side] > 1.2f) ph[side] = std::max(lv, ph[side] - 0.35f * pdt);
                if (ph[side] < 0.01f) ph[side] = 0.0f;
                if (ph[side] > 0.0f) {
                    g_peak_holds_busy = true;
                    const float px = std::min(a.x + vol_w * ph[side], a.x + vol_w - 2.0f);
                    mdl->AddRectFilled(ImVec2(px - 1.0f, y0), ImVec2(px + 0.5f, y1), ph[side] > 0.9f ? IM_COL32(255, 130, 120, 255) : ph[side] > 0.7f ? IM_COL32(255, 235, 120, 255) : IM_COL32(170, 255, 200, 255));
                }
            }
            mdl->PopClipRect();
            for (int db : { -40, -20, -10, -6 }) {
                const float x = std::floor(a.x + vol_w * (db + 60) / 60.0f);
                mdl->AddLine(ImVec2(x, a.y + 1.0f), ImVec2(x, a.y + h - 1.0f), IM_COL32(0, 0, 0, 90));
            }
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(1, 1, 1, 0.06f));
            ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(1, 1, 1, 0.10f));
        }
        ImGui::SetNextItemWidth(vol_w);
        // In dB, whole steps; the bottom of the slider is silence
        if (ImGui::SliderFloat("##volume", &vol_db, Synth::MASTER_DB_MIN, Synth::MASTER_DB_MAX,
                               vol_db <= Synth::MASTER_DB_MIN + 0.5f ? "-inf dB" : "%.0f dB", ImGuiSliderFlags_AlwaysClamp)) {
            s.master_db = std::round(vol_db);
            s.apply_volume();
        }
        ImGui::PopStyleColor(3);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { s.master_db = Synth::MASTER_DB_DEFAULT; s.apply_volume(); }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Master volume in dB (0 dB = full level, the keys - and = move 1 dB).\nCtrl+click to type a value, right-click to reset to %.0f dB.\nThe two coloured bars behind it are the output level, left on top and right below: %s.", Synth::MASTER_DB_DEFAULT, pk);
        if (lim > 0.0f || hot)                                                 // the limiter working (amber) or a level near clipping (red)
            ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), lim > 0.0f ? IM_COL32(240, 170, 40, 255) : IM_COL32(230, 70, 60, 255), gs.FrameRounding, 0, 1.5f);
        if (s.muted) ImGui::PopStyleVar();

        // ---- Mute ----
        ImGui::SameLine();
        const bool was_muted = s.muted;                           // capture BEFORE the click can change it
        // While muted the button glows and slowly pulses, so a silent program is hard to miss.
        const float pulse = was_muted ? 0.5f + 0.5f * std::sin((float)ImGui::GetTime() * 5.0f) : 0.0f;
        if (was_muted && !mute_icon) {
            ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.62f + 0.18f * pulse, 0.14f + 0.08f * pulse, 0.14f + 0.08f * pulse, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.85f, 0.28f, 0.26f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(0.95f, 0.35f, 0.32f, 1.0f));
        }
        if (mute_icon ? IconButton("mute", was_muted ? IC_MUTE : IC_UNMUTE, "Master Mute", was_muted,
                                   ImGui::GetColorU32(ImVec4(1.0f, 0.38f + 0.2f * pulse, 0.34f + 0.2f * pulse, 1.0f)))
                      : ImGui::Button(was_muted ? "Master Unmute###mute" : "Master Mute###mute", ImVec2(mute_w, 0)))
            s.toggle_mute();
        if (mute_icon && ImGui::IsItemHovered()) ImGui::SetTooltip(was_muted ? "Master Unmute: the whole program is silent" : "Master Mute: silence everything");
        if (was_muted && !mute_icon) ImGui::PopStyleColor(3);
        if (was_muted && !mute_icon) {
            const ImVec2 bmin = ImGui::GetItemRectMin(), bmax = ImGui::GetItemRectMax();    // soft halo around the button
            ImDrawList* gdl = ImGui::GetWindowDrawList();
            for (int i = 1; i <= 4; ++i)
                gdl->AddRect(ImVec2(bmin.x - i, bmin.y - i), ImVec2(bmax.x + i, bmax.y + i),
                             IM_COL32(255, 70, 60, (int)((0.55f + 0.35f * pulse) * 130.0f / (float)(i * i) * 2.0f)),
                             gs.FrameRounding + i, 0, 1.5f);
        }

        }   // master_ok
        ImGui::EndChild();

        ImGui::Spacing();

        // ---- Transport ----
        const bool rec = s.recording;
        const bool running = g_transport_running.load();
        const float btn_w = std::max({ ImGui::CalcTextSize("Rec").x, ImGui::CalcTextSize("Stop").x, ImGui::CalcTextSize("Play").x }) + pad;
        const float row_y = ImGui::GetCursorPosY();                    // the pills are taller than the other buttons: the rest of the row is centred on them
        const bool pills = icon_available(IC_PLAY) && icon_available(IC_STOP);
        const bool rec_pill = icon_available(IC_REC) && icon_available(IC_REC_STOP);

        const bool paused = s.paused();
        const bool can_stop = running || paused;                       // Stop: playing, paused (recording stops with its own button)
        ImGui::BeginDisabled(rec);                                     // while recording, only the Rec button stops
        if (pills) {
            const ImVec4 pc = running ? ImVec4(0.80f, 0.55f, 0.12f, 1.0f) : ImVec4(0.16f, 0.55f, 0.26f, 1.0f);   // green to start, amber to pause
            const bool pause_ic = icon_available(IC_PAUSE);
            if (PillButton("play", running && pause_ic ? IC_PAUSE : IC_PLAY, running ? "Pause" : "Play", pc, 0)) s.toggle_play();
        } else if (ImGui::Button(running ? "Pause###play" : "Play###play", ImVec2(btn_w, 0))) {
            s.toggle_play();
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(running ? "Pause: keep the position, Play carries on from here" : paused ? "Play on from where it was paused" : "Play from the start position");

        ImGui::SameLine(0.0f, pills ? 2.0f : -1.0f);
        ImGui::BeginDisabled(!can_stop);
        if (pills) {
            const ImVec4 sc = can_stop ? ImVec4(0.36f, 0.38f, 0.42f, 1.0f) : ImVec4(0.24f, 0.25f, 0.27f, 1.0f);
            if (PillButton("stop", IC_STOP, "Stop", sc, 2)) s.stop_button();
        } else if (ImGui::Button("Stop###stop", ImVec2(btn_w, 0))) s.stop_button();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Stop: back to the start position");

        ImGui::SameLine(0.0f, pills && rec_pill ? 2.0f : -1.0f);          // the two halves of the pill sit side by side
        if (rec_pill) {
            const ImVec4 rc = rec ? ImVec4(0.78f, 0.18f, 0.18f, 1.0f) : ImVec4(0.55f, 0.16f, 0.16f, 1.0f);
            if (PillButton("rec", rec ? IC_REC_STOP : IC_REC, rec ? "Stop" : "Rec", rc, 1)) { if (rec) s.stop_transport(); else s.start_recording(); }
        } else {
            if (rec) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.70f, 0.20f, 0.20f, 1.0f));
            if (ImGui::Button(rec ? "Stop###rec" : "Rec###rec", ImVec2(btn_w, 0))) {
                if (rec) s.stop_transport(); else s.start_recording();
            }
            if (rec) ImGui::PopStyleColor();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(rec ? "Stop recording" : "Record what you play into the current channel (from the start position)");

        ImGui::SameLine();
        const float ph = pills || rec_pill ? pill_h() : ImGui::GetFrameHeight();
        const double secs = g_song_pos.load() / (double)g_sample_rate * audio_play_speed();   // song time, not wall time
        const tsig::Pos cur_pos = g_tsmap.pos(frames_to_ticks(g_song_pos.load()));
        const float x0 = ImGui::GetCursorPosX();
        char pos[48];
        std::snprintf(pos, sizeof pos, "%d:%06.3f  %d.%d", (int)(secs / 60.0), std::fmod(secs, 60.0),
                      (int)cur_pos.bar + 1, cur_pos.beat + 1);
        ImFont* big = ui_font_big();                                   // the readout is as tall as the pill
        if (big) ImGui::PushFont(big);
        const bool  show_seek = g_prefs.show_seeker;
        const float seek_h = show_seek ? (g_prefs.seeker_size == 0 ? 8.0f : g_prefs.seeker_size == 2 ? 14.0f : 11.0f) * ImGui::GetIO().FontGlobalScale : 0.0f;   // the seeker sits under the readout, flush with the pill's bottom
        ImGui::SetCursorPosY(row_y + std::max(0.0f, (ph - seek_h - ImGui::GetTextLineHeight()) * 0.4f));
        ImGui::TextUnformatted(pos);
        // Fixed width so the tempo box doesn't shift, but never narrower than the text itself (bar 1000+, minutes 10+)
        const float pos_w = std::max(ImGui::CalcTextSize("00:00.000  0000.0").x, ImGui::CalcTextSize(pos).x + gs.ItemSpacing.x);
        if (big) ImGui::PopFont();
        ImGui::SameLine(x0 + pos_w);
        const float row_cy = row_y + std::max(0.0f, (ph - ImGui::GetFrameHeight()) * 0.5f);   // where a normal-height item sits in the pill's row
        ImGui::SetCursorPosY(row_cy);

        ImGui::BeginDisabled(running);                                 // tempo is locked while playing or recording
        float bpm = (float)g_tempo[0].bpm;
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("000.0 BPM").x + gs.FramePadding.x * 2 + 8.0f);
        static bool bpm_pushed = false;
        if (ImGui::DragFloat("##bpm", &bpm, 0.5f, (float)BPM_MIN, (float)BPM_MAX, "%.1f BPM", ImGuiSliderFlags_AlwaysClamp)) {
            if (!bpm_pushed) { s.push_tempo_undo();  bpm_pushed = true; }
            s.set_bpm(bpm);
        }
        if (ImGui::IsItemDeactivated()) bpm_pushed = false;
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Starting tempo: drag, or Ctrl+click to type a value.\nTempo changes inside the song: Control tab > Tempo.\nLocked while playing or recording.");

        if (g_tempo.size() > 1) {                                      // the song changes tempo: show the one at the playhead (the box is the start)
            ImGui::SameLine();  ImGui::SetCursorPosY(row_cy);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("now");
            ImGui::SameLine();  ImGui::SetCursorPosY(row_cy);
            ImGui::Text("%.1f", tempo_at(frames_to_ticks(g_song_pos.load())));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Tempo at the playhead (BPM). The box on the left is the starting tempo.");
        }

        {   // practice speed: slower / faster playback; the tempo in the file stays, nothing is exported or saved with it
            static const double SPEEDS[] = { 0.25, 0.5, 0.75, 0.9, 1.0, 1.25, 1.5, 2.0 };
            const double cur = audio_play_speed();
            char lab[16];  std::snprintf(lab, sizeof lab, "%d%%", (int)std::lround(cur * 100.0));
            ImGui::SameLine();  ImGui::SetCursorPosY(row_cy);
            ImGui::SetNextItemWidth(ImGui::CalcTextSize("000%").x + gs.FramePadding.x * 2 + ImGui::GetFrameHeight() + 4.0f);
            ImGui::BeginDisabled(rec);
            if (cur != 1.0) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 190, 50, 255));
            const bool open_speed = ImGui::BeginCombo("##speed", lab);
            if (cur != 1.0) ImGui::PopStyleColor();
            if (open_speed) {
                for (double v : SPEEDS) {
                    char b[16];  std::snprintf(b, sizeof b, "%d%%", (int)std::lround(v * 100.0));
                    if (ImGui::Selectable(b, std::fabs(v - cur) < 1e-9)) s.set_play_speed(v);
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Playback speed, for practising: the song plays slower or faster, its tempo stays as written.\n"
                                  "Not saved and not exported (files always use the real tempo). Pad samples and the pitch are not stretched.\n"
                                  "Can be changed while playing; locked while recording.");
        }

        ImGui::SameLine();  ImGui::SetCursorPosY(row_cy);
        bool met = g_metronome.load();
        if (icon_available(IC_METRONOME)) {
            if (IconButton("metronome", IC_METRONOME, "Metronome", met, IM_COL32(255, 190, 50, 255))) g_metronome = !met;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Metronome: %s", met ? "on (click to turn off)" : "off (click to turn on)");
        } else if (ImGui::Checkbox("Metronome", &met)) g_metronome = met;

        // time signature: a button that opens a small menu (locked while playing or recording). It shows the signature at the play position;
        // the menu sets a signature from a bar on (bar 1 = the start of the song) and lists the changes
        ImGui::SameLine();  ImGui::SetCursorPosY(row_cy);
        {
            char ts[16];
            const tsig::Point& here = g_tsmap.sig_at(running ? frames_to_ticks(g_song_pos.load()) : s.play_from);
            std::snprintf(ts, sizeof ts, "%d/%d##ts", here.num, here.den);
            ImGui::BeginDisabled(running);
            static int64_t open_bar = -1;                                       // a bar picked by double-clicking a ruler
            if (IconLabelButton(IC_TIME_SIG, ts)) ImGui::OpenPopup("##tspopup");
            ImGui::EndDisabled();
            if (g_ts_edit_bar >= 0) { if (!running) { open_bar = g_ts_edit_bar;  ImGui::OpenPopup("##tspopup"); }  g_ts_edit_bar = -1; }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Time signature at the play position: beats per bar and the note that gets one beat.\nIt moves the metronome accent, the bar lines and numbers, and the MIDI file's label.\nClick to change it from a bar on (the song can change signature); a double-click on a ruler does the same for that bar. Locked while playing or recording.");
            static int from_bar = 1;
            if (ImGui::BeginPopup("##tspopup")) {
                if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();   // Esc closes it (the program takes the key from ImGui otherwise)
                if (ImGui::IsWindowAppearing()) { from_bar = open_bar >= 0 ? (int)open_bar + 1 : (int)g_tsmap.pos(s.play_from).bar + 1;  open_bar = -1; }
                const std::vector<tsig::Point> before = g_tsmap.points();            // an edit below that changes the map becomes one undo step
                ImGui::BeginDisabled(s.sig_undo_stack.empty());
                if (ImGui::SmallButton("Undo")) s.sig_undo();
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(s.sig_redo_stack.empty());
                if (ImGui::SmallButton("Redo")) s.sig_redo();
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::TextDisabled("(time signature changes only)");
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("From bar");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110.0f);
                ImGui::InputInt("##tsbar", &from_bar, 1, 1);
                from_bar = std::clamp(from_bar, 1, 100000);
                ImGui::SameLine();
                ImGui::TextDisabled(from_bar == 1 ? "(the start)" : "(to the end, or the next change)");
                const tsig::Point& at_bar = g_tsmap.sig_at(g_tsmap.bar_to_tick(from_bar - 1));
                static const int PRESETS[][2] = { {2,4}, {3,4}, {4,4}, {5,4}, {6,8}, {7,8}, {9,8}, {12,8} };
                ImGui::TextDisabled("Common");
                for (int i = 0; i < 8; ++i) {
                    char b[16];  std::snprintf(b, sizeof b, "%d/%d", PRESETS[i][0], PRESETS[i][1]);
                    if (i % 4) ImGui::SameLine();
                    if (ImGui::Button(b, ImVec2(46.0f, 0))) { audio_set_time_sig_at_bar(from_bar - 1, PRESETS[i][0], PRESETS[i][1]); ImGui::CloseCurrentPopup(); }
                }
                ImGui::Separator();
                ImGui::TextDisabled("Custom");
                int n = at_bar.num, d = at_bar.den;
                ImGui::SetNextItemWidth(110.0f);
                if (ImGui::InputInt("##tsn", &n, 1, 1)) audio_set_time_sig_at_bar(from_bar - 1, n, d);
                ImGui::SameLine();
                ImGui::TextUnformatted("/");
                ImGui::SameLine();
                static const char* DEN_NAMES[] = { "1", "2", "4", "8", "16", "32" };
                int di = tsig::den_exponent(d);
                ImGui::SetNextItemWidth(70.0f);
                if (ImGui::Combo("##tsd", &di, DEN_NAMES, 6)) audio_set_time_sig_at_bar(from_bar - 1, n, 1 << di);
                if (g_tsmap.size() > 1) {                                       // the changes after the start
                    ImGui::Separator();
                    ImGui::TextDisabled("Changes");
                    int remove = -1;
                    for (int i = 1; i < g_tsmap.size(); ++i) {
                        const tsig::Point& p = g_tsmap.at(i);
                        ImGui::PushID(i);
                        ImGui::AlignTextToFramePadding();
                        ImGui::Text("Bar %d: %d/%d", (int)g_tsmap.pos(p.tick).bar + 1, p.num, p.den);
                        ImGui::SameLine(150.0f);
                        if (ImGui::SmallButton("Go")) { s.seek(p.tick);  g_follow_paused = false; }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Remove")) remove = i;
                        ImGui::PopID();
                    }
                    if (remove >= 0) audio_remove_time_sig(g_tsmap.at(remove).tick);
                }
                s.sig_edited(before);
                ImGui::EndPopup();
            }
        }

        ImGui::SameLine();  ImGui::SetCursorPosY(row_cy);
        {
            bool lp = s.loop_on && s.has_loop();
            const bool lp_icon = icon_available(IC_LOOP);
            if (lp_icon ? IconButton("loop", IC_LOOP, "Loop", lp, IM_COL32(120, 220, 130, 255)) : ImGui::Checkbox("Loop", &lp)) s.set_loop_on(lp_icon ? !lp : lp);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Loop: repeat the marked region while playing or recording.\n"
                                  "Mark it with a right-drag on the ruler (Piano Roll or Control tab), or tick this to take 4 bars from the start position.\n"
                                  "Right-click the ruler to clear it. Recording across the end adds a take every pass; notes from earlier passes are heard from the next pass.");
        }

        // ---- Mark loop: press for the start, again for the end (the loop starts), a third time clears it ----
        ImGui::SameLine();  ImGui::SetCursorPosY(row_cy);
        {
            auto pos_name = [&](int64_t t) { return ts_pos_name(t); };
            const int state = s.loop_mark_state();
            static const char* LABELS[3] = { "Mark loop###markloop", "Mark end###markloop", "Clear loop###markloop" };
            const float mw = std::max({ ImGui::CalcTextSize("Mark loop").x, ImGui::CalcTextSize("Mark end").x, ImGui::CalcTextSize("Clear loop").x }) + pad;
            static const Icon MARK_ICONS[3] = { IC_MARK_START, IC_MARK_END, IC_CLEAR_LOOP };
            const bool mk_icon = icon_available(MARK_ICONS[state]);
            if (state == 1 && !mk_icon) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if (mk_icon ? IconButton("markloop", MARK_ICONS[state], LABELS[state], state == 1, IM_COL32(255, 190, 50, 255)) : ImGui::Button(LABELS[state], ImVec2(mw, 0))) {
                const bool same_beat = state == 1 && g_tsmap.snap_beat(frames_to_ticks(g_song_pos.load())) == s.loop_mark_start;
                s.mark_loop();
                if (same_beat) ui_toast("Move the playhead to the end of the loop first");
            }
            if (state == 1 && !mk_icon) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) {
                if (state == 0)      ImGui::SetTooltip("Mark loop: press at the start of the loop (while playing or stopped): the start is the nearest beat of the playhead.\nPress again at the end: the loop is marked and starts. Also a performance pad action.");
                else if (state == 1) ImGui::SetTooltip("Mark end. Loop start: %s. Press at the end of the loop to mark it and start looping.", pos_name(s.loop_mark_start).c_str());
                else                 ImGui::SetTooltip("Clear loop: remove the marked loop region.");
            }
        }

        // ---- Seeker: the song position under the readout; click or drag to jump (while playing it jumps, stopped it sets the start position) ----
        if (show_seek) {
            static int64_t song_end = 0;  static int song_end_age = 1000000;
            if (++song_end_age > 30) {                                 // the song's length: the last note or controller change, refreshed twice a second
                song_end_age = 0;  song_end = 0;
                for (const Track& t : s.tracks) {
                    for (const NoteEvent& n : t.notes) song_end = std::max(song_end, n.start + std::max<int64_t>(n.length, 0));
                    for (const auto& l : t.ctl) if (!l.empty()) song_end = std::max(song_end, l.back().tick);
                }
            }
            const int64_t cur = frames_to_ticks(g_song_pos.load());
            const int64_t total = std::max<int64_t>({ song_end, cur, (int64_t)g_tsmap.bar_ticks_at(0) });
            const float sh = seek_h;
            if (show_seek) ImGui::SetCursorPos(ImVec2(x0, row_y + ph - sh));
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            const float w = std::max(pos_w - gs.ItemSpacing.x, 40.0f);          // from the pill to the tempo box: does not change with the text
            ImGui::BeginDisabled(rec);
            ImGui::InvisibleButton("##seek", ImVec2(w, sh));
            const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
            ImGui::EndDisabled();
            if (act && !rec) {
                const float f = std::clamp((ImGui::GetIO().MousePos.x - p0.x) / w, 0.0f, 1.0f);
                int64_t tk = (int64_t)std::llround((double)total * f);
                if (g_prefs.seeker_snap) {                             // Settings > Seeker snaps to: the nearest beat or bar
                    tk = g_prefs.seeker_snap == 2 ? g_tsmap.snap_bar(tk) : g_tsmap.snap_beat(tk);
                }
                if (tk != s.play_from || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { s.seek(tk);  g_follow_paused = false; }
            }
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float th = g_prefs.seeker_size == 0 ? 3.0f : g_prefs.seeker_size == 2 ? 7.0f : 4.0f, ty = p0.y + (sh - th) * 0.5f;
            const float rr = th * 0.5f, a = rec ? 0.45f : 1.0f;
            dl->AddRectFilled(ImVec2(p0.x, ty), ImVec2(p0.x + w, ty + th), IM_COL32(60, 62, 68, (int)(255 * a)), rr);
            if (s.has_loop()) {
                const float lx0 = p0.x + w * (float)std::min<double>(1.0, (double)s.loop_start / total), lx1 = p0.x + w * (float)std::min<double>(1.0, (double)s.loop_end / total);
                dl->AddRectFilled(ImVec2(lx0, ty), ImVec2(std::max(lx1, lx0 + 1.0f), ty + th), IM_COL32(230, 200, 60, s.loop_on ? 150 : 70), rr);
            }
            const float px = p0.x + w * (float)std::min<double>(1.0, (double)cur / total);
            dl->AddRectFilled(ImVec2(p0.x, ty), ImVec2(std::max(px, p0.x + 1.0f), ty + th), running ? IM_COL32(235, 80, 70, 255) : paused ? IM_COL32(230, 160, 40, 255) : IM_COL32(150, 152, 160, (int)(255 * a)), rr);
            dl->AddCircleFilled(ImVec2(px, ty + th * 0.5f), (hov || act ? 1.0f : 0.0f) + std::max(th * 0.5f + 1.5f, 3.5f), IM_COL32(245, 245, 248, (int)(255 * a)));
            if (hov && !rec) {
                const float f = std::clamp((ImGui::GetIO().MousePos.x - p0.x) / w, 0.0f, 1.0f);
                const double secs_at = (double)tempo_frames_d((double)(total * f)) / g_sample_rate * audio_play_speed();
                ImGui::SetTooltip("Seek: %d:%05.2f\nClick or drag to jump there", (int)(secs_at / 60.0), std::fmod(secs_at, 60.0));
            }
        }

        // ---- Tabs ----
        ImGui::Spacing();
        static bool first_tabs = true;                                 // Settings > Start with tab: selected on the first frame only
        auto start_flag = [&](int i) { return first_tabs && g_prefs.start_tab == i ? ImGuiTabItemFlags_SetSelected : 0; };
        if (ImGui::BeginTabBar("##tabs")) {
            if (ImGui::BeginTabItem("Channels", nullptr, start_flag(0))) { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_channel_list(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Mixer", nullptr, start_flag(1)))    { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_mixer_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Effects", nullptr, (g_goto_effects ? ImGuiTabItemFlags_SetSelected : 0) | start_flag(2)))  { g_goto_effects = false; if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_effects_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Rack", nullptr, start_flag(3)))     { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_rack_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Piano Roll", nullptr, start_flag(4))) { draw_piano_roll(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Control", nullptr, start_flag(5)))  { draw_control_tab(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Notes", nullptr, start_flag(6)))    { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_notes_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Pads", nullptr, start_flag(7)))     { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_pads_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Project", nullptr, start_flag(8)))  { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_project_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Settings", nullptr, start_flag(9))) { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_settings_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            ImGui::EndTabBar();
            first_tabs = false;
        }

    }
    ImGui::EndChild();

    ImGui::Separator();
    // ---- Octave ----
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Octave");
    ImGui::SameLine(0.0f, 2.0f);

    const float bw = ImGui::GetFrameHeight() * 1.5f;           // fixed width, so the row doesn't jump around
    ImGui::BeginDisabled(s.octave_shift <= -5);                // grey out at the limit
    if (icon_available(IC_OCT_DOWN) ? IconButton("octdown", IC_OCT_DOWN, "-") : ImGui::Button("-", ImVec2(bw, 0))) s.change_octave(-1);
    ImGui::EndDisabled();

    ImGui::SameLine();
    ImGui::Text("%+d", s.octave_shift);                        // +0, +1, -2 ...
    ImGui::SameLine();

    ImGui::BeginDisabled(s.octave_shift >= 5);
    if (icon_available(IC_OCT_UP) ? IconButton("octup", IC_OCT_UP, "+") : ImGui::Button("+", ImVec2(bw, 0))) s.change_octave(+1);
    ImGui::EndDisabled();

    ImGui::SameLine();
    ImGui::TextDisabled("(lowest key: C%d)", 4 + s.octave_shift);   // base_note 60 is C4

    // ---- keyboard keys on/off indicator (Tab, or click it) ----
    ImGui::SameLine(0.0f, 16.0f);
    bool keys_clicked;
    if (icon_available(IC_KEYBOARD)) {
        keys_clicked = IconButton("keystoggle", IC_KEYBOARD, "Keys", s.keys_enabled, IM_COL32(100, 255, 30, 255));
        if (keys_clicked) s.keys_enabled = !s.keys_enabled;
    } else keys_clicked = Toggle("##keystoggle", &s.keys_enabled, "Keys on", "Keys off", IM_COL32(100, 255, 30, 255));
    if (keys_clicked && !s.keys_enabled) s.release_keyboard_notes();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Computer-keyboard piano keys (A W S E D F ...).\nTab or click: turn them on / off. The on-screen piano always works.");

    // ---- mouse piano: click height sets the velocity ----
    ImGui::SameLine(0.0f, 16.0f);
    if (icon_available(IC_VELOCITY)) { if (IconButton("byheight", IC_VELOCITY, "By height", s.strike_velocity, IM_COL32(255, 190, 50, 255))) s.strike_velocity = !s.strike_velocity; }
    else Toggle("##byheight", &s.strike_velocity, "By height", nullptr, IM_COL32(255, 190, 50, 255));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Mouse only: click lower on a piano key to play harder.\nThe velocity knob sets the maximum.");

    // ---- Numpad pads on / off (the same switch as in the Pads tab) ----
    ImGui::SameLine(0.0f, 16.0f);
    if (icon_available(IC_NUMPAD)) { if (IconButton("numpadbar", IC_NUMPAD, "Numpad", s.pads.enabled, IM_COL32(120, 200, 255, 255))) s.pads.enabled = !s.pads.enabled; }
    else Toggle("##numpadbar", &s.pads.enabled, "Numpad on", "Numpad off", IM_COL32(120, 200, 255, 255));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Numpad pads on / off (the same switch as in the Pads tab).\nNumpad 1-9 play the pads of the current bank, Numpad 0 switches the bank.\nTurn off to leave the Numpad free.");

    // ---- Hide Piano ----
    const bool tog_icon = icon_available(IC_PIANO);
    const float tog_w = tog_icon ? icon_btn_w(IC_PIANO, "") : std::max(ImGui::CalcTextSize("Hide piano").x, ImGui::CalcTextSize("Show piano").x) + pad;
    // ---- channel and instrument (click "Ch 4" for the channel list, the name for the instrument list), right-anchored left of the piano toggle ----
    const std::string foot_ch_s = s.cur().name.empty() ? "Ch " + std::to_string(s.channel + 1) : "Ch " + std::to_string(s.channel + 1) + " " + s.cur().name;
    const char* foot_ch = foot_ch_s.c_str();
    const char* foot_nm = s.cur().preset >= 0 && s.cur().preset < (int)s.preset_names.size() ? s.preset_names[s.cur().preset].c_str() : "?";
    if (std::isdigit((unsigned char)foot_nm[0])) { while (*foot_nm && *foot_nm != ' ') ++foot_nm; while (*foot_nm == ' ') ++foot_nm; }
    const float foot_ch_w = std::min(ImGui::CalcTextSize(foot_ch).x + 10.0f, 130.0f);
    const float foot_nm_w = std::min(ImGui::CalcTextSize(foot_nm).x, 150.0f) + 22.0f;
    const float foot_w = foot_ch_w + foot_nm_w;
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - tog_w - foot_w - 8.0f));
    {
        ImGui::PushID("footchan");
        ImDrawList* fdl = ImGui::GetWindowDrawList();
        const float fh_ = ImGui::GetFrameHeight(), lh_ = ImGui::GetTextLineHeight();
        const ImVec2 q0 = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##ch", ImVec2(foot_ch_w, fh_))) ImGui::OpenPopup("##chp");
        const bool h1 = ImGui::IsItemHovered();
        if (h1) ImGui::SetTooltip("%s: click to pick another channel.", ch_text(s, s.channel).c_str());
        fdl->PushClipRect(q0, ImVec2(q0.x + foot_ch_w - 4.0f, q0.y + fh_), true);
        fdl->AddText(ImVec2(q0.x + 2.0f, q0.y + (fh_ - lh_) * 0.5f), h1 ? IM_COL32(255, 255, 255, 255) : IM_COL32(170, 175, 190, 255), foot_ch);
        fdl->PopClipRect();
        if (ImGui::BeginPopup("##chp")) {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
            for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
                const int p = s.ch[c].preset;
                const std::string item = ch_item(s, c, p < (int)s.preset_names.size() ? s.preset_names[p] : std::string("?"));
                if (ImGui::Selectable(item.c_str(), c == s.channel)) s.select_channel(c);
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine(0.0f, 0.0f);
        const ImVec2 q1 = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##inst", ImVec2(foot_nm_w, fh_))) ImGui::OpenPopup("##instp");
        const bool h2 = ImGui::IsItemHovered();
        if (h2) ImGui::SetTooltip("Instrument of channel %d: click to change it.", s.channel + 1);
        fdl->PushClipRect(q1, ImVec2(q1.x + foot_nm_w - 14.0f, q1.y + fh_), true);
        fdl->AddText(ImVec2(q1.x + 2.0f, q1.y + (fh_ - lh_) * 0.5f), h2 ? IM_COL32(255, 255, 255, 255) : IM_COL32(170, 175, 190, 255), foot_nm);
        fdl->PopClipRect();
        const float ax = q1.x + foot_nm_w - 8.0f, ay = q1.y + fh_ * 0.5f;
        fdl->AddTriangleFilled(ImVec2(ax - 3.0f, ay - 1.5f), ImVec2(ax + 3.0f, ay - 1.5f), ImVec2(ax, ay + 2.0f), h2 ? IM_COL32(255, 255, 255, 255) : IM_COL32(150, 155, 170, 255));
        instrument_popup(s, s.channel);
        ImGui::PopID();
    }
    ImGui::SameLine(0.0f, 8.0f);
    if (tog_icon ? IconButton("pianotoggle", IC_PIANO, "", s.show_piano, IM_COL32(120, 200, 255, 255)) : ImGui::Button(s.show_piano ? "Hide piano###pianotoggle" : "Show piano###pianotoggle", ImVec2(tog_w, 0))) {
        s.show_piano = !s.show_piano;
        if (s.show_piano) s.piano_recenter = 3;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(s.show_piano ? "Hide the piano" : "Show the piano");

    // ---- Piano ----
    if (show_piano) draw_piano(s, keys_h);

    // ---- Footer ----
    ImGui::AlignTextToFramePadding();
    if (const char* hint = ui_hint_slot()) {                               // the mouse is over something that has a hint: show it instead
        ImGui::TextDisabled("%s", fit_text(ImGui::GetFontSize(), ImGui::GetContentRegionAvail().x, hint).c_str());
    } else {
        ImGui::Dummy(ImVec2(0.0f, ImGui::GetFrameHeight()));               // no hint: an empty line (a status message is a notification, see status_to_toast)
    }

    ImGui::Separator();
    char dsp[64];
    std::snprintf(dsp, sizeof(dsp), "DSP %.0f%%   peak %.0f%%   late blocks %d   stalls %d",
                  g_dsp_load.load() * 100.0f, g_dsp_peak.load() * 100.0f, g_late_blocks.load(), g_stalls.load());
    ImGui::ProgressBar(g_dsp_load, ImVec2(-FLT_MIN, 0), dsp);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Held notes: %d |", (int)s.held.size());
    ImGui::SameLine();
    ImGui::TextDisabled("Velocity: %d |", s.last_velocity);
    ImGui::SameLine();
    ImGui::TextDisabled("CPU: %.1f%% |", st.cpu_percent);
    ImGui::SameLine();
    ImGui::TextDisabled("Memory: %.1f MB |", st.rss_mb);
    ImGui::SameLine();
    ImGui::TextDisabled("Voices: %d (%d)", g_voices.load(), voices_recent_peak());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Voices sounding now (and the recent peak in brackets), all channels together.\nThe limit per channel is in Settings > Performance.");

    // ---- Panic (right side of the last row) ----
    const bool panic_icon = icon_available(IC_PANIC);
    const float panic_w = panic_icon ? icon_btn_w(IC_PANIC, "") : ImGui::CalcTextSize("Panic").x + pad;
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - panic_w));
    if (panic_icon ? IconButton("panic", IC_PANIC, "Panic") : ImGui::Button("Panic", ImVec2(panic_w, 0)))
        s.panic();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Panic: stop all sound at once (Esc).");


    // ---- File Dialog ----
    draw_file_dialogs(s);

    ImGui::End();
    draw_help(s);                                          // over the main window; draws only while it is on
    if (!g_drop_path.empty() && g_pads_frame != ImGui::GetFrameCount()) {              // a file was dropped, but the Pads tab is not showing
        g_drop_path.clear();
        ui_toast("Open the Pads tab, then drop the file onto a pad", true);
    }
    status_to_toast(s);                                    // a new status message appears as a notification (the footer only shows hints)
    draw_toast();
    draw_loading_box(s);
}
