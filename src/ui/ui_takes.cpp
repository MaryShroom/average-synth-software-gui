#include "ui_internal.h"
#include "audiorec.h"

// The Takes tab: every recorded audio take of Rec 1 and Rec 2 as a list. Pick one (it is outlined in the Piano Roll's Audio lane), move it
// (its start in milliseconds, or "Here" = the start position) or take it out of the project (the .wav stays in the samples folder).

int g_take_ch = -1, g_take_idx = -1;

static void fmt_len(char* buf, size_t n, int64_t frames) {
    const double secs = (double)frames / std::max(1, g_sample_rate);
    std::snprintf(buf, n, "%d:%06.3f", (int)(secs / 60.0), std::fmod(secs, 60.0));
}

void draw_takes_tab(Synth& s) {
    const bool busy = arec::recording();
    int total = 0;
    for (const arec::Chan& c : arec::g_chan) total += (int)c.takes.size();

    ImGui::AlignTextToFramePadding();
    if (total == 0) ImGui::TextDisabled("No audio takes yet. Arm Rec 1 or Rec 2 (the R1 / R2 buttons beside the metronome), then press Record: the take is listed here.");
    else            ImGui::TextDisabled("Click a row to select the take (it is outlined in the Piano Roll's Audio lane). Start is in milliseconds on the song clock.");
    if (busy) { ImGui::SameLine(0.0f, 20.0f);  ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(TC(REC_ON)), "Recording: the list is locked"); }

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
        ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 236.0f);
        ImGui::TableHeadersRow();

        int del_ch = -1, del_idx = -1;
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
                else         ImGui::TextUnformatted(t.file.c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n(in the samples folder)", t.file.c_str());

                const int64_t tick = frames_to_ticks(t.start);
                char buf[40];
                ImGui::TableNextColumn();  fmt_pos(buf, sizeof buf, tick);  ImGui::TextUnformatted(buf);
                ImGui::TableNextColumn();
                int ms = (int)(t.start * 1000 / std::max(1, g_sample_rate));
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::DragInt("##ms", &ms, 5.0f, 0, 36000000, "%d")) {
                    const int ni = arec::move_take(ch, i, (int64_t)ms * g_sample_rate / 1000);
                    g_take_ch = ch;  g_take_idx = ni;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag, or Ctrl+click to type: where the take starts, in milliseconds.\nEarlier than 0 is not possible.");
                ImGui::TableNextColumn();  fmt_time(buf, sizeof buf, tick);  ImGui::TextUnformatted(buf);
                ImGui::TableNextColumn();  fmt_len(buf, sizeof buf, t.frames);  ImGui::TextUnformatted(buf);
                ImGui::TableNextColumn();
                if (ImGui::SmallButton("Here")) {
                    const int64_t at = s.paused() ? ticks_to_frames(s.paused_tick) : ticks_to_frames(s.play_from);
                    const int ni = arec::move_take(ch, i, at);
                    g_take_ch = ch;  g_take_idx = ni;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Move the take to the start position (the marker set by clicking the piano roll ruler)");
                ImGui::SameLine();
                if (ImGui::SmallButton("Zero")) { const int ni = arec::move_take(ch, i, 0);  g_take_ch = ch;  g_take_idx = ni; }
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
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
}
