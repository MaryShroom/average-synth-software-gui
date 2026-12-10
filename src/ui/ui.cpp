#include "midi_in.h"
#include "ui_internal.h"
#include "audiorec.h"
#include "tempo_detect.h"

// ---------------------------------------------------------------- start-up screen and "Loading ..." box
// Cuts the end off and adds "..." until the text is no wider than max_w.
std::string fit_text(float size, float max_w, std::string text) {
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
    centred_text(dl, fs * 2.2f, top, TC(SPLASH_TITLE), APP_NAME);
    centred_text(dl, fs * 1.1f, top + fs * 2.2f + 6.0f, TC(SPLASH_VERSION), std::string("version ") + APP_VERSION);
    const float ry = std::floor(top + fs * 2.2f + fs * 1.1f + 22.0f);                     // thin rule under the title
    dl->AddLine(ImVec2(std::floor(sz.x * 0.3f), ry), ImVec2(std::floor(sz.x * 0.7f), ry), TC(SPLASH_LINE));
    centred_text(dl, fs * 1.3f, std::floor(sz.y * 0.5f - fs * 0.65f), TC(SPLASH_TEXT), line);
}

// While a soundfont is waiting to load (Synth::pending_font): dim the window and say what is happening. The main loop
// starts the real (blocking) load right after this frame was shown, so the box is on screen while the program is busy.
static void draw_loading_box(Synth& s) {
    if (s.pending_font < 0 || s.pending_font >= (int)s.fonts.size()) return;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 sz = ImGui::GetIO().DisplaySize;
    const float  fs = ImGui::GetFontSize();
    dl->AddRectFilled(ImVec2(0, 0), sz, TC(DIALOG_DIM));
    const float  tfs = fs * 1.2f;
    std::string what = "Loading " + s.fonts[s.pending_font].filename().string();
    if (!s.pending_project.empty()) what += " for " + s.pending_project.filename().string();
    const std::string msg = fit_text(tfs, sz.x - 20.0f - 48.0f, what + " ...");
    const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(tfs, FLT_MAX, 0.0f, msg.c_str());
    const float  bw = ts.x + 48.0f, bh = ts.y + 36.0f;
    const ImVec2 p0(std::floor((sz.x - bw) * 0.5f), std::floor((sz.y - bh) * 0.5f));
    const ImVec2 p1(p0.x + bw, p0.y + bh);
    dl->AddRectFilled(p0, p1, TC(DIALOG_BG));
    dl->AddRect(p0, p1, TC(DIALOG_BORDER));
    dl->AddText(ImGui::GetFont(), tfs, ImVec2(std::floor(p0.x + 24.0f), std::floor(p0.y + 18.0f)), TC(DIALOG_TEXT), msg.c_str());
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

    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), TC(TITLE_BG));
    dl->AddLine(ImVec2(0, H), ImVec2(W, H), TC(TITLE_LINE));

    // Flat buttons: kind 0 minimize, 1 maximize / restore, 2 close, 3 help
    auto button = [&](const char* id, float x, float w, int kind) {
        ImGui::SetCursorPos(ImVec2(x, 0));
        const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, H));
        const bool hov = ImGui::IsItemHovered(), down = ImGui::IsItemActive();
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        if (hov || down) dl->AddRectFilled(a, b, kind == 2 ? (down ? TC(TITLE_CLOSE_DOWN) : TC(TITLE_CLOSE))
                                                          : TCA(TITLE_BTN_HOVER, down ? 52 : 28));
        const ImVec2 c(std::floor((a.x + b.x) * 0.5f), std::floor((a.y + b.y) * 0.5f));
        if (kind != 4) {   // the icons/ files when there are some (the same four icons the drawn ones below stand in for)
            const Icon ic = kind == 0 ? IC_MINIMIZE : kind == 1 ? (maxed ? IC_RESTORE : IC_MAXIMIZE) : kind == 2 ? IC_CLOSE : IC_HELP;
            if (icon_available(ic)) {
                const float is = std::min(10.0f, H - 8.0f);
                ImVec2 uv0, uv1;  icon_uv(ic, uv0, uv1);
                dl->AddImage(g_icon_tex, ImVec2(c.x - is * 0.5f, c.y - is * 0.5f), ImVec2(c.x + is * 0.5f, c.y + is * 0.5f), uv0, uv1,
                             (hov || down) ? TC(TITLE_ICON_HOVER) : TC(TITLE_ICON));
                return clicked;
            }
        }
        const float r = std::floor(H * 0.17f);
        const ImU32 col = TC(TITLE_GLYPH);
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
    dl->AddText(ImVec2(fps_x, (H - T) * 0.5f), TC(TITLE_DIM), fps);

    // Title: "* project - Average Synth Software | render driver" (the * marks unsaved changes)
    std::string title = std::string(s.dirty ? "* " : "") +
        (s.project_path.empty() ? std::string("untitled") : s.project_path.filename().string()) + " - Average Synth Software";
    if (!g_render_active.empty()) title += " | " + g_render_active;
    dl->PushClipRect(ImVec2(0, 0), ImVec2(std::max(0.0f, fps_x - 8.0f), H), true);
    dl->AddText(ImVec2(10.0f, (H - T) * 0.5f), TC(TITLE_TEXT), title.c_str());
    dl->PopClipRect();

    // A thin outline, since a borderless window has no edge of its own
    if (!maxed) ImGui::GetForegroundDrawList()->AddRect(ImVec2(0, 0), io.DisplaySize, TC(WINDOW_FRAME));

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
        const bool  show_close = fullscreen || g_tiling_wm;                                                                             // no title bar with a close button of its own
        const float close_w = show_close ? full_w + gs.ItemSpacing.x : 0.0f;                                                            // a square button like the fullscreen one
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                            std::max(0.0f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(fps).x - 2.0f * gs.ItemSpacing.x - full_w - help_w - close_w));
        ImGui::TextDisabled("%s", fps);
        ImGui::SameLine();
        {
            ImGui::InvisibleButton("##hdr_full", ImVec2(full_w, ImGui::GetFrameHeight()));
            const bool hov = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked()) toggle_fullscreen(s);
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            ImDrawList* hdl = ImGui::GetWindowDrawList();
            if (hov) hdl->AddRectFilled(a, b, TC(TITLE_BTN_HOVER));
            const bool is_full = g_window && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP;
            draw_fullscreen_glyph(hdl, ImVec2(std::floor((a.x + b.x) * 0.5f), std::floor((a.y + b.y) * 0.5f)), std::floor(full_w * 0.26f),
                                  hov ? TC(TITLE_ICON_HOVER) : TC(TITLE_ICON), is_full);
            ImGui::SetItemTooltip(is_full ? "Leave fullscreen (F11)" : "Fullscreen (F11)");
        }
        ImGui::SameLine();
        if (IconButton("help", IC_HELP, "?")) s.show_help = !s.show_help;
        ImGui::SetItemTooltip("Keyboard help: every key and what it does (F1)");
        if (show_close) {                       // fullscreen and tiling window managers: the window has no close button of its own
            ImGui::SameLine();
            ImGui::InvisibleButton("##hdr_close", ImVec2(full_w, ImGui::GetFrameHeight()));
            const bool hov = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked()) { SDL_Event q{};  q.type = SDL_QUIT;  SDL_PushEvent(&q); }       // the normal close path (asks about unsaved changes)
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            ImDrawList* cdl = ImGui::GetWindowDrawList();
            if (hov) cdl->AddRectFilled(a, b, TC(TITLE_CLOSE));
            const ImVec2 c(std::floor((a.x + b.x) * 0.5f), std::floor((a.y + b.y) * 0.5f));
            const float r = std::floor(full_w * 0.26f);
            const ImU32 xc = hov ? TC(TITLE_ICON_HOVER) : TC(TITLE_ICON);
            cdl->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r + 1.0f, c.y + r + 1.0f), xc, 1.0f);
            cdl->AddLine(ImVec2(c.x - r, c.y + r), ImVec2(c.x + r + 1.0f, c.y - r - 1.0f), xc, 1.0f);
            ImGui::SetItemTooltip("Close");
        }

        ImGui::Separator();
        }

        // SoundFont dropdown
        const std::string current = s.font_index >= 0 ? s.fonts[s.font_index].filename().string() : "(custom)";

        // ---- Master area: SoundFont, master volume, mute and meter in their own tinted box, apart from the channel controls ----
        ImGui::PushStyleColor(ImGuiCol_ChildBg, TC(MASTER_BOX));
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
                std::string label = s.fonts[i].filename().string();
                int same = 0;                                                  // the same file name in more than one folder: show the folder too
                for (const auto& o : s.fonts) if (o.filename() == s.fonts[i].filename()) ++same;
                if (same > 1) label += "   (" + s.fonts[i].parent_path().filename().string() + ")";
                ImGui::PushID(i);                                              // the id is the index, not the name: two fonts with one name must not share an id
                if (ImGui::Selectable(label.c_str(), selected))
                    s.request_soundfont(i);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", s.fonts[i].string().c_str());
                ImGui::PopID();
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
            mdl->AddRectFilled(a, ImVec2(a.x + vol_w, a.y + h), ImGui::GetColorU32(ImGuiCol_FrameBg));
            mdl->PushClipRect(ImVec2(a.x + 1.0f, a.y + 1.0f), ImVec2(a.x + vol_w - 1.0f, a.y + h - 1.0f), true);
            const float x70 = a.x + vol_w * 0.7f, x90 = a.x + vol_w * 0.9f;
            const float ymid = std::floor(a.y + h * 0.5f);                    // two bars: left on top, right below, like a stereo level meter
            static float ph[2] = {}, pa[2] = {};                              // per bar: the held peak, and how long it has been held
            const float pdt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
            for (int side = 0; side < 2; ++side) {
                const float y0 = side == 0 ? a.y + 1.0f : ymid + 1.0f, y1 = side == 0 ? ymid : a.y + h - 1.0f;
                const float xe = a.x + vol_w * meter_pos(side == 0 ? ml : mr);
                mdl->AddRectFilled(ImVec2(a.x, y0), ImVec2(std::min(xe, x70), y1), TC(MASTER_OK));
                if (xe > x70) mdl->AddRectFilled(ImVec2(x70, y0), ImVec2(std::min(xe, x90), y1), TC(MASTER_WARN));
                if (xe > x90) mdl->AddRectFilled(ImVec2(x90, y0), ImVec2(xe, y1), TC(MASTER_HOT));
                const float lv = meter_pos(side == 0 ? ml : mr);              // the peak line: holds 1.2 s, then falls like the level bars
                pa[side] += pdt;
                if (lv >= ph[side]) { ph[side] = lv;  pa[side] = 0.0f; }
                else if (pa[side] > 1.2f) ph[side] = std::max(lv, ph[side] - 0.35f * pdt);
                if (ph[side] < 0.01f) ph[side] = 0.0f;
                if (ph[side] > 0.0f) {
                    g_peak_holds_busy = true;
                    const float px = std::min(a.x + vol_w * ph[side], a.x + vol_w - 2.0f);
                    mdl->AddRectFilled(ImVec2(px - 1.0f, y0), ImVec2(px + 0.5f, y1), ph[side] > 0.9f ? TC(METER_HOLD_HOT) : ph[side] > 0.7f ? TC(METER_HOLD_WARN) : TC(METER_HOLD_OK));
                }
            }
            mdl->PopClipRect();
            for (int db : { -40, -20, -10, -6 }) {
                const float x = std::floor(a.x + vol_w * (db + 60) / 60.0f);
                mdl->AddLine(ImVec2(x, a.y + 1.0f), ImVec2(x, a.y + h - 1.0f), TC(MASTER_TICK));
            }
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, TC(MASTER_FRAME_HOVER));
            ImGui::PushStyleColor(ImGuiCol_FrameBgActive, TC(MASTER_FRAME_DOWN));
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
            ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), lim > 0.0f ? TC(LIMIT_ON) : TC(METER_HOT), 0.0f, 0, 1.5f);
        if (s.muted) ImGui::PopStyleVar();

        // ---- Mute ----
        ImGui::SameLine();
        const bool was_muted = s.muted;                           // capture BEFORE the click can change it
        // While muted the button glows and slowly pulses, so a silent program is hard to miss.
        auto mute_tone = [](ImU32 c, float kr, float kgb, float add = 0.0f) {      // the theme colour, warmer or brighter
            const ImVec4 v = ImGui::ColorConvertU32ToFloat4(c);
            return ImVec4(std::min(1.0f, v.x * kr), std::min(1.0f, v.y * kgb + add), std::min(1.0f, v.z * kgb + add), 1.0f);
        };
        const float pulse = was_muted ? 0.5f + 0.5f * std::sin((float)ImGui::GetTime() * 5.0f) : 0.0f;
        if (was_muted && !mute_icon) {
            { ImVec4 mb = ImGui::ColorConvertU32ToFloat4(TC(MUTE_ON));  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(mb.x + 0.18f * pulse, mb.y + 0.08f * pulse, mb.z + 0.08f * pulse, 1.0f)); }
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, mute_tone(TC(MUTE_ON), 1.35f, 2.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive,  mute_tone(TC(MUTE_ON), 1.5f, 2.4f));
        }
        if (mute_icon ? IconButton("mute", was_muted ? IC_MUTE : IC_UNMUTE, "Master Mute", was_muted,
                                   ImGui::GetColorU32(mute_tone(TC(MUTE_ICON), 1.0f, 1.0f, 0.2f * pulse)))
                      : ImGui::Button(was_muted ? "Master Unmute###mute" : "Master Mute###mute", ImVec2(mute_w, 0)))
            s.toggle_mute();
        if (mute_icon && ImGui::IsItemHovered()) ImGui::SetTooltip(was_muted ? "Master Unmute: the whole program is silent" : "Master Mute: silence everything");
        if (was_muted && !mute_icon) ImGui::PopStyleColor(3);
        if (was_muted && !mute_icon) {
            const ImVec2 bmin = ImGui::GetItemRectMin(), bmax = ImGui::GetItemRectMax();    // soft halo around the button
            ImDrawList* gdl = ImGui::GetWindowDrawList();
            for (int i = 1; i <= 4; ++i)
                gdl->AddRect(ImVec2(bmin.x - i, bmin.y - i), ImVec2(bmax.x + i, bmax.y + i),
                             TCA(CLIP_GLOW, (int)((0.55f + 0.35f * pulse) * 130.0f / (float)(i * i) * 2.0f)), 0.0f, 0, 1.5f);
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
            const ImVec4 pc = ImGui::ColorConvertU32ToFloat4(running ? TC(PLAY_PAUSE) : TC(PLAY_GO));   // green to start, amber to pause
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
            const ImVec4 sc = ImGui::ColorConvertU32ToFloat4(can_stop ? TC(STOP_ON) : TC(STOP_OFF));
            if (PillButton("stop", IC_STOP, "Stop", sc, 2)) s.stop_button();
        } else if (ImGui::Button("Stop###stop", ImVec2(btn_w, 0))) s.stop_button();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Stop: back to the start position");

        ImGui::SameLine(0.0f, pills && rec_pill ? 2.0f : -1.0f);          // the two halves of the pill sit side by side
        if (rec_pill) {
            const ImVec4 rc = ImGui::ColorConvertU32ToFloat4(rec ? TC(REC_ON) : TC(REC_OFF));
            if (PillButton("rec", rec ? IC_REC_STOP : IC_REC, rec ? "Stop" : "Rec", rc, 1)) { if (rec) s.stop_transport(); else s.start_recording(); }
        } else {
            if (rec) ImGui::PushStyleColor(ImGuiCol_Button, TC(REC_ON));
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
        static bool read_bars = true;                                  // the readout shows one of the two, a click switches (bar.beat.tick first)
        if (read_bars) std::snprintf(pos, sizeof pos, "%d.%d.%03d", (int)cur_pos.bar + 1, cur_pos.beat + 1, (int)cur_pos.sub);
        else           std::snprintf(pos, sizeof pos, "%d:%06.3f", (int)(secs / 60.0), std::fmod(secs, 60.0));
        bool hov_pos = false;
        ImFont* big = ui_font_big();                                   // the readout is as tall as the pill
        if (big) ImGui::PushFont(big);
        const bool  show_seek = g_prefs.show_seeker;
        const float seek_h = show_seek ? (g_prefs.seeker_size == 0 ? 8.0f : g_prefs.seeker_size == 2 ? 14.0f : 11.0f) * ImGui::GetIO().FontGlobalScale : 0.0f;   // the seeker sits under the readout, flush with the pill's bottom
        ImGui::SetCursorPosY(row_y + std::max(0.0f, (ph - seek_h - ImGui::GetTextLineHeight()) * 0.4f));
        // Constant width (the wider of the two templates), so neither the tempo box nor the seeker moves when the text gets longer or shorter
        const float pos_w = std::max(ImGui::CalcTextSize("00:00.000").x, ImGui::CalcTextSize("0000.00.000").x) + gs.ItemSpacing.x;
        {
            const ImVec2 tp = ImGui::GetCursorScreenPos();
            ImGui::PushClipRect(tp, ImVec2(tp.x + pos_w - gs.ItemSpacing.x, tp.y + ImGui::GetTextLineHeight() + 2.0f), true);
            ImGui::TextUnformatted(pos);
            ImGui::PopClipRect();
            if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            hov_pos = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked()) read_bars = !read_bars;
        }
        if (big) ImGui::PopFont();
        if (hov_pos) ImGui::SetTooltip("Click: %s", read_bars ? "show the time" : "show bar.beat.tick");   // after PopFont: a tooltip in the big font was too large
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

        {   // tempo helper: "Use <bpm>" on top, "Tap" below. Tapping (the button, F8 or a MIDI control) and playing by hand only SUGGEST a tempo; nothing changes
            // until "Use" is clicked. The tapped tempo is the one shown while it is fresh, else the one the notes you played add up to.
            static std::vector<double> taps;
            static double tap_bpm = 0.0, tap_when = 0.0;                                                // the tapped tempo (real time) and when the last tap came
            auto tap_at = [&](double t) {
                if (!taps.empty() && t - taps.back() > 2.0) taps.clear();                               // a pause starts a new count
                taps.push_back(t);
                const size_t window = running ? 4 : 8;                                                  // playing: the last 4 taps, so the tempo follows you faster
                while (taps.size() > window) taps.erase(taps.begin());
                if (taps.size() >= 2) {
                    const double b = 60.0 * (taps.size() - 1) / (taps.back() - taps.front());
                    tap_bpm = std::clamp(std::round(b * 10.0) / 10.0, (double)BPM_MIN, (double)BPM_MAX);
                    tap_when = tempo_detect::now_s();
                }
            };
            for (double tt : tap_take()) if (!s.recording) tap_at(tt);                                  // F8 and MIDI taps (dropped while recording)
            if (tap_bpm > 0.0 && tempo_detect::now_s() - tap_when > 20.0) tap_bpm = 0.0;                // an old tap is forgotten
            const double live = tempo_detect::estimate();                                               // what the notes you play by hand add up to
            const double cur = running ? tempo_at(frames_to_ticks(g_song_pos.load())) * audio_play_speed() : g_tempo[0].bpm;   // what you hear (real time)
            const bool from_tap = tap_bpm > 0.0;
            const double cand = from_tap ? tap_bpm : live;
            const bool can_use = cand > 0.0 && !s.recording && std::fabs(cand - cur) >= (from_tap ? 0.05 : 0.5);

            const float bw = ImGui::CalcTextSize("Use 000.0").x + gs.FramePadding.x * 2;
            const float bh = ImGui::GetFontSize() + 2.0f;
            const float gh = bh * 2 + 2.0f;
            ImGui::SameLine();
            ImGui::SetCursorPosY(row_y + std::max(0.0f, (ph - gh) * 0.5f) - 3.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(gs.FramePadding.x, 0.8f));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gs.ItemSpacing.x, 2.0f));
            ImGui::BeginGroup();
            char lb[32];
            if (cand > 0.0) std::snprintf(lb, sizeof lb, from_tap ? "Use %.1f##use" : "Use %.0f##use", cand);
            else std::snprintf(lb, sizeof lb, "Use  -##use");
            ImGui::BeginDisabled(!can_use);
            if (ImGui::Button(lb, ImVec2(bw, bh))) {
                s.push_tempo_undo();                                                                    // one undo step
                if (running) s.set_tempo_live(cand / audio_play_speed()); else s.set_bpm(cand);
                taps.clear();  tap_bpm = 0.0;
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                if (cand <= 0.0)
                    ImGui::SetTooltip("Use the suggested tempo. Nothing to suggest yet: tap the rhythm with the Tap button (or F8), or play a few notes by hand in a steady pulse.");
                else
                    ImGui::SetTooltip("Suggested tempo: %.1f BPM (%s). The song is at %.1f.\n%s Nothing changes until you click.", cand,
                                      from_tap ? "from your taps" : "from the notes you played by hand", cur,
                                      s.recording ? "Recording: stop first. Then it sets the starting tempo."
                                                  : !can_use ? "It is the same as the song's tempo."
                                                  : running ? "Click for a tempo change from the next beat on (one undo step)."
                                                            : "Click to use it as the starting tempo (one undo step).");
            }
            ImGui::BeginDisabled(s.recording);
            if (ImGui::Button("Tap", ImVec2(bw, bh))) tap_at(tap_clock());
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Tap tempo: click in the rhythm you want. From the second tap the average of your last taps (8 stopped, 4 playing) is shown on the Use button above.\n"
                                  "The tempo only changes when you click Use. A pause of 2 seconds starts a new count.\n"
                                  "The F8 key taps too, and so can a MIDI control (Settings > MIDI > Controls, Tap tempo > Learn). Locked while recording.");
            ImGui::EndGroup();
            ImGui::PopStyleVar(2);
        }

        if (g_tempo.size() > 1) {                                      // the song changes tempo: show the one at the playhead (the box is the start)
            ImGui::SameLine();  ImGui::SetCursorPosY(row_cy);
            ImGui::AlignTextToFramePadding();
            // What must still fit after this: the speed box and the icon group at its smallest (60%). In a small window the word "now", then the whole number, make room for it.
            const float h1n = ImGui::GetFrameHeight(), icn = h1n * 1.25f, isn = std::min((float)ICON_LOGICAL_PX, h1n - 2.0f);
            const float group_min = (5.0f * icn + (gs.FramePadding.x * 2.0f + isn) + 6.0f * std::floor(gs.ItemSpacing.x * 0.5f)) * 0.5f + ImGui::CalcTextSize("4/4").x + 4.0f + 36.0f;
            const float speed_w = ImGui::CalcTextSize("000%").x + gs.FramePadding.x * 2 + h1n + 4.0f;
            const float left = ImGui::GetContentRegionAvail().x;   // room from here to the window's right edge
            const float after = speed_w + group_min + gs.ItemSpacing.x * 8.0f;
            const float num_w = ImGui::CalcTextSize("000.0").x, now_w = ImGui::CalcTextSize("now").x + gs.ItemSpacing.x;
            const bool show_num = left - after >= num_w + gs.ItemSpacing.x, show_word = left - after >= num_w + now_w + gs.ItemSpacing.x;
            if (show_word) { ImGui::TextDisabled("now");  ImGui::SameLine();  ImGui::SetCursorPosY(row_cy); }
            if (show_num) {
                ImGui::Text("%.1f", tempo_at(frames_to_ticks(g_song_pos.load())));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Tempo at the playhead (BPM). The box on the left is the starting tempo.");
            }                                           // (no room: nothing is drawn; the tempo at the playhead is in Control > Tempo)
        }

        {   // practice speed: slower / faster playback; the tempo in the file stays, nothing is exported or saved with it
            static const double SPEEDS[] = { 0.25, 0.5, 0.75, 0.9, 1.0, 1.25, 1.5, 2.0 };
            const double cur = audio_play_speed();
            char lab[16];  std::snprintf(lab, sizeof lab, "%d%%", (int)std::lround(cur * 100.0));
            ImGui::SameLine();  ImGui::SetCursorPosY(row_cy);
            ImGui::SetNextItemWidth(ImGui::CalcTextSize("000%").x + gs.FramePadding.x * 2 + ImGui::GetFrameHeight() + 4.0f);
            ImGui::BeginDisabled(rec);
            if (cur != 1.0) ImGui::PushStyleColor(ImGuiCol_Text, TC(ON_ORANGE));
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

        // Metronome ... Mark loop is one group at the end of the row. When it does not fit the window, its icon buttons and gaps shrink (down to 50%).
        float grp_k = 1.0f;
        {
            const bool all_icons = icon_available(IC_METRONOME) && icon_available(IC_ARM1) && icon_available(IC_ARM2) && icon_available(IC_TIME_SIG)
                                   && icon_available(IC_LOOP) && icon_available(IC_MARK_START) && icon_available(IC_MARK_END) && icon_available(IC_CLEAR_LOOP);
            if (all_icons) {
                const float h1 = ImGui::GetFrameHeight(), ic_w = h1 * 1.25f, is1 = std::min((float)ICON_LOGICAL_PX, h1 - 2.0f), sp1 = std::floor(gs.ItemSpacing.x * 0.5f);
                const tsig::Point& hs = g_tsmap.sig_at(running ? frames_to_ticks(g_song_pos.load()) : s.play_from);
                char tsb[16];  std::snprintf(tsb, sizeof tsb, "%d/%d", hs.num, hs.den);
                const float ts_txt = ImGui::CalcTextSize(tsb).x + 4.0f;                       // the part of the time signature button that does not shrink
                const float w_scal = 5.0f * ic_w + (gs.FramePadding.x * 2.0f + is1) + 6.0f * sp1;   // 5 icon buttons, the time signature button's padding and icon, 6 gaps
                const float avail = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x - ImGui::GetItemRectMax().x;
                grp_k = std::clamp((avail - ts_txt - 36.0f) / w_scal, 0.5f, 1.0f);   // (36 px: the Mark loop button and the gaps are a little wider than counted)
            }
        }
        g_icon_btn_scale = grp_k;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(std::floor(gs.ItemSpacing.x * 0.5f * grp_k), gs.ItemSpacing.y));   // closer together, so the row fits a small window
        ImGui::SameLine();  ImGui::SetCursorPosY(row_cy);
        bool met = g_metronome.load();
        if (icon_available(IC_METRONOME)) {
            if (IconButton("metronome", IC_METRONOME, "Metronome", met, TC(ON_ORANGE))) g_metronome = !met;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Metronome: %s", met ? "on (click to turn off)" : "off (click to turn on)");
        } else if (CheckBox("Metronome", &met)) g_metronome = met;

        // R1 / R2: arm the audio channels (Rec 1 / Rec 2) so the next Rec records them together with the MIDI; right-click shows the inputs
        ImGui::SameLine();  ImGui::SetCursorPosY(row_cy);
        {
            ImGui::BeginDisabled(arec::recording());
            bool pop_open = false;
            for (int a = 0; a < arec::CHANNELS; ++a) {
                if (a) ImGui::SameLine();
                ImGui::SetCursorPosY(row_cy);
                const bool armed = arec::g_chan[a].armed;
                char id[16], fb[8];
                std::snprintf(id, sizeof id, "arm%d", a + 1);  std::snprintf(fb, sizeof fb, "R%d", a + 1);
                if (IconButton(id, a == 0 ? IC_ARM1 : IC_ARM2, fb, armed, TC(REC_ON))) {
                    std::string e;
                    if (!arec::arm(a, !armed, e)) ui_toast(e, true);
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(armed ? "Audio channel Rec %d armed: Rec records its input together with the MIDI (not while the loop is on).\nClick to disarm, right-click to see the inputs."
                                            : "Arm audio channel Rec %d: then Rec records its input together with the MIDI.\nClick to arm, right-click to see the inputs.", a + 1);
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !arec::recording()) pop_open = true;
            }
            ImGui::EndDisabled();
            if (pop_open) ImGui::OpenPopup("##armpop");
            if (ImGui::BeginPopup("##armpop")) {
                if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
                ImGui::TextDisabled("Audio channels");
                for (int a = 0; a < arec::CHANNELS; ++a) {
                    arec::Chan& c = arec::g_chan[a];
                    bool on = c.armed;
                    const std::string in = arec::input_name(a);
                    const std::string lab = "Rec " + std::to_string(a + 1) + "   " + (in.empty() ? "default input" : in) + "##arm" + std::to_string(a);
                    if (CheckBox(lab.c_str(), &on)) {
                        std::string e;
                        if (!arec::arm(a, on, e)) ui_toast(e, true);
                    }
                }
                ImGui::TextDisabled("The inputs are set on the Mixer tab.");
                ImGui::EndPopup();
            }
        }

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
            if (lp_icon ? IconButton("loop", IC_LOOP, "Loop", lp, TC(ON_GREEN)) : CheckBox("Loop", &lp)) s.set_loop_on(lp_icon ? !lp : lp);
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##looppop");
            if (ImGui::BeginPopup("##looppop")) {
                bool fl = s.loop_follow;
                if (CheckBox("The loop end follows the song end", &fl)) s.set_loop_follow(fl);
                ImGui::TextDisabled("Notes, controller changes and audio takes count. Marking the end by hand\n(right-drag on the ruler) turns this off.");
                ImGui::EndPopup();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Loop: repeat the marked region while playing or recording.\n"
                                  "Mark it with a right-drag on the ruler (Piano Roll or Control tab), or tick this to take the start position's bar up to the end of the song (notes and audio takes; 4 bars if the song is shorter).\n"
                                  "Right-click this button: make the end follow the song end. Right-click the ruler to clear it. Recording across the end adds a take every pass; notes from earlier passes are heard from the next pass.");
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
            if (mk_icon ? IconButton("markloop", MARK_ICONS[state], LABELS[state], state == 1, TC(ON_ORANGE)) : ImGui::Button(LABELS[state], ImVec2(mw, 0))) {
                const bool same_beat = state == 1 && g_tsmap.snap_round(frames_to_ticks(g_song_pos.load()), ruler_snap_ticks()) == s.loop_mark_start;
                s.mark_loop();
                if (same_beat) ui_toast("Move the playhead to the end of the loop first");
            }
            if (state == 1 && !mk_icon) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) {
                if (state == 0)      ImGui::SetTooltip("Mark loop: press at the start of the loop (while playing or stopped): the start is the nearest snap step of the playhead (Ruler snap, Channels tab).\nPress again at the end: the loop is marked and starts. Also a performance pad action.");
                else if (state == 1) ImGui::SetTooltip("Mark end. Loop start: %s. Press at the end of the loop to mark it and start looping.", pos_name(s.loop_mark_start).c_str());
                else                 ImGui::SetTooltip("Clear loop: remove the marked loop region.");
            }
        }

        ImGui::PopStyleVar();
        g_icon_btn_scale = 1.0f;

        // ---- Seeker: the song position under the readout; click or drag to jump (while playing it jumps, stopped it sets the start position) ----
        if (show_seek) {
            static int64_t song_end = 0;  static int song_end_age = 1000000;
            if (++song_end_age > 30) {                                 // the song's length: the last note, controller change or audio take, refreshed twice a second
                song_end_age = 0;
                song_end = s.song_end_tick();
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
                if (g_prefs.seeker_snap) {                             // Settings > Seeker snaps to: the nearest beat or bar, or the Ruler snap
                    tk = g_prefs.seeker_snap == 2 ? g_tsmap.snap_bar(tk) : g_prefs.seeker_snap == 3 ? g_tsmap.snap_round(tk, ruler_snap_ticks()) : g_tsmap.snap_beat(tk);
                }
                if (tk != s.play_from || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { s.seek(tk);  g_follow_paused = false; }
            }
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float th = g_prefs.seeker_size == 0 ? 3.0f : g_prefs.seeker_size == 2 ? 7.0f : 4.0f, ty = p0.y + (sh - th) * 0.5f;
            const float rr = th * 0.5f, a = rec ? 0.45f : 1.0f;
            dl->AddRectFilled(ImVec2(p0.x, ty), ImVec2(p0.x + w, ty + th), TCA(SEEKER_BG, (int)(255 * a)));
            if (s.has_loop()) {
                const float lx0 = p0.x + w * (float)std::min<double>(1.0, (double)s.loop_start / total), lx1 = p0.x + w * (float)std::min<double>(1.0, (double)s.loop_end / total);
                dl->AddRectFilled(ImVec2(lx0, ty), ImVec2(std::max(lx1, lx0 + 1.0f), ty + th), TCA(SEEKER_LOOP, s.loop_on ? 150 : 70));
            }
            const float px = p0.x + w * (float)std::min<double>(1.0, (double)cur / total);
            dl->AddRectFilled(ImVec2(p0.x, ty), ImVec2(std::max(px, p0.x + 1.0f), ty + th), running ? TC(SEEKER_PLAY) : paused ? TC(SEEKER_PAUSE) : TCA(SEEKER_IDLE, (int)(255 * a)));
            dl->AddCircleFilled(ImVec2(px, ty + th * 0.5f), (hov || act ? 1.0f : 0.0f) + std::max(th * 0.5f + 1.5f, 3.5f), TCA(SEEKER_KNOB, (int)(255 * a)));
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
        // a tab: its icon (Settings > Interface > Tabs: names, icons with the name in the tooltip, or both). The ID is the name, so the choice never changes which tab is open.
        auto tab_item = [&](const char* name, Icon ic, ImGuiTabItemFlags fl) -> bool {
            static std::string active_tab;                              // style 3: the tab that was open last frame carries its name, the others are icons only
            int st = icon_available(ic) ? g_prefs.tab_style : 0;
            if (st == 3) st = active_tab == name || active_tab.empty() ? 2 : 1;
            const float isz = std::floor(ImGui::GetFontSize() * 1.2f);
            std::string lab;
            if (st != 0) {
                lab.assign((size_t)std::max(1, (int)std::ceil((isz + (st == 2 ? 5.0f : 0.0f)) / std::max(1.0f, ImGui::CalcTextSize(" ").x))), ' ');
                if (st == 2) lab += name;
            } else lab = name;
            lab += "###";  lab += name;
            const bool open = ImGui::BeginTabItem(lab.c_str(), nullptr, fl);
            if (st != 0 && ImGui::IsItemVisible()) {
                const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                const bool hov = ImGui::IsItemHovered();
                const ImVec2 c(st == 1 ? std::floor((a.x + b.x) * 0.5f) : std::floor(a.x + ImGui::GetStyle().FramePadding.x + isz * 0.5f), std::floor((a.y + b.y) * 0.5f));
                ImVec2 uv0, uv1;  icon_uv(ic, uv0, uv1);
                ImGui::GetWindowDrawList()->AddImage(g_icon_tex, ImVec2(c.x - isz * 0.5f, c.y - isz * 0.5f), ImVec2(c.x + isz * 0.5f, c.y + isz * 0.5f), uv0, uv1,
                                                     ImGui::GetColorU32(ImGuiCol_Text, open || hov ? 1.0f : 0.72f));
            }
            if (open && g_prefs.tab_style == 3) active_tab = name;
            if (st == 1 && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", name);
            return open;
        };
        if (ImGui::BeginTabBar("##tabs")) {
            if (tab_item("Channels", IC_TAB_CHANNELS, start_flag(0))) { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_channel_list(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (tab_item("Mixer", IC_TAB_MIXER, start_flag(1)))    { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_mixer_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (tab_item("Effects", IC_TAB_EFFECTS, (g_goto_effects ? ImGuiTabItemFlags_SetSelected : 0) | start_flag(2)))  { g_goto_effects = false; if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_effects_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (tab_item("Equalizer", IC_TAB_EQ, (g_goto_eq ? ImGuiTabItemFlags_SetSelected : 0) | start_flag(12)))  { g_goto_eq = false; if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_eq_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (tab_item("Rack", IC_TAB_RACK, start_flag(3)))     { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_rack_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (tab_item("Piano Roll", IC_TAB_PIANOROLL, start_flag(4))) { draw_piano_roll(s); ImGui::EndTabItem(); }
            if (tab_item("Control", IC_TAB_CONTROL, start_flag(5)))  { draw_control_tab(s); ImGui::EndTabItem(); }
            if (tab_item("Audio", IC_TAB_AUDIO, start_flag(10)))   { draw_audio_tab(s); ImGui::EndTabItem(); }
            if (tab_item("Sampler", IC_TAB_SAMPLER, start_flag(11)))  { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_sampler_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (tab_item("Notes", IC_TAB_NOTES, start_flag(6)))    { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_notes_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (tab_item("Pads", IC_TAB_PADS, start_flag(7)))     { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_pads_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (tab_item("Project", IC_TAB_PROJECT, start_flag(8)))  { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_project_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (tab_item("Settings", IC_TAB_SETTINGS, start_flag(9))) { if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_settings_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
            if (g_prefs.visual_tab && tab_item("Visual", IC_TAB_VISUAL, g_goto_visual ? ImGuiTabItemFlags_SetSelected : 0)) { g_goto_visual = false; if (begin_fixed_child("##body", ImVec2(0, 0))) { draw_visual_tab(s); } ImGui::EndChild(); ImGui::EndTabItem(); }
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
        keys_clicked = IconButton("keystoggle", IC_KEYBOARD, "Keys", s.keys_enabled, TC(ON_LIME));
        if (keys_clicked) s.keys_enabled = !s.keys_enabled;
    } else keys_clicked = Toggle("##keystoggle", &s.keys_enabled, "Keys on", "Keys off", TC(ON_LIME));
    if (keys_clicked && !s.keys_enabled) s.release_keyboard_notes();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Computer-keyboard piano keys (A W S E D F ...).\nTab or click: turn them on / off. The on-screen piano always works.");

    // ---- mouse piano: click height sets the velocity ----
    ImGui::SameLine(0.0f, 16.0f);
    if (icon_available(IC_VELOCITY)) { if (IconButton("byheight", IC_VELOCITY, "By height", s.strike_velocity, TC(ON_ORANGE))) s.strike_velocity = !s.strike_velocity; }
    else Toggle("##byheight", &s.strike_velocity, "By height", nullptr, TC(ON_ORANGE));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Mouse only: click lower on a piano key to play harder.\nThe velocity knob sets the maximum.");

    // ---- Numpad pads on / off (the same switch as in the Pads tab) ----
    ImGui::SameLine(0.0f, 16.0f);
    if (icon_available(IC_NUMPAD)) { if (IconButton("numpadbar", IC_NUMPAD, "Numpad", s.pads.enabled, TC(ON_BLUE))) s.pads.enabled = !s.pads.enabled; }
    else Toggle("##numpadbar", &s.pads.enabled, "Numpad on", "Numpad off", TC(ON_BLUE));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Numpad pads on / off (the same switch as in the Pads tab).\nNumpad 1-9 play the pads of the current bank, Numpad 0 switches the bank.\nTurn off to leave the Numpad free.");

    // ---- Hide Piano ----
    const bool tog_icon = icon_available(IC_PIANO);
    const float tog_w = tog_icon ? icon_btn_w(IC_PIANO, "") : std::max(ImGui::CalcTextSize("Hide piano").x, ImGui::CalcTextSize("Show piano").x) + pad;
    // ---- channel and instrument (click "Ch 4" for the channel list, the name for the instrument list), right-anchored left of the piano toggle ----
    const std::string foot_ch_s = s.cur().name.empty() ? "Ch " + std::to_string(s.channel + 1) : "Ch " + std::to_string(s.channel + 1) + " " + s.cur().name;
    const std::string foot_nm_full = inst_label(s, s.channel, true);
    const float foot_ch_w = std::min(ImGui::CalcTextSize(foot_ch_s.c_str()).x + 10.0f, 130.0f);
    const float foot_nm_w = std::min(ImGui::CalcTextSize(foot_nm_full.c_str()).x, 150.0f) + 22.0f;
    const std::string foot_ch_str = fit_text(foot_ch_s, foot_ch_w - 8.0f), foot_nm_str = fit_text(foot_nm_full, foot_nm_w - 22.0f);       // too long: cut with "..."
    const char* foot_ch = foot_ch_str.c_str();
    const char* foot_nm = foot_nm_str.c_str();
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
        fdl->AddText(ImVec2(q0.x + 2.0f, q0.y + (fh_ - lh_) * 0.5f), h1 ? TC(FOOT_HOVER) : TC(FOOT_TEXT), foot_ch);
        fdl->PopClipRect();
        if (ImGui::BeginPopup("##chp")) {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
            for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
                const int p = s.ch[c].preset;
                const std::string item = ch_item(s, c, inst_label(s, c));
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
        fdl->AddText(ImVec2(q1.x + 2.0f, q1.y + (fh_ - lh_) * 0.5f), h2 ? TC(FOOT_HOVER) : TC(FOOT_TEXT), foot_nm);
        fdl->PopClipRect();
        const float ax = q1.x + foot_nm_w - 8.0f, ay = q1.y + fh_ * 0.5f;
        draw_arrow(fdl, ARROW_DOWN, ImVec2(ax, ay), 10.0f, h2 ? TC(FOOT_HOVER) : TC(FOOT_ARROW));
        instrument_popup(s, s.channel);
        ImGui::PopID();
    }
    ImGui::SameLine(0.0f, 8.0f);
    if (tog_icon ? IconButton("pianotoggle", IC_PIANO, "", s.show_piano, TC(ON_BLUE)) : ImGui::Button(s.show_piano ? "Hide piano###pianotoggle" : "Show piano###pianotoggle", ImVec2(tog_w, 0))) {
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
    if (ImGui::IsItemHovered()) {
        const float pk = g_dsp_peak.load() * 100.0f, cpu = g_dsp_cpu_peak.load() * 100.0f, wait = g_dsp_wait_peak.load() * 100.0f;
        ImGui::SetTooltip("DSP: the time the audio block took, as a share of the time it lasts.\nPeak (the slowest recent block): %.0f%%\n   real work of the audio thread (CPU time): %.0f%%\n   waiting for the program's own lock: %.0f%%\n   the rest (%.0f%%): the system did not run the audio thread (another program, a CPU speed change, a slow sound server).\nA peak that is mostly \"the rest\" is not the program's work: try the Keep CPU awake setting and a bigger audio buffer.",
                          pk, cpu, wait, std::max(0.0f, pk - cpu - wait));
    }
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
    draw_about(s);                                         // a small window over the help window; draws only while it is on
    if (!g_drop_path.empty() && g_pads_frame != ImGui::GetFrameCount()) {              // a file was dropped, but the Pads tab is not showing
        g_drop_path.clear();
        ui_toast("Open the Pads tab, then drop the file onto a pad", true);
    }
    status_to_toast(s);                                    // a new status message appears as a notification (the footer only shows hints)
    draw_toast();
    draw_loading_box(s);
}

