#include "ui_internal.h"
#include "audiorec.h"

// The Takes tab: every recorded audio take of Rec 1 and Rec 2 as a list. Pick one (it is outlined in the Piano Roll's Audio lane), move it
// (its start in milliseconds, or "Here" = the start position), rename its .wav, or take it out of the project (the .wav stays in the samples folder).
// Undo / redo (the buttons, Ctrl+Z / Ctrl+Y here) cover every change of this list, also a drag in the Piano Roll's Audio lane.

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

void draw_takes_tab(Synth& s) {
    const bool busy = arec::recording();
    int total = 0;
    for (const arec::Chan& c : arec::g_chan) total += (int)c.takes.size();

    ImGui::AlignTextToFramePadding();
    if (total == 0) ImGui::TextDisabled("No audio takes yet. Arm Rec 1 or Rec 2 (the R1 / R2 buttons beside the metronome), then press Record: the take is listed here.");
    else            ImGui::TextDisabled("Click a row to select the take (it is outlined in the Piano Roll's Audio lane). Start is in milliseconds on the song clock.");
    if (busy) { ImGui::SameLine(0.0f, 20.0f);  ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(TC(REC_ON)), "Recording: the list is locked"); }

    {   // a sound file as a take
        for (int a = 0; a < arec::CHANNELS; ++a) {
            if (a) ImGui::SameLine();
            char lab[40];  std::snprintf(lab, sizeof lab, "Add sound to Rec %d...##add%d", a + 1, a);
            ImGui::BeginDisabled(busy);
            if (ImGui::Button(lab)) {
                g_addtake_ch = a;
                const std::string dir = arec::folder();
                open_browser(fb_addtake, "Pick a sound file to put in as a take (WAV, FLAC, MP3)", ".wav", !dir.empty() ? fs::path(dir) : g_sample_dir);
                fb_addtake.SetTypeFilters({ ".wav", ".flac", ".mp3" });
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Put a sound file in as a take of Rec %d, at the start position (the marker set by clicking the piano roll ruler).\nA file from another folder is copied into the samples folder. Move it afterwards like any take.", a + 1);
        }
        ImGui::SameLine(0.0f, 24.0f);
    }
    {   // undo / redo of the list
        auto run = [&](bool redo) {
            const std::string m = redo ? arec::redo() : arec::undo();
            if (!m.empty()) ui_toast(m, true);
            const int n = g_take_ch >= 0 ? (int)arec::g_chan[g_take_ch].takes.size() : 0;
            if (g_take_idx >= n) g_take_idx = n - 1;
        };
        ImGui::BeginDisabled(!arec::can_undo());
        if (IconButton("tundo", IC_UNDO, "Undo")) run(false);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Undo (Ctrl+Z): the last change of the take list (move, delete, relink, rename).");
        ImGui::SameLine();
        ImGui::BeginDisabled(!arec::can_redo());
        if (IconButton("tredo", IC_REDO, "Redo")) run(true);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Redo (Ctrl+Y or Ctrl+Shift+Z)");
        const ImGuiIO& io = ImGui::GetIO();
        if (!io.WantTextInput && io.KeyCtrl && !io.KeyAlt && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
            if (ImGui::IsKeyPressed(ImGuiKey_Z) && !io.KeyShift) run(false);
            else if (ImGui::IsKeyPressed(ImGuiKey_Y) || (ImGui::IsKeyPressed(ImGuiKey_Z) && io.KeyShift)) run(true);
        }
    }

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
        ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 350.0f);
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
}
