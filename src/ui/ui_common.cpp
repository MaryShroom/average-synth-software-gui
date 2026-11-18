#include "ui_internal.h"
#include "audiorec.h"
float meter_pos(float peak) {                  // linear peak -> 0..1 on a -60..0 dB scale
    if (peak <= 0.001f) return 0.0f;
    return std::clamp((20.0f * std::log10(peak) + 60.0f) / 60.0f, 0.0f, 1.0f);
}
bool ui_peak_holds_active() { const bool b = g_peak_holds_busy;  g_peak_holds_busy = false;  return b || g_sample_copy_busy; }

// The two level bars. A thin peak line sits at the highest recent level of each bar, stays for a moment, then falls slowly (like Audacity's
// meter); it is kept per bar in the window's state storage, keyed by the ID stack, so every strip has its own.
void draw_level_bars(ImVec2 p, float l, float r, float h) {
    const float pad = 3.0f, bh = h - 2 * pad;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiStorage* st = ImGui::GetStateStorage();
    const ImGuiID k0 = ImGui::GetID("##peakhold");
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
    const float v[2] = { meter_pos(l), meter_pos(r) };
    for (int i = 0; i < 2; ++i) {
        const ImVec2 a(p.x + i * (BAR_W + BAR_GAP), p.y + pad), b(a.x + BAR_W, a.y + bh);
        dl->AddRectFilled(a, b, TC(METER_BG));
        const ImU32 col = v[i] > 0.9f ? TC(METER_HOT)
        : v[i] > 0.7f ? TC(METER_WARN) : TC(METER_OK);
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
            const ImU32 pc = hold > 0.9f ? TC(METER_HOLD_HOT) : hold > 0.7f ? TC(METER_HOLD_WARN) : TC(METER_HOLD_OK);
            dl->AddRectFilled(ImVec2(a.x, y), ImVec2(b.x, y + 1.5f), pc);
        }
    }
}

// Draws txt inside the Selectable that was just submitted: pad_l from its left edge, centred vertically.
void item_text(const char* txt, float pad_l) {
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    const float y = mn.y + (mx.y - mn.y - ImGui::GetTextLineHeight()) * 0.5f;
    ImGui::GetWindowDrawList()->AddText(ImVec2(mn.x + pad_l, y), ImGui::GetColorU32(ImGuiCol_Text), txt);
}

// Channel names where a channel is mentioned: ch_text for sentences ("Channel 3" or "Channel 3 (Lead)"), ch_item for list rows ("3  Lead  - Piano 1",
// or "3  Piano 1" when the channel has no name).
std::string ch_text(const Synth& s, int c) {
    std::string t = "Channel " + std::to_string(c + 1);
    if (!s.ch[c].name.empty()) t += " (" + s.ch[c].name + ")";
    return t;
}
std::string ch_item(const Synth& s, int c, const std::string& rest) {
    char n[16];  std::snprintf(n, sizeof n, "%2d", c + 1);
    std::string t = std::string(n) + "  ";
    if (s.ch[c].name.empty()) return t + rest;
    return t + s.ch[c].name + (rest.empty() ? std::string() : "  - " + rest);
}

std::string inst_label(const Synth& s, int c, bool strip_number) {
    if (s.ch[c].smp.on && !s.ch[c].smp.zones.empty()) return "Sampler: " + s.sample_label(c);
    const int p = s.ch[c].preset;
    std::string n = p >= 0 && p < (int)s.preset_names.size() ? s.preset_names[(size_t)p] : std::string("?");
    if (strip_number && !n.empty() && std::isdigit((unsigned char)n[0])) { size_t i = 0;  while (i < n.size() && n[i] != ' ') ++i;  while (i < n.size() && n[i] == ' ') ++i;  n = n.substr(i); }
    return n;
}
std::string fit_text(const std::string& t, float max_w) {
    if (ImGui::CalcTextSize(t.c_str()).x <= max_w) return t;
    std::string r = t;
    while (!r.empty()) {
        do r.pop_back(); while (!r.empty() && ((unsigned char)r.back() & 0xC0) == 0x80);          // (whole UTF-8 characters)
        if (ImGui::CalcTextSize((r + "...").c_str()).x <= max_w) break;
    }
    return r + "...";
}

// The channel name box: a small popup that opens on a double-click or right-click on a channel's label.
// Call it every frame right after the label item (same ID stack); open = true on the frame that asks for it.
// Enter applies, Esc / a click elsewhere cancels, an empty name goes back to "Channel N".
void channel_rename_popup(Synth& s, int c, bool open) {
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
void follow_user_scrolled() { if (g_transport_running.load()) g_follow_paused = true; }   // the user scrolled by hand while the song plays

// How many ticks from the left edge of the time area the playhead sits, for "playhead at N%". `lane_w` is the time area in pixels; `key_w` the fixed
// column left of it (the piano keys, the drum names; 0 for the previews). The percentage is measured over the whole view, that column included, so 50% is
// the middle of the window, not of the lane (which would look pushed to the right by half the key column).
int64_t follow_lead_ticks(float lane_w, float key_w, float tick_px) {
    float px = (lane_w + key_w) * (float)(g_prefs.follow_pos / 100.0) - key_w;
    px = std::clamp(px, 0.0f, lane_w * 0.99f);                          // 0% = the left edge, 100% = the right edge
    return (int64_t)(px / tick_px);
}

int64_t follow_view_start(int64_t start, int64_t width, int64_t cur_tick, int64_t lead) {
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
float playhead_x(float x_tick0, float x_l, float tick_px, int64_t cur_tick, float scroll_x, float visible_w, float key_w) {
    const float true_x = x_tick0 + cur_tick * tick_px;
    if (g_prefs.follow_mode != 1 || g_follow_paused) return true_x;
    const int64_t first = (int64_t)std::floor(scroll_x / tick_px);
    const int64_t lead  = follow_lead_ticks(visible_w, key_w, tick_px);
    return cur_tick - first >= lead ? std::floor(x_l + lead * tick_px) : true_x;
}

// Width in pixels of the part of the roll / Control tab where time is drawn: inside the border and the vertical scroll bar, right of the keys.
// (The window width is wider than that, and the playhead position in per cent would be measured against the wrong width.) Call inside the child.
float view_lane_w(float key_w) {
    return std::max(1.0f, ImGui::GetContentRegionAvail().x - key_w);
}

// The roll's / Control tab's part of following: scrolls the view, and notices when somebody else did (the wheel, the scroll bar).
void follow_scroll(float tick_px, float key_w, int64_t cur_tick) {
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

// page_only: the Rack shows one bar at a time, so it has no Smooth: Smooth counts as Page there, and the button toggles Page <-> Off.
static Icon follow_icon(bool page_only = false) {
    static const Icon IC[3] = { IC_FOLLOW_PAGE, IC_FOLLOW_SMOOTH, IC_FOLLOW_OFF };
    const bool paused = g_follow_paused && g_prefs.follow_mode != 2 && g_transport_running.load();
    const int mode = std::clamp(g_prefs.follow_mode, 0, 2);
    return paused ? IC_FOLLOW_PAUSE : IC[page_only && mode == 1 ? 0 : mode];
}
float follow_btn_w() {
    return icon_available(follow_icon()) ? icon_btn_w(follow_icon(), "") : ImGui::CalcTextSize("Follow: Smooth", nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
}

// The small "Follow: Page" button: click cycles Page -> Smooth -> Off. Same setting everywhere.
void follow_button(const char* id, bool page_only) {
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

// ---------------------------------------------------------------- icon buttons
// No background: the icon alone, grey, white under the mouse, in `active_col` while the button is switched on. Disabled ones fade with BeginDisabled like every button. When the icon is missing the button is the usual text button, so the program
// works without the icons/ folder. Put the explanation in a tooltip (tip) after the call: the icon has no label.
float g_icon_btn_scale = 1.0f;     // < 1 while a crowded row shrinks its icon buttons (see the transport row)

float icon_btn_w(Icon ic, const char* fallback) {
    return icon_available(ic) ? ImGui::GetFrameHeight() * 1.25f : TbWrap::btn(fallback);
}

bool IconButton(const char* id, Icon ic, const char* fallback, bool active, ImU32 active_col) {
    char lab[96];
    std::snprintf(lab, sizeof lab, "%s###%s", fallback, id);
    if (!icon_available(ic)) {
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        const bool c = ImGui::Button(lab);
        if (active) ImGui::PopStyleColor();
        return c;
    }
    const float h = ImGui::GetFrameHeight();
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), sz(std::floor(icon_btn_w(ic, fallback) * g_icon_btn_scale), h);
    const bool clicked = ImGui::InvisibleButton(id, sz);
    const bool hov = ImGui::IsItemHovered(), down = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (!active_col) active_col = TC(ICON_BTN_ACTIVE);
    ImU32 col = active ? active_col : (hov || down) ? TC(UI_ICON_HOVER) : TC(UI_ICON);   // only the icon lights up
    col = ImGui::GetColorU32(ImGui::ColorConvertU32ToFloat4(col));       // the style alpha (disabled)
    const float is = std::floor(std::min((float)ICON_LOGICAL_PX, h - 2.0f) * g_icon_btn_scale);
    const ImVec2 c(std::floor(p0.x + sz.x * 0.5f), std::floor(p0.y + sz.y * 0.5f));
    ImVec2 uv0, uv1;  icon_uv(ic, uv0, uv1);
    dl->AddImage(g_icon_tex, ImVec2(c.x - is * 0.5f, c.y - is * 0.5f), ImVec2(c.x + is * 0.5f, c.y + is * 0.5f), uv0, uv1, col);
    return clicked;
}

void draw_arrow(ImDrawList* dl, ArrowDir dir, ImVec2 c, float size, ImU32 col) {
    const Icon ic = dir == ARROW_DOWN ? IC_DOWN : dir == ARROW_UP ? IC_UP : IC_NEXT;
    if (icon_available(ic)) {
        const float h = std::floor(size * 0.5f);
        c = ImVec2(std::floor(c.x), std::floor(c.y));
        ImVec2 uv0, uv1;  icon_uv(ic, uv0, uv1);
        dl->AddImage(g_icon_tex, ImVec2(c.x - h, c.y - h), ImVec2(c.x + h, c.y + h), uv0, uv1, col);
        return;
    }
    const float w = size * 0.3f, d = size * 0.2f;
    if (dir == ARROW_DOWN)     dl->AddTriangleFilled(ImVec2(c.x - w, c.y - d * 0.75f), ImVec2(c.x + w, c.y - d * 0.75f), ImVec2(c.x, c.y + d), col);
    else if (dir == ARROW_UP)  dl->AddTriangleFilled(ImVec2(c.x - w, c.y + d * 0.75f), ImVec2(c.x + w, c.y + d * 0.75f), ImVec2(c.x, c.y - d), col);
    else                       dl->AddTriangleFilled(ImVec2(c.x - d * 0.75f, c.y - w), ImVec2(c.x - d * 0.75f, c.y + w), ImVec2(c.x + d, c.y), col);
}

bool CheckBox(const char* label, bool* v) {
    if (!icon_available(IC_CHECK)) return ImGui::Checkbox(label, v);
    const ImU32 col = ImGui::GetColorU32(ImGuiCol_CheckMark);
    ImGui::PushStyleColor(ImGuiCol_CheckMark, ImVec4(0, 0, 0, 0));                  // ImGui draws its own tick invisibly; ours goes on top
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const bool changed = ImGui::Checkbox(label, v);
    ImGui::PopStyleColor();
    if (*v) {
        const float sq = ImGui::GetFrameHeight();
        const float is = std::floor(sq * 0.8f);
        const ImVec2 c(std::floor(p0.x + sq * 0.5f), std::floor(p0.y + sq * 0.5f));
        ImVec2 uv0, uv1;  icon_uv(IC_CHECK, uv0, uv1);
        ImGui::GetWindowDrawList()->AddImage(g_icon_tex, ImVec2(c.x - is * 0.5f, c.y - is * 0.5f), ImVec2(c.x + is * 0.5f, c.y + is * 0.5f), uv0, uv1, col);
    }
    return changed;
}

// The icon alone in a box of the given size (Mixer, Rack and Channels switches). The caller checks icon_available first.
bool IconSized(const char* id, Icon ic, ImVec2 sz, bool active, ImU32 active_col) {
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, sz);
    const bool hov = ImGui::IsItemHovered(), down = ImGui::IsItemActive();
    ImU32 col = active ? active_col : (hov || down) ? TC(UI_ICON_HOVER) : TC(UI_ICON_DIM);
    col = ImGui::GetColorU32(ImGui::ColorConvertU32ToFloat4(col));
    const float is = std::min({ (float)ICON_LOGICAL_PX, sz.y - 2.0f, sz.x - 2.0f });
    const ImVec2 c(std::floor(p0.x + sz.x * 0.5f), std::floor(p0.y + sz.y * 0.5f));
    ImVec2 uv0, uv1;  icon_uv(ic, uv0, uv1);
    ImGui::GetWindowDrawList()->AddImage(g_icon_tex, ImVec2(c.x - is * 0.5f, c.y - is * 0.5f), ImVec2(c.x + is * 0.5f, c.y + is * 0.5f), uv0, uv1, col);
    return clicked;
}

// An icon with its label beside it (no background), for places with room such as the Project tab. Without the icon: the usual text button.
bool IconLabelButton(Icon ic, const char* label) {
    if (!icon_available(ic)) return ImGui::Button(label);
    const ImGuiStyle& gs = ImGui::GetStyle();
    const float k = g_icon_btn_scale, pad = std::floor(gs.FramePadding.x * k);
    const float h = ImGui::GetFrameHeight(), is = std::floor(std::min((float)ICON_LOGICAL_PX, h - 2.0f) * k);
    const char* shown_end = std::strstr(label, "##");
    const ImVec2 ts = ImGui::CalcTextSize(label, shown_end);
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), sz(pad + is + 4.0f + ts.x + pad, h);
    const bool clicked = ImGui::InvisibleButton(label, sz);
    const bool hov = ImGui::IsItemHovered(), down = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 col = ImGui::GetColorU32(ImGui::ColorConvertU32ToFloat4((hov || down) ? TC(ICON_BTN_HOVER) : TC(ICON_BTN)));
    ImVec2 uv0, uv1;  icon_uv(ic, uv0, uv1);
    const float iy = std::floor(p0.y + (h - is) * 0.5f), ix = p0.x + pad;
    dl->AddImage(g_icon_tex, ImVec2(ix, iy), ImVec2(ix + is, iy + is), uv0, uv1, col);
    dl->AddText(ImVec2(ix + is + 4.0f, p0.y + (h - ts.y) * 0.5f), col, label, shown_end);
    return clicked;
}

// A button that is only its text: grey, white under the mouse, blue with a thin line under it while it is the one switched on (the lane buttons of
// the Control tab). Same width as a normal button (TbWrap::btn), so the toolbar wrapping works unchanged.
bool TextButton(const char* label, bool active) {
    const ImGuiStyle& gs = ImGui::GetStyle();
    const float h = ImGui::GetFrameHeight();
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), sz(ts.x + gs.FramePadding.x * 2.0f, h);
    const bool clicked = ImGui::InvisibleButton(label, sz);
    const bool hov = ImGui::IsItemHovered(), down = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec4 c = ImGui::ColorConvertU32ToFloat4(active ? TC(ICON_BTN_ACTIVE) : (hov || down) ? TC(ICON_BTN_HOVER) : TC(ICON_BTN));
    const ImU32 col = ImGui::GetColorU32(c);
    dl->AddText(ImVec2(p0.x + gs.FramePadding.x, std::floor(p0.y + (h - ts.y) * 0.5f)), col, label, nullptr);
    if (active) dl->AddLine(ImVec2(p0.x + gs.FramePadding.x, p0.y + h - 3.0f), ImVec2(p0.x + sz.x - gs.FramePadding.x, p0.y + h - 3.0f), col, 1.0f);
    return clicked;
}

// The icon that stands for a label ("Snap:", "Zoom:", ...) in front of a control: not clickable, grey, with `tip` as its tooltip. Without the
// icon it is the text label. label_icon_w is its width.
float label_icon_w(Icon ic, const char* text) {
    return icon_available(ic) ? ImGui::GetFrameHeight() : ImGui::CalcTextSize(text).x;
}
void LabelIcon(Icon ic, const char* text, const char* tip) {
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
                                         ImGui::GetColorU32(ImGui::ColorConvertU32ToFloat4(hov ? TC(ICON_BTN_HOVER) : TC(ICON_BTN))));
}
void WrappedTooltip(const char* fmt, ...) {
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
float pill_h() { return std::floor(ImGui::GetFrameHeight() * 1.5f); }      // taller than a normal button; the icon keeps its size
static float pill_btn_w(Icon ic, const char* fallback) {
    return icon_available(ic) ? ImGui::GetFrameHeight() * 1.9f : TbWrap::btn(fallback);
}

bool PillButton(const char* id, Icon ic, const char* fallback, ImVec4 colour, int side) {   // side: 0 = left end of the pill, 1 = right end, 2 = middle (square)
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
    // the only rounded plates left in the program: the outer ends of the pill are half circles, the middle (Stop) stays square
    const ImDrawFlags rf = side == 0 ? ImDrawFlags_RoundCornersLeft : side == 1 ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersNone;
    dl->AddRectFilled(p0, ImVec2(p0.x + sz.x, p0.y + sz.y), ImGui::GetColorU32(f), side == 2 ? 0.0f : std::floor(sz.y * 0.5f), rf);
    const float is = std::min((float)ICON_LOGICAL_PX, ImGui::GetFrameHeight() - 4.0f);   // the icon keeps the size it had in the shorter pill
    const ImVec2 c(std::floor(p0.x + sz.x * 0.5f), std::floor(p0.y + sz.y * 0.5f));
    ImVec2 uv0, uv1;  icon_uv(ic, uv0, uv1);
    dl->AddImage(g_icon_tex, ImVec2(c.x - is * 0.5f, c.y - is * 0.5f), ImVec2(c.x + is * 0.5f, c.y + is * 0.5f), uv0, uv1, ImGui::GetColorU32(ImVec4(1, 1, 1, 1)));
    return clicked;
}

// Draws the bar across the free width of the row. Returns true while the user is changing the view (every frame of a drag): out_start / out_vis
// are then the new first tick and number of ticks on screen (out_vis differs from info.visible only when an edge is dragged).
bool view_bar(const char* id, const ViewBarInfo& v, int64_t& out_start, int64_t& out_vis) {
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
    auto col = [&](theme::Id id, int al = -1) { const ImU32 c = theme::col(id);  const int a = al < 0 ? (int)(c >> 24) : al;  return (c & 0x00FFFFFFu) | ((ImU32)(a * dim / 255) << 24); };   // the theme colour, dimmed while the bar is off
    dl->AddRectFilled(ImVec2(p0.x, y0), ImVec2(p0.x + w, y1), col(theme::VIEWBAR_BG));
    if (v.loop_e > v.loop_s)
        dl->AddRectFilled(ImVec2(p0.x + v.loop_s * k, y0), ImVec2(p0.x + std::max(v.loop_s * k + 2.0f, v.loop_e * k), y1), col(theme::VIEWBAR_LOOP));
    const bool on = changed;
    dl->AddRectFilled(ImVec2(p0.x + a, y0), ImVec2(p0.x + b, y1), col(theme::VIEWBAR_WIN, on ? 120 : 80));
    dl->AddRect(ImVec2(p0.x + a, y0), ImVec2(p0.x + b, y1), col(theme::VIEWBAR_WIN_EDGE));
    if (v.lead >= 0 && g_prefs.follow_mode != 2) {                         // grey: where Follow keeps the playhead ("playhead at N%")
        const float fx = std::floor(p0.x + std::clamp((a + v.lead * k), a, b - 1.0f));
        dl->AddLine(ImVec2(fx, y0), ImVec2(fx, y1), col(theme::VIEWBAR_LEAD), 1.0f);
    }
    if (v.cur >= 0) {
        const float x = std::floor(p0.x + std::min((float)v.cur * k, w - 1.0f));
        const bool playing = g_transport_running.load();                   // red while playing, grey for the parked playhead
        dl->AddLine(ImVec2(x, y0 - 2.0f), ImVec2(x, y1 + 2.0f), playing ? col(theme::PLAYHEAD) : col(theme::VIEWBAR_PARK), 2.0f);
    }
    return changed;
}
constexpr float MARK_Y0 = 17.0f, MARK_Y1 = 31.0f;   // the marker row inside it
// Hovering a ruler: the time (following the tempo map) and the bar and beat under the mouse.
int roll_snap_step() { return roll_snap_ticks(); }
int ruler_step(int tab_step) { return g_prefs.ruler_snap == 0 ? std::max(tab_step, 1) : ruler_snap_ticks(); }   // As roll: the tab's own step

void ruler_hover_tip(int64_t tick, int step) {
    tick = g_tsmap.snap_round(std::max<int64_t>(0, tick), step);          // where a click would put the start position
    char t[32], p[32];
    fmt_time(t, sizeof t, tick);
    fmt_pos(p, sizeof p, tick);
    const tsig::Pos pos = g_tsmap.pos(tick);
    ImGui::SetTooltip("%s\nBar %d, beat %d  (%s)", t, (int)pos.bar + 1, pos.beat + 1, p);
}

int64_t snap_floor(int64_t v, int step) { return g_tsmap.snap_floor(v, step); }      // a position: the grid starts at each bar line (time-signature map)
int64_t snap_round(int64_t v, int step) { return g_tsmap.snap_round(v, step); }
static int64_t round_len(int64_t v, int step) { return v < 0 ? 0 : (v + step / 2) / step * step; }   // a length: no bar involved

// Vertical lines of the time-signature map for a view: bar lines and (when there is room) beat lines.
void draw_beat_lines(ImDrawList* dl, int64_t t_first, int64_t t_last, float tick_px, float x_tick0, float y0, float y1) {
    g_tsmap.for_each_beat(t_first, t_last, [&](int64_t k, bool bar) {
        if (!bar && g_tsmap.beat_ticks_at(k) * tick_px < 14.0f) return;
        const float x = std::floor(x_tick0 + k * tick_px);
        dl->AddLine(ImVec2(x, y0), ImVec2(x, y1), bar ? TC(LANE_GRID_BAR) : TC(LANE_GRID_BEAT));
    });
}

// The bar lines of a ruler with their numbers; a bar where the signature changes also shows the new one ("3/4").
void draw_bar_numbers(ImDrawList* dl, int64_t t_first, int64_t t_last, float tick_px, float x_tick0, float y_top, float x_min) {
    g_tsmap.for_each_beat(g_tsmap.bar_start(t_first), t_last, [&](int64_t k, bool bar) {
        if (!bar) return;
        const float x = std::floor(x_tick0 + k * tick_px);
        if (x < x_min) return;
        char b[16];  std::snprintf(b, sizeof b, "%d", (int)g_tsmap.pos(k).bar + 1);
        dl->AddLine(ImVec2(x, y_top), ImVec2(x, y_top + ROLL_RULER_H), TC(RULER_BAR_LINE));
        dl->AddText(ImVec2(x + 4.0f, y_top + 2.0f), TC(RULER_BAR_TEXT), b);
        const int pi = g_tsmap.index_at(k);
        if (g_tsmap.at(pi).tick == k && pi > 0) {
            char sg[16];  std::snprintf(sg, sizeof sg, "%d/%d", g_tsmap.at(pi).num, g_tsmap.at(pi).den);
            dl->AddText(ImVec2(x + 4.0f + ImGui::CalcTextSize(b).x + 5.0f, y_top + 2.0f), TC(RULER_SIG), sg);
        }
    });
}
// Where the tempo's number starts, right of its line: past the bar number (and the signature) when it sits on a bar line
float tempo_label_dx(int64_t tick) {
    if (g_tsmap.bar_start(tick) != tick) return 6.0f;
    float dx = 30.0f;
    const int pi = g_tsmap.index_at(tick);
    if (pi > 0 && g_tsmap.at(pi).tick == tick) dx += ImGui::CalcTextSize("00/00").x + 4.0f;
    return dx;
}

// The grid of the roll and the Control tab: a line every `grid` ticks from each bar line (only beats and bars when that would be too dense).
void draw_grid_lines(ImDrawList* dl, int64_t t_first, int64_t t_last, int grid, float tick_px, float x_tick0, float y0, float y1) {
    auto line = [&](int64_t k, int level) {
        const float x = std::floor(x_tick0 + k * tick_px);
        dl->AddLine(ImVec2(x, y0), ImVec2(x, y1), level == 2 ? TC(ROLL_GRID_BAR) : level == 1 ? TC(ROLL_GRID_BEAT) : TC(ROLL_GRID_SUB));
    };
    if (grid * tick_px < 6.0f) g_tsmap.for_each_beat(t_first, t_last, [&](int64_t k, bool bar) { line(k, bar ? 2 : 1); });
    else                       g_tsmap.for_each_grid(t_first, t_last, grid, line);
}

void sort_track(Track& t) {
    std::stable_sort(t.notes.begin(), t.notes.end(),
                     [](const NoteEvent& a, const NoteEvent& b) { return a.start < b.start; });
}

void quantize_track(Track& t, int step) {
    for (NoteEvent& n : t.notes) {
        if (n.length < 0) continue;
        n.start  = snap_round(n.start, step);
        n.length = std::max<int64_t>(step, round_len(n.length, step));
    }
    sort_track(t);
}

// Width of the scrolling canvas in ticks, the same for the piano roll and the Control tab: the song plus a few empty bars.
// While playing or recording it always reaches a whole view past the playhead: Follow scrolls to (playhead - lead), and a canvas that ends sooner
// would clamp that scroll (the playhead ran out of the window until the canvas grew by the next bar).
int64_t canvas_ticks(const Track& t, bool running, int64_t cur_tick, float tick_px) {
    int64_t end_tick = running ? cur_tick + (int64_t)(std::max(g_roll_view_w, 100.0f) / tick_px) : 0;
    for (const NoteEvent& n : t.notes) end_tick = std::max(end_tick, n.start + std::max<int64_t>(n.length, 0));
    for (const auto& l : t.ctl) if (!l.empty()) end_tick = std::max(end_tick, l.back().tick);
    end_tick = std::max(end_tick, frames_to_ticks(arec::end_frame()));          // the audio takes count too
    return std::max<int64_t>(g_tsmap.bar_to_tick(8), g_tsmap.bar_to_tick(g_tsmap.pos(end_tick).bar + 3));      // 8+ bars
}

// The view bar of the piano roll and the Control tab (they share the scroll and the zoom): `total_ticks` is the canvas length.
void roll_view_bar(const Synth& s, float& ppb, int64_t total_ticks, int64_t cur_tick, float key_w) {
    follow_button("##viewfollow");                                         // Follow sits left of the bar (the same setting everywhere)
    ImGui::SameLine();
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
void loop_ruler_mouse(Synth& s, bool in_ruler, int64_t m_tick) {
    static bool drag = false, moved = false;
    static int64_t anchor = 0;
    auto snap = [&](int64_t t) { return g_tsmap.snap_round(std::max<int64_t>(0, t), ruler_step(roll_snap_step())); };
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
            s.loop_start = s.loop_end = 0;  s.loop_on = false;  s.loop_follow = false;  s.sync_loop();
            s.status = "Loop cleared";
        }
        drag = false;
    }
}

// The marked region: a strip along the bottom of the ruler and a faint tint over the canvas (teal when the loop is on, grey when off).
void draw_loop_band(ImDrawList* dl, const Synth& s, bool ruler, float x_tick0, float tick_px, float x_l, float x_r, float y0, float y1) {
    if (!s.has_loop()) return;
    const float xa = x_tick0 + s.loop_start * tick_px, xb = x_tick0 + s.loop_end * tick_px;
    const float a = std::max(xa, x_l), b = std::min(xb, x_r);
    const bool on = s.loop_on;
    if (b > a) {
        if (ruler) dl->AddRectFilled(ImVec2(a, y1 - 8.0f), ImVec2(b, y1), on ? TCA(LOOP_ON, 200) : TCA(LOOP_OFF, 140));
        else       dl->AddRectFilled(ImVec2(a, y0), ImVec2(b, y1), on ? TCA(LOOP_ON, 26) : TCA(LOOP_OFF, 16));
    }
    const ImU32 edge = on ? TCA(LOOP_ON_EDGE, 220) : TCA(LOOP_OFF_EDGE, 160);
    if (xa >= x_l && xa <= x_r) dl->AddLine(ImVec2(xa, y0), ImVec2(xa, y1), edge, 1.0f);
    if (xb >= x_l && xb <= x_r) dl->AddLine(ImVec2(xb, y0), ImVec2(xb, y1), edge, 1.0f);
}

// ---- song markers (named flags in the second row of the ruler) ----
// Click a flag to jump there. Double-click an empty spot of the row (or right-click: Add marker here) to add one; right-click a flag to rename or delete it.
static float marker_tab_w(const std::string& name) { return ImGui::CalcTextSize(name.c_str()).x + 8.0f; }

bool in_marker_row(ImVec2 mp, float ruler_top, float x_l, bool hovered) {
    return hovered && mp.x > x_l && mp.y >= ruler_top + MARK_Y0 && mp.y < ruler_top + ROLL_RULER_H;   // the flags are MARK_Y0..MARK_Y1 tall, but the row reaches the bottom of the ruler
}

// The faint line through the canvas, and (in the ruler) the flag with its name.
void draw_marker_lines(ImDrawList* dl, const Synth& s, float x_tick0, float tick_px, float x_l, float x_r, float y0, float y1) {
    for (const SongMarker& m : s.markers) {
        const float x = std::floor(x_tick0 + m.tick * tick_px);
        if (x < x_l || x > x_r) continue;
        dl->AddLine(ImVec2(x, y0), ImVec2(x, y1), TCA(MARKER_LINE, 60), 1.0f);
    }
}
void draw_marker_flags(ImDrawList* dl, const Synth& s, float x_tick0, float tick_px, float x_l, float x_r, float ruler_top, bool whole_only) {
    for (const SongMarker& m : s.markers) {
        const float x = std::floor(x_tick0 + m.tick * tick_px), w = marker_tab_w(m.name);
        if (x > x_r || x + w < x_l || (whole_only && x < x_l)) continue;
        dl->AddLine(ImVec2(x, ruler_top), ImVec2(x, ruler_top + ROLL_RULER_H), TC(MARKER_LINE), 1.0f);
        dl->AddRectFilled(ImVec2(x, ruler_top + MARK_Y0), ImVec2(x + w, ruler_top + MARK_Y1), TCA(MARKER_FLAG, 235));
        dl->AddText(ImVec2(x + 4.0f, ruler_top + MARK_Y0 + (MARK_Y1 - MARK_Y0 - ImGui::GetFontSize()) * 0.5f), TC(MARKER_TEXT), m.name.c_str());
    }
}

// Mouse handling for the marker row; call once per frame where the ruler is (the popup lives in the caller's window).
void marker_ruler_ui(Synth& s, bool in_mrow, ImVec2 mp, float x_tick0, float tick_px, int64_t m_tick) {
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
        const int64_t at = g_tsmap.snap_round(std::max<int64_t>(0, m_tick), ruler_step(roll_snap_step()));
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
void center_next_window() {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
}
