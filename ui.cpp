#include "ui.h"

#include "audio.h"
#include "piano.h"
#include "synth.h"
#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <string>

// Double-click on the slider just drawn = reset it (re-applied every frame while the button is held).
static bool double_click_reset(bool& pending) {
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) pending = true;
    if (!pending) return false;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) pending = false;
    return true;
}

void draw_ui(Synth& s, const Stats& st) {
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("ASS", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);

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

        bool mono = g_mono.load();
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
            ImGui::SetTooltip("Mono: both speakers get the same signal (pan is ignored).\nStereo: pan places each channel between left and right.");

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
