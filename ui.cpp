#include "ui.h"

#include "audio.h"
#include "piano.h"
#include "synth.h"
#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <string>
#include <cmath>

// Double-click on the slider just drawn = reset it (re-applied every frame while the button is held).
static bool double_click_reset(bool& pending) {
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) pending = true;
    if (!pending) return false;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) pending = false;
    return true;
}

static float meter_pos(float peak) {                  // linear peak -> 0..1 on a -60..0 dB scale
    if (peak <= 0.001f) return 0.0f;
    return std::clamp((20.0f * std::log10(peak) + 60.0f) / 60.0f, 0.0f, 1.0f);
}

constexpr float BAR_W = 6.0f, BAR_GAP = 2.0f;
constexpr float BARS_W = 2 * BAR_W + BAR_GAP;

// Two vertical bars (left, right), top-left corner at p, h tall. Draws only, doesn't move the cursor.
static void draw_level_bars(ImVec2 p, float l, float r, float h) {
    const float pad = 3.0f, bh = h - 2 * pad;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float v[2] = { meter_pos(l), meter_pos(r) };
    for (int i = 0; i < 2; ++i) {
        const ImVec2 a(p.x + i * (BAR_W + BAR_GAP), p.y + pad), b(a.x + BAR_W, a.y + bh);
        dl->AddRectFilled(a, b, IM_COL32(15, 15, 18, 255));
        const ImU32 col = v[i] > 0.9f ? IM_COL32(230, 70, 60, 255)
        : v[i] > 0.7f ? IM_COL32(230, 200, 60, 255) : IM_COL32(70, 200, 110, 255);
        dl->AddRectFilled(ImVec2(a.x, b.y - bh * v[i]), b, col);
    }
}

// Draws txt inside the Selectable that was just submitted: pad_l from its left edge, centred vertically.
static void item_text(const char* txt, float pad_l = 10.0f) {
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    const float y = mn.y + (mx.y - mn.y - ImGui::GetTextLineHeight()) * 0.5f;
    ImGui::GetWindowDrawList()->AddText(ImVec2(mn.x + pad_l, y), ImGui::GetColorU32(ImGuiCol_Text), txt);
}

static void draw_channel_list(Synth& s) {
    const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;   // no borders at all
    if (!ImGui::BeginTable("##channels", 2, tf, ImVec2(0, 0))) return;
    const float ch_w = ImGui::CalcTextSize("Channel 16").x + BARS_W + ImGui::GetStyle().CellPadding.x * 2 + 28.0f;
    ImGui::TableSetupColumn("Channel", ImGuiTableColumnFlags_WidthFixed, ch_w);
    ImGui::TableSetupColumn("Instrument", ImGuiTableColumnFlags_WidthStretch);

    const float row_h = ImGui::GetFrameHeight() * 4.0f;

    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        ImGui::PushID(c);
        ImGui::TableNextRow();

        // Column 1: "Channel N" with the two level bars at the right end of the same cell
        ImGui::TableNextColumn();
        ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ImColor::HSV(c / 16.0f, 0.5f, 0.45f));
        char num[24]; std::snprintf(num, sizeof num, "Channel %d", c + 1);
        if (ImGui::Selectable("##channel", c == s.channel, ImGuiSelectableFlags_None, ImVec2(0, row_h)))
            s.select_channel(c);
        item_text(num, 14.0f);
        const ImVec2 rmin = ImGui::GetItemRectMin(), rmax = ImGui::GetItemRectMax();
        draw_level_bars(ImVec2(rmax.x - BARS_W - 8.0f, rmin.y),
                        g_level[c][0].load(), g_level[c][1].load(), rmax.y - rmin.y);

        // Column 2: instrument; clicking selects the channel, but with no hover highlight
        ImGui::TableNextColumn();
        const int p = s.ch[c].preset;
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive,  ImVec4(0, 0, 0, 0));
        if (ImGui::Selectable("##instrument", false, ImGuiSelectableFlags_None, ImVec2(0, row_h)))
            s.select_channel(c);
        item_text(p < (int)s.preset_names.size() ? s.preset_names[p].c_str() : "?");
        ImGui::PopStyleColor(2);

        ImGui::PopID();
    }
    ImGui::EndTable();
}

static const char* NOTE_NAMES[12] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" };

static void fmt_time(char* buf, size_t n, int64_t ticks) {            // ticks -> m:ss.mmm at the current tempo
    const double secs = ticks_to_frames(ticks, g_bpm.load()) / (double)SAMPLE_RATE;
    std::snprintf(buf, n, "%d:%06.3f", (int)(secs / 60.0), std::fmod(secs, 60.0));
}

static void fmt_pos(char* buf, size_t n, int64_t ticks) {             // bar.beat.tick (bar and beat start at 1)
    const int64_t beat = ticks / PPQ;
    std::snprintf(buf, n, "%d.%d.%03d", (int)(beat / BEATS_PER_BAR) + 1, (int)(beat % BEATS_PER_BAR) + 1, (int)(ticks % PPQ));
}

static void draw_notes_tab(Synth& s) {
    Track& t = s.tracks[s.channel];

    ImGui::AlignTextToFramePadding();
    ImGui::Text("Channel %d: %d notes", s.channel + 1, (int)t.notes.size());
    ImGui::SameLine();
    const bool can_clear = !s.recording && s.held.empty() && !t.notes.empty();   // open notes point into this vector
    ImGui::BeginDisabled(!can_clear);
    if (ImGui::Button("Clear")) {
        t.notes.clear();
        s.status = "Cleared channel " + std::to_string(s.channel + 1);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Disabled while recording or while a key is held.");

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
            ImGui::TableNextColumn(); ImGui::Text("%s%d", NOTE_NAMES[n.note % 12], n.note / 12 - 1);   // 60 = C4
            ImGui::TableNextColumn();
            if (n.length < 0) ImGui::TextDisabled("held...");
            else ImGui::Text("%.2f", n.length / (double)PPQ);
            ImGui::TableNextColumn(); ImGui::Text("%d", n.velocity);
        }
    }
    clip.End();
    ImGui::EndTable();
}

void draw_ui(Synth& s, const Stats& st) {
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("ASS", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);

    s.poll_transport();

    // Space to keep free at the bottom
    const ImGuiStyle& gs = ImGui::GetStyle();
    const float S = gs.ItemSpacing.y;
    const float T = ImGui::GetTextLineHeight();
    const float F = ImGui::GetFrameHeight();
    const float label_w = ImGui::CalcTextSize("12345678901234567").x + gs.ItemSpacing.x;   // widest label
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
    if (ImGui::BeginChild("main", ImVec2(0, -(footer_h + piano_total)), ImGuiChildFlags_None)) {
        // ---- Header/Title ----
        ImGui::Text("Average Synth Software");

        char fps[16];
        std::snprintf(fps, sizeof(fps), "%.0f FPS", st.fps);
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                            std::max(0.0f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(fps).x));
        ImGui::TextDisabled("%s", fps);

        ImGui::Separator();

        // SoundFont dropdown
        const std::string current = s.font_index >= 0 ? s.fonts[s.font_index].filename().string() : "(custom)";

        // ---- SoundFonts ----
        ImGui::AlignTextToFramePadding();
        ImGui::Text("SoundFont:");
        ImGui::SameLine(label_w);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##soundfont", current.c_str())) {
            for (int i = 0; i < (int)s.fonts.size(); ++i) {
                const bool selected = (i == s.font_index);
                if (ImGui::Selectable(s.fonts[i].filename().string().c_str(), selected))
                    s.select_soundfont(i);
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        // ---- Master Volume ----
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Master Volume:");
        ImGui::SameLine(label_w);

        // Fixed button widths so the row never jumps ("Unmute" is the widest label)
        const float mute_w = ImGui::CalcTextSize("Unmute").x + pad;
        const float gap = gs.ItemSpacing.x;
        float vol_pct = s.volume * 100.0f;

        if (s.muted) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.5f);
        ImGui::SetNextItemWidth(-(mute_w + gap));

        if (ImGui::SliderFloat("##volume", &vol_pct, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) {
            s.volume = vol_pct / 100.0f;
            s.apply_volume();
        }

        if (s.muted) ImGui::PopStyleVar();

        // ---- Mute ----
        ImGui::SameLine();
        const bool was_muted = s.muted;                           // capture BEFORE the click can change it
        if (was_muted) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.70f, 0.20f, 0.20f, 1.0f));
        if (ImGui::Button(was_muted ? "Unmute###mute" : "Mute###mute", ImVec2(mute_w, 0)))
            s.toggle_mute();
        if (was_muted) ImGui::PopStyleColor();

        ImGui::Separator();

        // ---- Channel ----
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Channel:");
        ImGui::SameLine(label_w);
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("00").x + gs.FramePadding.x * 2 + F);   // number + arrow only

        char ch_label[16];
        std::snprintf(ch_label, sizeof(ch_label), "%d", s.channel + 1);
        if (ImGui::BeginCombo("##channel", ch_label)) {
            for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
                const int p = s.ch[c].preset;
                char item[200];                                   // "3  041  Violin": the popup shows every channel's instrument
                std::snprintf(item, sizeof(item), "%2d  %s", c + 1,
                            p < (int)s.preset_names.size() ? s.preset_names[p].c_str() : "?");
                if (ImGui::Selectable(item, c == s.channel)) s.select_channel(c);
                if (c == s.channel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("(each channel keeps its own settings)");

        // ---- Channel Instrument ----
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Ch %d instrument:", s.channel + 1);
        ImGui::SameLine(label_w);
        ImGui::SetNextItemWidth(-FLT_MIN);
        const int  cur_preset = s.cur().preset;
        const char* preview = (cur_preset >= 0 && cur_preset < (int)s.preset_names.size())
                            ? s.preset_names[cur_preset].c_str() : "?";

        static ImGuiTextFilter inst_filter;                       // static: keeps its text between frames
        if (ImGui::BeginCombo("##instrument", preview, ImGuiComboFlags_HeightLarge)) {
            if (ImGui::IsWindowAppearing()) {                     // first frame the popup is open
                inst_filter.Clear();
                ImGui::SetKeyboardFocusHere();                    // focus the search box
            }
            inst_filter.Draw("##filter", -FLT_MIN);
            for (int i = 0; i < (int)s.preset_names.size(); ++i) {
                if (!inst_filter.PassFilter(s.preset_names[i].c_str())) continue;
                const bool selected = (i == cur_preset);
                if (ImGui::Selectable(s.preset_names[i].c_str(), selected))
                    s.select_preset(i);
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        // ---- Channel volume ----
        static bool rst_vol = false;
        const Synth::ChannelCfg def{};
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Ch %d volume:", s.channel + 1);
        ImGui::SameLine(label_w);
        ImGui::SetNextItemWidth(-FLT_MIN);
        float cvol = s.cur().volume * 100.0f;
        if (ImGui::SliderFloat("##chvol", &cvol, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
            s.set_channel_volume(cvol / 100.0f);
        if (double_click_reset(rst_vol)) s.set_channel_volume(def.volume);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Double-click to reset to 100%%.");

        // ---- Channel pan + Mono ----
        static bool rst_pan = false;
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Ch %d pan:", s.channel + 1);
        ImGui::SameLine(label_w);

        bool mono = g_ch_mono[s.channel].load();
        const float mono_w = ImGui::GetFrameHeight() + gs.ItemInnerSpacing.x + ImGui::CalcTextSize("Mono").x;

        ImGui::BeginDisabled(mono);                                   // pan has no effect in mono
        ImGui::SetNextItemWidth(-(mono_w + gap));
        float pan = s.cur().pan * 100.0f;
        if (ImGui::SliderFloat("##pan", &pan, -100.0f, 100.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp))
            s.set_channel_pan(pan / 100.0f);
        if (double_click_reset(rst_pan)) s.set_channel_pan(def.pan);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Negative = left, positive = right.\nDouble-click to centre.");
        ImGui::EndDisabled();

        ImGui::SameLine();
        if (ImGui::Checkbox("Mono", &mono)) s.set_mono(mono);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Mono: both speakers get the same signal from this channel (pan is ignored).\nStereo: pan places this channel between left and right.");

        // ---- Velocity ----
        static bool rst_vel = false;
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Ch %d velocity:", s.channel + 1);
        ImGui::SameLine(label_w);

        const float chk_w = ImGui::GetFrameHeight() + gs.ItemInnerSpacing.x + ImGui::CalcTextSize("By height").x;
        ImGui::SetNextItemWidth(-(chk_w + gap));                  // leave room for the checkbox
        ImGui::SliderInt("##velocity", &s.cur().velocity, 1, 127, "%d", ImGuiSliderFlags_AlwaysClamp);
        if (double_click_reset(rst_vel)) s.cur().velocity = def.velocity;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Double-click to reset to %d.", def.velocity);

        ImGui::SameLine();
        ImGui::Checkbox("By height", &s.strike_velocity);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Mouse only: click lower on a piano key to play harder.\nThe slider sets the maximum.");

        // ---- Transport ----
        const bool rec = s.recording;
        const bool running = g_transport_running.load();
        const float btn_w = std::max({ ImGui::CalcTextSize("Rec").x, ImGui::CalcTextSize("Stop").x, ImGui::CalcTextSize("Play").x }) + pad;

        ImGui::BeginDisabled(rec);                                     // while recording, only the Rec button stops
        if (ImGui::Button(running ? "Stop###play" : "Play###play", ImVec2(btn_w, 0))) {
            if (running) s.stop_transport(); else s.start_playback();
        }
        ImGui::EndDisabled();

        ImGui::SameLine();
        if (rec) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.70f, 0.20f, 0.20f, 1.0f));
        if (ImGui::Button(rec ? "Stop###rec" : "Rec###rec", ImVec2(btn_w, 0))) {
            if (rec) s.stop_transport(); else s.start_recording();
        }
        if (rec) ImGui::PopStyleColor();

        ImGui::SameLine();
        const double secs = g_song_pos.load() / (double)SAMPLE_RATE;
        const int64_t cur_beat = frames_to_ticks(g_song_pos.load(), g_bpm.load()) / PPQ;
        const float x0 = ImGui::GetCursorPosX();
        ImGui::Text("%d:%06.3f  %d.%d", (int)(secs / 60.0), std::fmod(secs, 60.0),
                    (int)(cur_beat / BEATS_PER_BAR) + 1, (int)(cur_beat % BEATS_PER_BAR) + 1);
        ImGui::SameLine(x0 + ImGui::CalcTextSize("0:00.000  000.0").x);   // fixed width, so the tempo box doesn't shift

        ImGui::BeginDisabled(running);                                 // tempo is locked while playing or recording
        float bpm = (float)g_bpm.load();
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("000.0 BPM").x + gs.FramePadding.x * 2 + 8.0f);
        if (ImGui::DragFloat("##bpm", &bpm, 0.5f, 20.0f, 300.0f, "%.1f BPM", ImGuiSliderFlags_AlwaysClamp))
            s.set_bpm(bpm);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Tempo: drag, or Ctrl+click to type a value.\nLocked while playing or recording.");

        ImGui::SameLine();
        bool met = g_metronome.load();
        if (ImGui::Checkbox("Metronome", &met)) g_metronome = met;

        // ---- Tabs ----
        ImGui::Spacing();
        if (ImGui::BeginTabBar("##tabs")) {
            if (ImGui::BeginTabItem("Channels")) { draw_channel_list(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Notes"))    { draw_notes_tab(s); ImGui::EndTabItem(); }
            ImGui::EndTabBar();
        }

    }
    ImGui::EndChild();

    ImGui::Separator();
    // ---- Octave ----
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Keyboard Octave:");
    ImGui::SameLine(label_w);

    const float bw = ImGui::GetFrameHeight() * 1.5f;           // fixed width, so the row doesn't jump around
    ImGui::BeginDisabled(s.octave_shift <= -5);                // grey out at the limit
    if (ImGui::Button("-", ImVec2(bw, 0))) s.change_octave(-1);
    ImGui::EndDisabled();

    ImGui::SameLine();
    ImGui::Text("%+d", s.octave_shift);                        // +0, +1, -2 ...
    ImGui::SameLine();

    ImGui::BeginDisabled(s.octave_shift >= 5);
    if (ImGui::Button("+", ImVec2(bw, 0))) s.change_octave(+1);
    ImGui::EndDisabled();

    ImGui::SameLine();
    ImGui::TextDisabled("(lowest key: C%d)", 4 + s.octave_shift);   // base_note 60 is C4

    // ---- Hide Piano ----
    const float tog_w = std::max(ImGui::CalcTextSize("Hide").x, ImGui::CalcTextSize("Show").x) + pad;
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - tog_w));
    if (ImGui::Button(s.show_piano ? "Hide###pianotoggle" : "Show###pianotoggle", ImVec2(tog_w, 0))) {
        s.show_piano = !s.show_piano;
        if (s.show_piano) s.piano_recenter = 3;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show or hide the piano.");

    // ---- Piano ----
    if (show_piano) draw_piano(s, keys_h);

    // ---- Footer ----
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s", s.status.c_str());

    // ---- Panic (right side) ----
    const float panic_w = ImGui::CalcTextSize("Panic").x + pad;

    ImGui::SameLine(0.0f, 0.0f);
    float availWidth = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + availWidth - panic_w);

    if (ImGui::Button("Panic", ImVec2(panic_w, 0)))
        s.panic();

    ImGui::Separator();
    char dsp[32];
    std::snprintf(dsp, sizeof(dsp), "DSP %.0f%%", g_dsp_load.load() * 100.0f);
    ImGui::ProgressBar(g_dsp_load, ImVec2(-FLT_MIN, 0), dsp);
    ImGui::TextDisabled("Held notes: %d |", (int)s.held.size());
    ImGui::SameLine();
    ImGui::TextDisabled("Velocity: %d |", s.last_velocity);
    ImGui::SameLine();
    ImGui::TextDisabled("CPU: %.1f%% |", st.cpu_percent);
    ImGui::SameLine();
    ImGui::TextDisabled("Memory: %.1f MB", st.rss_mb);

    ImGui::End();
}
