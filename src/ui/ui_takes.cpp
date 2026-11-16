#include "ui_internal.h"
#include "audiorec.h"

// The Audio tab: the takes of Rec 1 and Rec 2 as waveforms on the song's time line (the same ruler, zoom and scroll as the Piano Roll and Control tabs:
// click to select a take, drag to move it, right-click for split / trim / move / delete), and under the graph the list of the takes (like the Tempo
// points under the Tempo lane): pick one, move it (its start in milliseconds, or "Here" = the start position), rename its .wav, or take it out of the
// project (the .wav stays in the samples folder). Undo / redo (the buttons, Ctrl+Z / Ctrl+Y here) cover every change of the list, also a drag in the
// graph or in the Piano Roll's Audio lane.

int g_take_ch = -1, g_take_idx = -1;

static void fmt_len(char* buf, size_t n, int64_t frames) {
    const double secs = (double)frames / std::max(1, g_sample_rate);
    std::snprintf(buf, n, "%d:%06.3f", (int)(secs / 60.0), std::fmod(secs, 60.0));
}

void take_cut_menu(int ch, int idx, int64_t at, const char* where, const char* start_pos_label) {
    if (ch < 0 || ch >= arec::CHANNELS || idx < 0 || idx >= (int)arec::g_chan[ch].takes.size()) return;
    const arec::Take t = arec::g_chan[ch].takes[idx];
    char tb[40];  fmt_time(tb, sizeof tb, frames_to_ticks(at));
    ImGui::TextDisabled("Rec %d: %s", ch + 1, t.file.c_str());
    ImGui::Separator();
    auto act = [&](const std::string& m, int sel) {
        if (!m.empty()) ui_toast(m, true);
        else if (sel >= 0) { g_take_ch = ch;  g_take_idx = sel; }
    };
    char lab[96];
    ImGui::BeginDisabled(!t.data);
    std::snprintf(lab, sizeof lab, "Split %s  (%s)", where, tb);
    if (ImGui::MenuItem(lab)) { int sel = -1;  act(arec::split_take(ch, idx, at, &sel), sel); }
    std::snprintf(lab, sizeof lab, "Trim the start to %s", where);
    if (ImGui::MenuItem(lab)) { int sel = -1;  act(arec::trim_take(ch, idx, at, t.start + t.frames, &sel), sel); }
    std::snprintf(lab, sizeof lab, "Trim the end to %s", where);
    if (ImGui::MenuItem(lab)) { int sel = -1;  act(arec::trim_take(ch, idx, t.start, at, &sel), sel); }
    ImGui::BeginDisabled(t.offset == 0 && t.length == 0);
    if (ImGui::MenuItem("Reset the trim (play the whole file)")) { int sel = -1;  act(arec::reset_trim(ch, idx, &sel), sel); }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::Separator();
    {
        const int to = 1 - ch;
        std::snprintf(lab, sizeof lab, "Move to Rec %d (same time)", to + 1);
        if (ImGui::MenuItem(lab)) {
            int sel = -1;  const std::string m = arec::move_take_to(ch, idx, to, &sel);
            if (!m.empty()) ui_toast(m, true);
            else if (sel >= 0) { g_take_ch = to;  g_take_idx = sel; }
        }
    }
    if (ImGui::MenuItem("Move to the song start")) { arec::undo_mark();  const int ni = arec::move_take(ch, idx, 0);  g_take_ch = ch;  g_take_idx = ni; }
    if (start_pos_label && ImGui::MenuItem(start_pos_label)) { arec::undo_mark();  const int ni = arec::move_take(ch, idx, at); g_take_ch = ch;  g_take_idx = ni; }
    if (ImGui::MenuItem("Delete the take")) {
        const int ni = arec::remove_take(ch, idx);
        if (g_take_ch == ch) g_take_idx = ni;
        ui_toast("Take removed from the project (the .wav is still in the samples folder)", false);
    }
}

// The list of the takes, in a bordered box of height h (under the graph).
static void draw_takes_panel(Synth& s, float h) {
    const bool busy = arec::recording();
    if (!begin_fixed_child("##takepanel", ImVec2(0, h), ImGuiChildFlags_Borders)) { ImGui::EndChild(); return; }
    const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
    if (const int miss = arec::missing_count(); miss > 0) {
        ImGui::TextColored(ImVec4(0.9f, 0.35f, 0.3f, 1.0f), "%d take%s without %s sound file.", miss, miss == 1 ? "" : "s", miss == 1 ? "its" : "their");
        ImGui::SameLine();
        ImGui::BeginDisabled(arec::loading());
        if (ImGui::SmallButton("Look again")) { const int n = arec::reload_missing();  if (n == 0) ui_toast("The samples folder is not available", true); }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Read the files of the missing takes again from the samples folder (e.g. after you put the .wav back).");
        ImGui::SameLine();
        ImGui::TextDisabled("Relink points one take at another file (a file from elsewhere is copied into the samples folder).");
    }
    ImGui::BeginDisabled(busy);
    if (ImGui::BeginTable("##takes", 7, tf, ImVec2(0, 0))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Channel", ImGuiTableColumnFlags_WidthFixed, 72.0f);
        ImGui::TableSetupColumn("File", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("Bar.Beat.Tick", ImGuiTableColumnFlags_WidthFixed, 92.0f);
        ImGui::TableSetupColumn("Start (ms)", ImGuiTableColumnFlags_WidthFixed, 84.0f);
        ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 66.0f);
        ImGui::TableSetupColumn("Length", ImGuiTableColumnFlags_WidthFixed, 66.0f);
        ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 280.0f);
        ImGui::TableHeadersRow();

        int del_ch = -1, del_idx = -1;
        static int ren_ch = -1, ren_idx = -1;  static char ren_buf[200];  bool ren_open = false;
        static int cut_ch = -1, cut_idx = -1;  bool cut_open = false;
        for (int ch = 0; ch < arec::CHANNELS; ++ch) {
            const std::vector<arec::Take>& tk = arec::g_chan[ch].takes;
            for (int i = 0; i < (int)tk.size(); ++i) {
                const arec::Take& t = tk[i];
                ImGui::PushID(ch * 10000 + i);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                const bool sel = g_take_ch == ch && g_take_idx == i;
                char lab[24];  std::snprintf(lab, sizeof lab, "Rec %d  #%d", ch + 1, i + 1);
                if (ImGui::Selectable(lab, sel, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap, ImVec2(0, ImGui::GetFrameHeight()))) { g_take_ch = ch;  g_take_idx = i; }
                ImGui::TableNextColumn();
                if (!t.data && arec::loading()) ImGui::TextDisabled("%s (loading...)", t.file.c_str());
                else if (!t.data) ImGui::TextColored(ImVec4(0.9f, 0.35f, 0.3f, 1.0f), "%s (missing)", t.file.c_str());
                else if (t.offset > 0 || t.length > 0) ImGui::Text("%s  (cut)", t.file.c_str());
                else         ImGui::TextUnformatted(t.file.c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n(in the samples folder)", t.file.c_str());

                const int64_t tick = frames_to_ticks(t.start);
                char buf[40];
                ImGui::TableNextColumn();  fmt_pos(buf, sizeof buf, tick);  ImGui::TextUnformatted(buf);
                ImGui::TableNextColumn();
                int ms = (int)(t.start * 1000 / std::max(1, g_sample_rate));
                ImGui::SetNextItemWidth(-FLT_MIN);
                const bool ms_changed = ImGui::DragInt("##ms", &ms, 5.0f, 0, 36000000, "%d");
                if (ImGui::IsItemActivated()) arec::undo_mark();                      // one undo step per drag / typed value
                if (ms_changed) {
                    const int ni = arec::move_take(ch, i, (int64_t)ms * g_sample_rate / 1000);
                    g_take_ch = ch;  g_take_idx = ni;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag, or Ctrl+click to type: where the take starts, in milliseconds.\nEarlier than 0 is not possible.");
                ImGui::TableNextColumn();  fmt_time(buf, sizeof buf, tick);  ImGui::TextUnformatted(buf);
                ImGui::TableNextColumn();  fmt_len(buf, sizeof buf, t.frames);  ImGui::TextUnformatted(buf);
                ImGui::TableNextColumn();
                if (ImGui::SmallButton("Here")) {
                    arec::undo_mark();
                    const int64_t at = s.paused() ? ticks_to_frames(s.paused_tick) : ticks_to_frames(s.play_from);
                    const int ni = arec::move_take(ch, i, at);
                    g_take_ch = ch;  g_take_idx = ni;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Move the take to the start position (the marker set by clicking the piano roll ruler)");
                ImGui::SameLine();
                if (ImGui::SmallButton("Zero")) { arec::undo_mark();  const int ni = arec::move_take(ch, i, 0);  g_take_ch = ch;  g_take_idx = ni; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Move the take to the very start of the song");
                if (!t.data && !arec::loading()) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Relink...")) {
                        g_relink_ch = ch;  g_relink_idx = i;
                        const std::string dir = arec::folder();
                        open_browser(fb_relink, "Find the sound file of this take (WAV, FLAC, MP3)", ".wav", !dir.empty() ? fs::path(dir) : g_sample_dir);
                        fb_relink.SetTypeFilters({ ".wav", ".flac", ".mp3" });
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pick the .wav of this take. A file from another folder is copied into the samples folder.");
                }
                ImGui::SameLine();
                ImGui::BeginDisabled(!t.data || arec::loading());
                if (ImGui::SmallButton("Rename")) {
                    ren_ch = ch;  ren_idx = i;
                    const std::string ext = fs::path(t.file).extension().string();
                    const std::string stem = ext.empty() ? t.file : t.file.substr(0, t.file.size() - ext.size());
                    std::snprintf(ren_buf, sizeof ren_buf, "%s", stem.c_str());
                    ren_open = true;
                }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Rename the .wav in the samples folder (a take whose file is missing can not be renamed).");
                ImGui::SameLine();
                if (ImGui::SmallButton("Edit")) { cut_ch = ch;  cut_idx = i;  cut_open = true; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Edit menu: split or trim the take at the start position (the marker set by clicking the piano roll ruler), move it to the other channel.\nThe sound file is not changed: a take just plays a part of it, and a cut can be undone.");
                ImGui::SameLine();
                if (ImGui::SmallButton("Delete")) { del_ch = ch;  del_idx = i; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Take it out of the project. The .wav stays in the samples folder.");
                ImGui::PopID();
            }
        }
        if (del_ch >= 0) {
            const int ni = arec::remove_take(del_ch, del_idx);
            if (g_take_ch == del_ch) g_take_idx = ni;
            ui_toast("Take removed from the project (the .wav is still in the samples folder)", false);
        }
        if (cut_open) ImGui::OpenPopup("##cut_take");
        if (ImGui::BeginPopup("##cut_take")) {
            const int64_t at = s.paused() ? ticks_to_frames(s.paused_tick) : ticks_to_frames(s.play_from);
            take_cut_menu(cut_ch, cut_idx, at, "at the start position", "Move to the start position");
            ImGui::EndPopup();
        }
        if (ren_open) ImGui::OpenPopup("##rename_take");
        if (ImGui::BeginPopup("##rename_take")) {
            static bool first = true;
            if (ren_open) first = true;
            ImGui::TextUnformatted("New file name (the extension stays):");
            if (first) { ImGui::SetKeyboardFocusHere();  first = false; }
            ImGui::SetNextItemWidth(280.0f);
            const bool enter = ImGui::InputText("##ren", ren_buf, sizeof ren_buf, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            if (enter || ImGui::Button("Rename")) {
                const std::string m = arec::rename_take(ren_ch, ren_idx, ren_buf);
                if (m.empty()) { ui_toast("Take renamed", false);  ImGui::CloseCurrentPopup(); }
                else ui_toast(m, true);
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
    ImGui::EndChild();
}

void draw_audio_tab(Synth& s) {
    static bool list_open = true;                                      // the take list under the graph
    static bool seek_drag = false;
    const ImGuiIO& io = ImGui::GetIO();
    const bool running = g_transport_running.load();
    const bool busy = arec::recording();
    int total = 0;
    for (const arec::Chan& c : arec::g_chan) total += (int)c.takes.size();
    int& snap_idx = g_prefs.snap_idx;
    float& ppb = g_prefs.zoom;
    static const char* SNAP_NAMES[] = { "1/4", "1/8", "1/16", "1/32", "Off" };
    static const int   SNAP_TICKS[] = { PPQ, PPQ / 2, PPQ / 4, PPQ / 8, 1 };
    auto tip = [](const char* text) { if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", text); };

    // ---- toolbar ----
    const TbWrap tb;
    for (int a = 0; a < arec::CHANNELS; ++a) {                         // a sound file as a take
        char lab[40];  std::snprintf(lab, sizeof lab, "Add sound to Rec %d...##add%d", a + 1, a);
        if (a) tb.next(TbWrap::btn(lab));
        ImGui::BeginDisabled(busy);
        if (ImGui::Button(lab)) {
            g_addtake_ch = a;
            const std::string dir = arec::folder();
            open_browser(fb_addtake, "Pick a sound file to put in as a take (WAV, FLAC, MP3)", ".wav", !dir.empty() ? fs::path(dir) : g_sample_dir);
            fb_addtake.SetTypeFilters({ ".wav", ".flac", ".mp3" });
        }
        ImGui::EndDisabled();
        tip("Put a sound file in as a take of this channel, at the start position (the marker set by clicking the ruler).\nA file from another folder is copied into the samples folder. WAV, FLAC and MP3 are read; the take is kept as a .wav.");
    }
    {   // undo / redo of the take list
        auto run = [&](bool redo) {
            const std::string m = redo ? arec::redo() : arec::undo();
            if (!m.empty()) ui_toast(m, true);
            const int n = g_take_ch >= 0 ? (int)arec::g_chan[g_take_ch].takes.size() : 0;
            if (g_take_idx >= n) g_take_idx = n - 1;
        };
        tb.sep(icon_btn_w(IC_UNDO, "Undo"));
        ImGui::BeginDisabled(!arec::can_undo());
        if (IconButton("tundo", IC_UNDO, "Undo")) run(false);
        ImGui::EndDisabled();
        tip("Undo (Ctrl+Z): the last change of the takes (move, split, trim, delete, relink, rename).");
        tb.next(icon_btn_w(IC_REDO, "Redo"));
        ImGui::BeginDisabled(!arec::can_redo());
        if (IconButton("tredo", IC_REDO, "Redo")) run(true);
        ImGui::EndDisabled();
        tip("Redo (Ctrl+Y or Ctrl+Shift+Z)");
        if (!io.WantTextInput && io.KeyCtrl && !io.KeyAlt && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
            if (ImGui::IsKeyPressed(ImGuiKey_Z) && !io.KeyShift) run(false);
            else if (ImGui::IsKeyPressed(ImGuiKey_Y) || (ImGui::IsKeyPressed(ImGuiKey_Z) && io.KeyShift)) run(true);
        }
    }
    tb.sep(label_icon_w(IC_SNAP, "Snap:") + ImGui::GetStyle().ItemSpacing.x + 70.0f);
    LabelIcon(IC_SNAP, "Snap:", "Snap: the grid a dragged take snaps its start to (shared with the piano roll).");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    ImGui::Combo("##audsnap", &snap_idx, SNAP_NAMES, IM_ARRAYSIZE(SNAP_NAMES));
    tip("Grid a dragged take snaps its start to (shared with the piano roll; Off = anywhere).");
    tb.next(label_icon_w(IC_ZOOM, "Zoom:") + ImGui::GetStyle().ItemSpacing.x + 120.0f);
    LabelIcon(IC_ZOOM, "Zoom:", "Zoom: pixels per beat (shared with the piano roll).");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::SliderFloat("##audzoom", &ppb, 20.0f, 300.0f, "%.0f px/beat");
    {
        char note[48];
        if (busy) std::snprintf(note, sizeof note, "locked while recording");
        else      std::snprintf(note, sizeof note, "%d take%s", total, total == 1 ? "" : "s");
        tb.next(TbWrap::txt(note));
        ImGui::TextDisabled("%s", note);
    }
    tb.next(icon_btn_w(IC_HELP, "(?)"));
    IconButton("##audhelp", IC_HELP, "(?)");
    if (ImGui::IsItemHovered())
        WrappedTooltip("Rec 1 and Rec 2 as waveforms on the song's time line. Zoom and scroll are shared with the piano roll.\n"
                       "Click a take: select it (outlined; it is the one the list and the Edit menu work on)\n"
                       "Drag a take: move it along the time line (snaps to the Snap step; Del while dragging puts it back)\n"
                       "Right-click a take: split, trim, reset the trim, move to the other channel, delete\n"
                       "Click or drag on the ruler: set the start position\n"
                       "Right-drag on the ruler: mark the loop region; right-click on the ruler clears it\n"
                       "Wheel: scroll sideways. Ctrl+wheel: zoom\n"
                       "Ctrl+Z / Ctrl+Y: undo / redo the take changes\n"
                       "The list under the graph has the exact numbers (start in milliseconds), rename, relink and delete.");

    // ---- canvas ----
    const int64_t cur_tick = frames_to_ticks(g_song_pos.load());
    const int64_t total_ticks = canvas_ticks(s.tracks[s.channel], running, cur_tick, ppb / PPQ);
    const float key_w = roll_key_w();
    roll_view_bar(s, ppb, total_ticks, cur_tick, key_w);
    const float tick_px = ppb / PPQ;
    const float canvas_w = key_w + total_ticks * tick_px;

    const float list_h = 2.0f * std::floor(ImGui::GetFrameHeightWithSpacing() * 8.0f * 0.8f * 0.5f);     // 8 rows, 20 % lower, a whole even number of pixels
    const float bottom_h = ImGui::GetFrameHeightWithSpacing() + (list_open ? list_h + ImGui::GetStyle().ItemSpacing.y : 0.0f);
    if (g_view_req_x >= 0.0f) { ImGui::SetNextWindowScroll(ImVec2(g_view_req_x, -1.0f));  g_view_req_x = -1.0f; }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool child_ok = ImGui::BeginChild("##aud", ImVec2(0, -bottom_h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    if (!child_ok) { ImGui::EndChild(); return; }
    g_roll_view_w = ImGui::GetContentRegionAvail().x - key_w;
    if (ImGui::IsWindowAppearing()) { ImGui::SetScrollX(g_roll_scroll_x);  g_follow_expect = -1.0f; }

    const float canvas_h = std::max(120.0f, ImGui::GetWindowHeight() - 2.0f);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##audcanvas", ImVec2(canvas_w, canvas_h), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 view_min(origin.x + ImGui::GetScrollX(), origin.y);
    const ImVec2 view_max(view_min.x + ImGui::GetWindowWidth(), origin.y + canvas_h);
    const float x_tick0 = origin.x + key_w, x_l = view_min.x + key_w;
    const float x_r = std::min(view_max.x, origin.x + canvas_w);
    const ImVec2 mp = ImGui::GetMousePos();
    const int64_t m_tick = (int64_t)std::floor((mp.x - x_tick0) / tick_px);
    const bool in_mrow  = in_marker_row(mp, origin.y, x_l, hovered);
    const bool in_ruler = hovered && mp.x > x_l && mp.y >= origin.y && mp.y < origin.y + ROLL_RULER_H && !in_mrow;
    if (in_ruler) ui_hint("Ruler: click or drag = start position (jumps while playing) | double-click = time signature from that bar | right-drag = loop region, right-click clears it | Ctrl+wheel zoom");

    if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f) ppb = std::clamp(ppb * (io.MouseWheel > 0 ? 1.15f : 1.0f / 1.15f), 20.0f, 300.0f);
    else if (hovered && io.MouseWheel != 0.0f) { follow_user_scrolled();  ImGui::SetScrollX(std::max(0.0f, ImGui::GetScrollX() - io.MouseWheel * 3.0f * ppb)); }

    // ---- seeking on the ruler ----
    if (hovered && mp.x > x_l && mp.y >= origin.y && mp.y < origin.y + ROLL_RULER_H && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) ruler_hover_tip(m_tick, ruler_step(SNAP_TICKS[snap_idx]));
    if (in_ruler) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (in_ruler && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !s.recording) seek_drag = true;
    if (seek_drag) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !s.recording) {
            const int64_t tk = snap_round(m_tick, ruler_step(SNAP_TICKS[snap_idx]));
            if (tk != s.play_from || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { s.seek(tk);  g_follow_paused = false; }
            if (mp.x < x_l + 28.0f) { follow_user_scrolled();  ImGui::SetScrollX(std::max(0.0f, ImGui::GetScrollX() - 900.0f * io.DeltaTime)); }
            else if (mp.x > view_max.x - 28.0f) { follow_user_scrolled();  ImGui::SetScrollX(ImGui::GetScrollX() + 900.0f * io.DeltaTime); }
        } else seek_drag = false;
    }
    if (in_ruler && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !s.recording && !running) g_ts_edit_bar = g_tsmap.pos(g_tsmap.bar_start(std::max<int64_t>(0, m_tick))).bar;
    loop_ruler_mouse(s, in_ruler, m_tick);
    marker_ruler_ui(s, in_mrow, mp, x_tick0, tick_px, m_tick);

    // ---- draw: background, grid, the two lanes ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float ly0 = origin.y + ROLL_RULER_H, ly1 = origin.y + canvas_h;
    dl->AddRectFilled(ImVec2(x_l, ly0), ImVec2(x_r, ly1), TC(ROLL_ROW_BLACK));
    const int64_t t_first = std::max<int64_t>(0, (int64_t)std::floor((x_l - x_tick0) / tick_px));
    const int64_t t_last  = std::min<int64_t>(total_ticks, (int64_t)std::ceil((x_r - x_tick0) / tick_px));
    draw_grid_lines(dl, t_first, t_last, std::max(SNAP_TICKS[snap_idx], 1), tick_px, x_tick0, ly0, ly1);
    take_lanes_ui(dl, s, x_tick0, tick_px, x_l, x_r, ly0, ly1 - ly0, hovered && mp.y >= ly0);
    {   // the line between Rec 1 and Rec 2
        const float pr = pad_lane_h(s);
        const float ym = std::floor(ly0 + 2.0f + (ly1 - ly0 - 4.0f - pr) * 0.5f) + 0.5f;
        dl->AddLine(ImVec2(x_l, ym), ImVec2(x_r, ym), TC(LANE_GRID_BEAT));
        if (pr > 0.0f) { const float yp = std::floor(ly1 - pr) + 0.5f;  dl->AddLine(ImVec2(x_l, yp), ImVec2(x_r, yp), TC(LANE_GRID_BEAT)); }       // and the one above the Pads row
    }
    if (total == 0) {
        const char* msg = "No audio takes yet. Arm Rec 1 or Rec 2 (R1 / R2 beside the metronome) and press Record, or add a sound file above.";
        dl->AddText(ImVec2(std::max(x_l, view_min.x + key_w) + 12.0f, ly0 + 12.0f), TCA(LANE_TEXT, 150), msg);
    }
    draw_marker_lines(dl, s, x_tick0, tick_px, x_l, x_r, ly0, ly1);
    draw_loop_band(dl, s, false, x_tick0, tick_px, x_l, x_r, ly0, ly1);

    // ---- start position and playhead ----
    if (s.play_from > 0) {
        const float x = x_tick0 + s.play_from * tick_px;
        dl->AddLine(ImVec2(x, ly0), ImVec2(x, ly1), TCA(RULER_START, 200), 1.0f);
    }
    if (running) {
        const float x = playhead_x(x_tick0, x_l, tick_px, cur_tick, ImGui::GetScrollX(), view_lane_w(key_w), key_w);
        dl->AddLine(ImVec2(x, view_min.y), ImVec2(x, view_max.y), TC(PLAYHEAD), 2.0f);
        follow_scroll(tick_px, key_w, cur_tick);
    }

    // ---- ruler ----
    dl->PushClipRect(ImVec2(x_l, view_min.y), ImVec2(view_max.x, view_min.y + ROLL_RULER_H), true);
    dl->AddRectFilled(ImVec2(x_l, view_min.y), ImVec2(view_max.x, view_min.y + ROLL_RULER_H), TC(RULER_BG));
    draw_loop_band(dl, s, true, x_tick0, tick_px, x_l, x_r, view_min.y, view_min.y + ROLL_RULER_H);
    draw_marker_flags(dl, s, x_tick0, tick_px, x_l, x_r, view_min.y);
    draw_bar_numbers(dl, t_first, t_last, tick_px, x_tick0, view_min.y);
    for (const TempoPoint& tp : g_tempo) {
        const float x = std::floor(x_tick0 + tp.tick * tick_px);
        if (x < x_l - 60.0f || x > x_r) continue;
        char b[16];  std::snprintf(b, sizeof b, "%.4g", tp.bpm);
        dl->AddLine(ImVec2(x, view_min.y), ImVec2(x, view_min.y + ROLL_RULER_H), TC(RULER_TEMPO), 2.0f);
        dl->AddText(ImVec2(x + tempo_label_dx(tp.tick), view_min.y + 2.0f), TC(RULER_TEMPO), b);
    }
    {
        const float x = x_tick0 + s.play_from * tick_px, y = view_min.y + ROLL_RULER_H;
        dl->AddTriangleFilled(ImVec2(x - 5.0f, y - 10.0f), ImVec2(x + 5.0f, y - 10.0f), ImVec2(x, y - 1.0f), TC(RULER_START));
    }
    dl->PopClipRect();

    // ---- fixed label column on the left: the two channels ----
    dl->PushClipRect(view_min, ImVec2(x_l, view_max.y), true);
    dl->AddRectFilled(view_min, ImVec2(x_l, view_max.y), TC(RULER_BG));
    {
        const float pr = pad_lane_h(s);
        const float half = (ly1 - ly0 - 4.0f - pr) * 0.5f;
        if (pr > 0.0f) dl->AddText(ImVec2(view_min.x + 4.0f, ly1 - pr + (pr - ImGui::GetTextLineHeight()) * 0.5f), TC(REC_ON), "Pads");
        for (int ch = 0; ch < arec::CHANNELS; ++ch) {
            const arec::Chan& c = arec::g_chan[ch];
            const bool quiet = c.mute || (arec::any_solo() && !c.solo);
            char nm[16];  std::snprintf(nm, sizeof nm, "Rec %d", ch + 1);
            const float y = ly0 + 2.0f + half * ch + 4.0f;
            dl->AddText(ImVec2(view_min.x + 4.0f, y), quiet ? TCA(REC_OFF, 200) : TC(REC_ON), nm);
            const char* st = c.mute ? "muted" : (arec::any_solo() && !c.solo) ? "not soloed" : c.armed ? "armed" : "";
            if (*st) dl->AddText(ImVec2(view_min.x + 4.0f, y + ImGui::GetTextLineHeight()), TCA(LANE_TEXT, 160), st);
        }
    }
    dl->PopClipRect();
    dl->AddRectFilled(view_min, ImVec2(x_l, view_min.y + ROLL_RULER_H), TC(RULER_BG));
    dl->AddText(ImVec2(view_min.x + 4.0f, view_min.y + 3.0f), TC(REC_ON), "Audio");

    g_roll_scroll_x = ImGui::GetScrollX();
    ImGui::EndChild();

    CheckBox("Take list", &list_open);
    tip("The takes as a list: exact start (in milliseconds), Here / Zero, rename, the Edit menu, relink a missing file, delete.");
    if (list_open) draw_takes_panel(s, list_h);
}
