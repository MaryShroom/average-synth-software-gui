#include <algorithm>
#include "imgui_internal.h"
#include <vector>
#include <string>
#include "ui_internal.h"
#include <cstdio>
#include "audiorec.h"
#include "soundfonts.h"

// Picks a theme and says so in a pop-up note (and says when its font is not installed: the automatic font is used then)
static void pick_theme(const std::string& n) {
    namespace th = theme;
    th::select(n);  g_prefs.theme = th::g_current;
    bool missing = false;
    if (!th::g_theme.font.empty()) {
        missing = true;
        for (const UiFontEntry& e : ui_font_list()) if (e.file == th::g_theme.font) { missing = false;  break; }
    }
    if (missing) ui_toast("Theme \"" + n + "\" loaded, but its font (" + th::g_theme.font + ") is not installed: the automatic font is used", true);
    else         ui_toast("Theme \"" + n + "\" loaded", false);
}

void soundfont_dirs_edit_begin() {
    if (!g_prefs.sf_custom) { g_prefs.sf_dirs = default_soundfont_dirs();  g_prefs.sf_custom = true; }
}

void soundfonts_rescan(Synth& s) {
    if (s.pending_font >= 0) return;                                          // a font is being loaded: not now
    fs::path cur;
    if (s.font_index >= 0 && s.font_index < (int)s.fonts.size()) cur = s.fonts[(size_t)s.font_index];
    s.fonts = find_soundfonts();
    if (s.fonts.empty()) { const fs::path fb = find_default_soundfont();  if (!fb.empty()) s.fonts.push_back(fb); }
    s.font_index = -1;
    std::error_code ec;
    for (size_t i = 0; i < s.fonts.size(); ++i) if (!cur.empty() && fs::equivalent(s.fonts[i], cur, ec)) { s.font_index = (int)i;  break; }
    if (s.font_index < 0 && !cur.empty()) { s.fonts.push_back(cur);  s.font_index = (int)s.fonts.size() - 1; }      // the loaded font stays in the list
}

// ---- the look of the settings pages: every section is a card (a shaded box with a title), the labels of a row share one column, and the long
// explanations are folded into a "?" at the top right of the card (hover it); the first sentence of each stays visible under the setting.
namespace {
struct Card {
    bool open = false;
    ImDrawListSplitter sp;
    ImVec2 p0{};
    float w = 0.0f, pad = 10.0f;
    std::vector<std::string> notes;              // the full text of the notes of this card
    std::string title;
    float title_h = 0.0f, saved_max_x = 0.0f;
} g_card;
constexpr float CARD_MAX_W = 720.0f;

float label_col() { return ImGui::CalcTextSize("Latency compensation:").x + 14.0f; }

void card_end() {
    if (!g_card.open) return;
    Card& c = g_card;
    ImGui::PopTextWrapPos();
    ImGui::GetCurrentWindow()->WorkRect.Max.x = c.saved_max_x;
    ImGui::Unindent(c.pad);
    ImGui::Dummy(ImVec2(0.0f, c.pad - ImGui::GetStyle().ItemSpacing.y > 0.0f ? c.pad - ImGui::GetStyle().ItemSpacing.y : 0.0f));
    const ImVec2 save = ImGui::GetCursorScreenPos();
    const ImVec2 p1(c.p0.x + c.w, save.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    c.sp.SetCurrentChannel(dl, 0);
    dl->AddRectFilled(c.p0, p1, ImGui::GetColorU32(ImGuiCol_FrameBg, 0.28f), 6.0f);
    dl->AddRect(c.p0, p1, ImGui::GetColorU32(ImGuiCol_Border, 0.55f), 6.0f);
    c.sp.SetCurrentChannel(dl, 1);
    // title: bright, with a thin line under it
    const float ty = c.p0.y + c.pad * 0.6f;
    dl->AddText(ImVec2(c.p0.x + c.pad, ty), ImGui::GetColorU32(ImGuiCol_Text), c.title.c_str());
    dl->AddLine(ImVec2(c.p0.x + c.pad, ty + c.title_h + 3.0f), ImVec2(p1.x - c.pad, ty + c.title_h + 3.0f), ImGui::GetColorU32(ImGuiCol_Border, 0.8f));
    if (!c.notes.empty()) {                                                                      // the "?" with all the explanations of this card
        const char* q = "(?)";
        const ImVec2 qs = ImGui::CalcTextSize(q);
        const ImVec2 qp(p1.x - c.pad - qs.x, ty);
        ImGui::SetCursorScreenPos(qp);
        ImGui::PushID(c.title.c_str());
        ImGui::InvisibleButton("##why", qs);
        ImGui::PopID();
        const bool hov = ImGui::IsItemHovered();
        dl->AddText(qp, ImGui::GetColorU32(hov ? ImGuiCol_Text : ImGuiCol_TextDisabled), q);
        if (hov && ImGui::BeginTooltip()) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
            for (size_t i = 0; i < c.notes.size(); ++i) { if (i) ImGui::Spacing();  ImGui::TextUnformatted(c.notes[i].c_str()); }
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        ImGui::SetCursorScreenPos(save);
    }
    c.sp.Merge(dl);
    c.open = false;
    c.notes.clear();
    ImGui::Dummy(ImVec2(0.0f, 8.0f));
}

void card_begin(const char* title) {
    card_end();
    Card& c = g_card;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    c.w = std::min(ImGui::GetContentRegionAvail().x, CARD_MAX_W);
    c.p0 = ImGui::GetCursorScreenPos();
    c.title = title;
    c.title_h = ImGui::GetTextLineHeight();
    c.sp.Split(dl, 2);
    c.sp.SetCurrentChannel(dl, 1);
    c.open = true;
    ImGui::Dummy(ImVec2(0.0f, c.pad * 0.6f + c.title_h + 3.0f + 8.0f - ImGui::GetStyle().ItemSpacing.y));      // room for the title row
    ImGui::Indent(c.pad);
    c.saved_max_x = ImGui::GetCurrentWindow()->WorkRect.Max.x;                                   // full-width items (headers, bars) and the free width end at the card's inner edge
    ImGui::GetCurrentWindow()->WorkRect.Max.x = std::min(c.saved_max_x, c.p0.x + c.w - c.pad);
    const float wrap = ImGui::GetCursorPos().x + (c.w - 2.0f * c.pad);
    ImGui::PushTextWrapPos(wrap);
}

float card_inner_w() { return g_card.open ? g_card.w - 2.0f * g_card.pad : std::max(100.0f, ImGui::GetContentRegionAvail().x); }

void row_label(const char* text) {                                                              // a label at the left of a row: the controls start in one column
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text);
    const float colx = ImGui::GetCursorScreenPos().x + label_col();                              // (the cursor is at the left edge of the row here)
    ImGui::SameLine();
    const ImVec2 cp = ImGui::GetCursorScreenPos();
    const float lx = cp.x - ImGui::CalcTextSize(text).x - ImGui::GetStyle().ItemSpacing.x;       // the left edge of the label
    const float want = lx + label_col();
    (void)colx;
    if (want > cp.x) ImGui::SetCursorScreenPos(ImVec2(want, cp.y));
}
}   // namespace

void settings_note(const char* text) {                                                          // an explanation of a setting: its first sentence under it, all of it behind the card's "?"
    if (!g_card.open) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", text);
        ImGui::PopStyleColor();
        return;
    }
    std::string full(text), first = full;
    size_t cut = std::string::npos;
    int depth = 0;
    for (size_t i = 0; i + 1 < full.size(); ++i) {                                               // the first sentence: up to ". " outside brackets, or a blank line
        if (full[i] == '(') ++depth; else if (full[i] == ')') depth = std::max(0, depth - 1);
        if (depth == 0 && ((full[i] == '.' && full[i + 1] == ' ') || (full[i] == '\n' && full[i + 1] == '\n'))) { cut = i + (full[i] == '.' ? 1 : 0);  break; }
    }
    if (cut != std::string::npos && cut < 40) {                                                  // a very short first sentence says nothing: take the next one too
        for (size_t i = cut + 1; i + 1 < full.size(); ++i) if (full[i] == '.' && full[i + 1] == ' ') { cut = i + 1;  break; }
    }
    if (cut != std::string::npos) first = full.substr(0, cut);
    bool shortened = cut != std::string::npos;
    if (first.size() > 150) { size_t sp = first.rfind(' ', 150);  first = first.substr(0, sp == std::string::npos ? 150 : sp) + "...";  shortened = true; }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", first.c_str());
    ImGui::PopStyleColor();
    if (shortened) g_card.notes.push_back(full);
}

static void draw_settings_sections(Synth& s, const int grp) {
    g_card.open = false;
    // ---- Recording
    if (grp == 2) {
    card_begin("Recording");
    int ms = g_latency_ms.load();
    row_label("Latency compensation:");
    if (slider_int_steps("latency", &ms, 0, 250, "%d ms", 180.0f)) g_latency_ms = ms;
    settings_note("What you hear is a little later than the song clock, so notes you play along to the metronome or "
    "to earlier takes are recorded a bit late. This moves recorded notes earlier by that amount.\n\n"
    "To tune it: record a part, then record a second part on the same notes while the first plays back. "
    "In the Piano Roll the two should start together. If the new notes sit late, raise the value; "
    "if they sit early, lower it. The starting value is the audio buffer size, but PipeWire or "
    "PulseAudio often add more.\n\nThe - and + buttons change it by one (hold to repeat); Ctrl+click on the slider types a number.");
    }

    // ---- Graphics
    if (grp == 1) {
    card_begin("Graphics");
    {
        row_label("Render driver:");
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
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(TC(PAD_WARN)));
            ImGui::TextUnformatted("Restart the program to use the new driver.");
            ImGui::PopStyleColor();
        } else if (g_prefs.render_driver == "auto" && g_render_active == "software") {
            ImGui::TextDisabled("Auto ended up on the software renderer: no GPU driver could start.");
        }
        {   // what the renderer really is: hardware or CPU, the GPU's name, V-sync, the largest texture
            const bool slow = g_render_active == "software" || g_render_cpu_gl || (!g_render_active.empty() && !g_render_accel);
            std::string line = slow ? "Drawing on the CPU (slow)" : "Drawing on the GPU";
            if (!g_render_gpu.empty()) line += ": " + g_render_gpu;
            line += g_render_vsync ? "  |  V-sync on" : "  |  V-sync off";
            if (g_render_maxtex > 0) line += "  |  largest texture " + std::to_string(g_render_maxtex) + " px";
            if (slow) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(TC(PAD_WARN)));
                ImGui::TextUnformatted(line.c_str());
                ImGui::PopStyleColor();
                ImGui::TextDisabled("The CPU draws every frame, which costs a lot at a high frame rate and can cause audio stalls. Try another driver above, install the");
                ImGui::TextDisabled("graphics driver for your GPU (Mesa / the vendor's driver), or turn on Power save. In a virtual machine this is usually all there is.");
            } else ImGui::TextDisabled("%s", line.c_str());
        }
        {
            if (g_tiling_wm) {
                ImGui::TextDisabled("A tiling window manager was found: the window manager's own frame is used.");
            } else {
            bool nat = g_prefs.native_frame;
            if (CheckBox("Native window frame", &nat)) g_prefs.native_frame = nat;
            settings_note("On: the window manager's own title bar. Off (the default): the program draws its own title bar (with the render driver, FPS, help and the "
                          "Minimize / Maximize / Close buttons) in a window without a frame. Drag the bar to move the window, the outer edges to resize it. "
                          "It takes effect at once. Some window managers (and Wayland compositors) don't move or resize a frameless window, and there are no snap or shadow effects: "
                          "switch it on here if that happens (Esc, or the Close button, still close the program). "
                          "If the window can't be reached at all, set native_frame 1 in settings.conf.");
            }
        }
        {
            static const int   SCALES[]      = { 0, 75, 90, 100, 110, 125, 150, 175, 200 };
            static const char* SCALE_NAMES[] = { "Auto (display DPI)", "75%", "90%", "100%", "110%", "125%", "150%", "175%", "200%" };
            int si = 3;
            for (int i = 0; i < 9; ++i) if (SCALES[i] == g_prefs.ui_scale) si = i;
            row_label("UI scale:");
            ImGui::SetNextItemWidth(220.0f);
            if (ImGui::Combo("##uiscale", &si, SCALE_NAMES, 9)) g_prefs.ui_scale = SCALES[si];
            settings_note("Makes the whole window larger or smaller (for a high-resolution or a small screen). It takes effect at once; "
                          "Auto follows the display's DPI. The smallest window size grows with it.");
        }
        {
            const bool have = ui_font_available();
            bool sm = g_prefs.smooth_text && have;
            ImGui::BeginDisabled(!have);
            if (CheckBox("Smooth text", &sm)) g_prefs.smooth_text = sm;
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
    }

    // ---- Refresh rate
    if (grp == 1) {
    card_begin("Refresh rate");
    {
        static const char* RATES[] = { "30 fps", "60 fps", "Unlimited" };
        row_label("Frame rate limit:");
        ImGui::SetNextItemWidth(120.0f);
        ImGui::Combo("##fpscap", &g_prefs.fps_mode, RATES, 3);
        ImGui::SameLine(0.0f, 20.0f);
        CheckBox("V-sync", &g_prefs.vsync);
        ImGui::SameLine(0.0f, 20.0f);
        CheckBox("Power save", &g_prefs.power_save);
        settings_note("How often the window is redrawn while something is happening (playing, moving a control, the meters moving). Unlimited has no cap: it draws as fast as the "
                      "computer allows, which keeps one CPU core busy and is only useful for measuring. V-sync makes each frame wait for the display's refresh, which avoids tearing; "
                      "with it on, the display's rate (for example 144 Hz) is the highest you get, and the limit above still applies. Power save (on by default): when nothing "
                      "is happening the window is redrawn only 10 times a second; off = it keeps drawing at the frame rate limit all the time, which uses more CPU. "
                      "The audio is not affected by any of these.");
        ImGui::AlignTextToFramePadding();
        CheckBox("Keep CPU awake", &g_prefs.keep_awake);
        ImGui::SameLine(0.0f, 20.0f);
        ImGui::BeginDisabled(!g_prefs.keep_awake);
        ImGui::Text("Busy:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(140.0f);
        ImGui::SliderInt("##awakeduty", &g_prefs.keep_awake_duty, 10, 100, "%d %%");
        ImGui::SameLine(0.0f, 20.0f);
        ImGui::Text("Cores:");
        ImGui::SameLine();
        {
            static const int CHOICES[] = { 1, 2, 4, 0 };
            static const char* NAMES[] = { "1", "2", "4", "All" };
            int ci = 0;
            for (int k = 0; k < 4; ++k) if (CHOICES[k] == g_prefs.keep_awake_cores) ci = k;
            ImGui::SetNextItemWidth(70.0f);
            if (ImGui::Combo("##awakecores", &ci, NAMES, 4)) g_prefs.keep_awake_cores = CHOICES[ci];
        }
        ImGui::EndDisabled();
        settings_note("Off by default. A helper thread, at the lowest priority so it never takes time from the sound or the window, keeps a core busy for the share of the time set "
                      "by Busy, so the processor does not clock that core down while the program idles. Cores: how many helper threads; All = one on every core, each kept on its own. "
                      "It only helps part of the way and costs power (Busy x Cores is the load): Linux sets the clock of a core from how busy it is, so a core that is busy 50 % of "
                      "the time runs at about half speed, and only close to 100 % gets full speed. On the test computer (4 cores, schedutil) the stalls in one song went from 988 to "
                      "364 at 50 % and 191 at 100 %, with the governor on performance it was 20 without any helper. Prefer the governor below if you can.");
        {   // what the Linux CPU governor is (cpu0 is enough): schedutil / powersave / ondemand clock the cores down; performance does not
            static std::string gov;  static double next = 0.0;
            const double now = ImGui::GetTime();
            if (now >= next) {
                next = now + 3.0;  gov.clear();
                if (FILE* f = std::fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", "r")) {
                    char b[64] = {};
                    if (std::fgets(b, sizeof b, f)) gov = b;
                    std::fclose(f);
                    while (!gov.empty() && (gov.back() == '\n' || gov.back() == ' ')) gov.pop_back();
                }
            }
            if (!gov.empty()) {
                ImGui::AlignTextToFramePadding();
                if (gov == "performance") ImGui::TextDisabled("CPU governor: performance (the cores stay at full speed)");
                else {
                    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(TC(PAD_ERR)), "CPU governor: %s", gov.c_str());
                    ImGui::SameLine();
                    const char* cmd = "echo performance | sudo tee /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor";
                    if (ImGui::Button("Copy command for performance")) SDL_SetClipboardText(cmd);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n\nPaste it into a terminal. It lasts until the next restart; to go back: the same with schedutil.", cmd);
                    settings_note("This governor lowers the speed of cores that look idle, and the sound can wake up late on a slow core (stalls, rarely crackle). Setting the governor to "
                                  "performance keeps every core at full speed (more power and heat when idle, mostly on laptops). It is a system setting, so the program only shows the command.");
                }
            }
        }
    }
    }

    // ---- Playback view
    if (grp == 0) {
    card_begin("Playback view");
    {
        static const char* NAMES[] = { "Page", "Smooth", "Off" };
        row_label("Playhead follow:");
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
    }

    // ---- Mixer
    if (grp == 4) {
    card_begin("Mixer");
    {
        row_label("Bend / mod control:");
        ImGui::SetNextItemWidth(190.0f);
        ImGui::Combo("##bmtype", &g_prefs.bm_type, bm_type_names(), BM_TYPES);
        settings_note("How the pitch bend and modulation are controlled on the Mixer strips. Pad: bend sideways: a pad, bend left / right, modulation up. "
                      "Pad: bend up/down: bend up / down, modulation left / right. Sliders: upright: two upright bars, B = bend (the middle line is 0) and M = modulation. "
                      "Sliders: flat: the same two bars lying down. The bend springs back when you let go; the Bend lock button under the control keeps it where it is "
                      "(it can still be moved). Modulation always stays.");
    }
    }

    // ---- Metronome
    if (grp == 0) {
    card_begin("Metronome");
    float mv = g_metro_vol.load() * 100.0f;
    row_label("Metronome volume:");
    ImGui::SetNextItemWidth(180.0f);
    if (ImGui::SliderFloat("##metvol", &mv, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) g_metro_vol = mv / 100.0f;
    {
        static const char* SOUNDS[] = { "Beep", "Wood block", "Click", "Hi-hat" };
        row_label("Metronome sound:");
        ImGui::SetNextItemWidth(140.0f);
        int ms = g_metro_sound.load();
        if (ImGui::Combo("##metsound", &ms, SOUNDS, 4)) { g_metro_sound = ms;  g_prefs.metro_sound = ms; }
    }
    settings_note("The metronome ignores the master volume and Mute, so you can record silently to the click. The first beat of the bar is accented "
                  "(higher, or louder, depending on the sound). Change the sound while it plays to hear it.");
    }

    // ---- Startup and autosave
    if (grp == 0) {
    card_begin("Startup and autosave");
    {
        row_label("Octave at start:");
        ImGui::SetNextItemWidth(110.0f);
        ImGui::SliderInt("##octstart", &g_prefs.octave_start, -5, 5, "%+d", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        if (ImGui::Button("Use current")) g_prefs.octave_start = s.octave_shift;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Take the octave the keyboard is on now (Z / X change it).");

        static const int   SECS[]  = { 0, 10, 30, 60, 300, 600 };
        static const char* NAMES[] = { "Off", "10 seconds", "30 seconds", "1 minute", "5 minutes", "10 minutes" };
        int ai = 2;
        for (int i = 0; i < 6; ++i) if (SECS[i] == g_prefs.autosave_secs) ai = i;
        row_label("Autosave every:");
        ImGui::SetNextItemWidth(140.0f);
        if (ImGui::Combo("##autosave", &ai, NAMES, 6)) g_prefs.autosave_secs = SECS[ai];
        settings_note("Octave at start: the octave the computer keyboard plays when the program starts (0 = the default; each step is one octave). "
                      "Autosave: how often unsaved work is written to the hidden recovery file, which the next start offers back if the program died. "
                      "It only writes when something changed, never while playing or recording. Off = no recovery file (Save still works as always).");
    }
    }

    // ---- Interface
    if (grp == 0) {
    card_begin("Interface");
    {
        static const char* TABS[] = { "Channels", "Mixer", "Effects", "Rack", "Piano Roll", "Control", "Notes", "Pads", "Project", "Settings", "Audio", "Sampler", "Equalizer" };
        row_label("Start with tab:");
        ImGui::SetNextItemWidth(140.0f);
        ImGui::Combo("##starttab", &g_prefs.start_tab, TABS, 13);
        ImGui::SameLine(0.0f, 20.0f);
        CheckBox("Reopen the last project", &g_prefs.reopen_last);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("At start, open the project that was open when the program was closed (if its file is still there).");

        row_label("Knob size:");
        ImGui::SetNextItemWidth(160.0f);
        ImGui::SliderInt("##knobsz", &g_prefs.knob_scale, 75, 150, "%d%%", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        if (ImGui::Button("100%##knobsz")) g_prefs.knob_scale = 100;
        row_label("Tabs show:");
        ImGui::SetNextItemWidth(220.0f);
        {
            static const char* TS[] = { "Names", "Icons", "Icons and names", "Icons, name on the open tab" };
            if (ImGui::BeginCombo("##tabstyle", TS[std::clamp(g_prefs.tab_style, 0, 3)])) {
                for (int i = 0; i < 4; ++i) if (ImGui::Selectable(TS[i], i == g_prefs.tab_style)) g_prefs.tab_style = i;
                ImGui::EndCombo();
            }
        }
        ImGui::SameLine();
        ImGui::TextDisabled("(Icons: the name shows when the pointer rests on a tab)");
        CheckBox("Knobs as an image (icons/knob.svg)", &g_prefs.knob_image);
        ImGui::SameLine();
        ImGui::TextDisabled("(off: the ring with a live arc, costs more to draw)");

        CheckBox("Seeker", &g_prefs.show_seeker);
        ImGui::SameLine(0.0f, 20.0f);
        ImGui::AlignTextToFramePadding();  ImGui::Text("Thickness:");  ImGui::SameLine();
        ImGui::SetNextItemWidth(100.0f);
        static const char* SIZES[] = { "Thin", "Normal", "Thick" };
        ImGui::Combo("##seeksize", &g_prefs.seeker_size, SIZES, 3);
        ImGui::SameLine(0.0f, 20.0f);
        ImGui::AlignTextToFramePadding();  ImGui::Text("Snaps to:");  ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        static const char* SNAPS[] = { "Anywhere", "Beat", "Bar", "Ruler snap" };
        ImGui::Combo("##seeksnap", &g_prefs.seeker_snap, SNAPS, 4);
        settings_note("Start with tab: the tab the program opens on. Reopen the last project: at start the project that was open at the last exit comes back (a leftover autosave is offered first, as always). "
                      "Knob size: the knobs in the Mixer strips (as far as the strip is wide) and the Effects tab. "
                      "Seeker: the position bar under the time next to Play; its thickness, and where a click or drag on it lands (anywhere, the nearest beat or bar, or the Ruler snap of the Channels tab).");
    }
    }

    // ---- Theme
    if (grp == 1) {
    card_begin("Theme");
    {
        namespace th = theme;
        const bool edited = th::g_theme != th::g_saved;
        static std::vector<std::string> mine;                              // the saved themes, read again when this section is opened and after a save / delete
        static bool mine_ok = false;
        if (!mine_ok || g_theme_list_dirty) { mine = th::user_names();  mine_ok = true;  g_theme_list_dirty = false; }
        static char name_buf[64] = "";
        static bool armed = false;                                         // Delete was clicked once
        static std::string last_cur;
        if (last_cur != th::g_current) { last_cur = th::g_current;  armed = false;  std::snprintf(name_buf, sizeof name_buf, "%s", th::is_builtin(th::g_current) ? "My theme" : th::g_current.c_str()); }
        row_label("Theme:");
        ImGui::SetNextItemWidth(200.0f);
        const std::string cur = th::g_current + (edited ? " (edited)" : "");
        if (ImGui::BeginCombo("##theme", cur.c_str())) {
            for (const std::string& n : th::builtin_names())
                if (ImGui::Selectable(n.c_str(), n == th::g_current && !edited)) { pick_theme(n); }
            if (!mine.empty()) { ImGui::Separator();  ImGui::TextDisabled("Saved themes"); }
            for (const std::string& n : mine) {
                ImGui::PushID(n.c_str());
                if (ImGui::Selectable(n.c_str(), n == th::g_current && !edited)) { pick_theme(n); }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pick a theme: it applies at once.");
        if (edited) {
            ImGui::SameLine();
            if (ImGui::Button("Revert")) { th::select(th::g_current);  ui_toast("Theme \"" + th::g_current + "\": the changes were thrown away", false); }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Throw the colour changes away and go back to the theme as it is saved.");
        }
        row_label("Save as:");
        ImGui::SetNextItemWidth(200.0f);
        ImGui::InputText("##themename", name_buf, sizeof name_buf);
        ImGui::SameLine();
        const std::string clean = th::clean_name(name_buf);
        const bool can_save = !clean.empty() && !th::is_builtin(clean);
        if (!can_save) ImGui::BeginDisabled();
        if (ImGui::Button("Save")) {
            th::Theme t = th::g_theme;  t.name = clean;
            if (th::write_file(th::dir() / (clean + th::EXT), t)) {
                th::g_theme.name = clean;  th::g_saved = th::g_theme;  th::g_current = clean;  g_prefs.theme = clean;
                mine = th::user_names();
                ui_toast("Theme saved: " + clean);
            } else ui_toast("Could not save the theme", true);
        }
        if (!can_save) ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip(th::is_builtin(clean) ? "The built in themes keep their names: pick another name." : "Save the colours under this name (an old theme with the same name is replaced).");
        const bool is_mine = !th::is_builtin(th::g_current);
        if (is_mine) {
            ImGui::SameLine();
            if (ImGui::Button(armed ? "Click again to delete" : "Delete")) {
                if (armed) {
                    std::error_code ec;
                    fs::remove(th::dir() / (th::g_current + th::EXT), ec);
                    mine = th::user_names();
                    th::select("Dark");  g_prefs.theme = "Dark";
                    armed = false;
                } else armed = true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Delete the saved theme file of this theme.");
        }
        {
            row_label("Share:");
            if (ImGui::Button("Import...")) {
                if (g_eq_io_dir.empty()) { const char* h = std::getenv("HOME");  g_eq_io_dir = h && *h ? fs::path(h) : fs::path("."); }
                open_browser(fb_theme_import, "Import a theme file", th::EXT, g_eq_io_dir);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Add a theme file (.theme) someone sent you: it is saved in your themes and loaded at once.");
            ImGui::SameLine();
            if (ImGui::Button("Export...")) {
                if (g_eq_io_dir.empty()) { const char* h = std::getenv("HOME");  g_eq_io_dir = h && *h ? fs::path(h) : fs::path("."); }
                std::string nm = th::clean_name(th::g_current);  if (nm.empty()) nm = "My theme";
                open_browser(fb_theme_export, "Export the theme as a file", th::EXT, g_eq_io_dir, nm + th::EXT);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Write the theme as it is now (with the colour changes you have not saved) to a .theme file you can send to someone.");
        }
        {
            row_label("Font:");
            ImGui::SetNextItemWidth(260.0f);
            const auto& fonts = ui_font_list();
            std::string shown = "Automatic";
            if (!th::g_theme.font.empty()) {
                shown = th::g_theme.font;
                for (const UiFontEntry& e : fonts) if (e.file == th::g_theme.font) { shown = e.label;  break; }
            }
            if (ImGui::BeginCombo("##themefont", shown.c_str())) {
                static ImGuiTextFilter filt;
                if (ImGui::IsWindowAppearing()) { filt.Clear();  ImGui::SetKeyboardFocusHere(); }
                filt.Draw("##fontfilt", -FLT_MIN);
                if (filt.PassFilter("Automatic") && ImGui::Selectable("Automatic", th::g_theme.font.empty())) { th::g_theme.font.clear();  th::touch(); }
                for (const UiFontEntry& e : fonts) {
                    if (!filt.PassFilter(e.label.c_str())) continue;
                    const std::string lab = e.label + (e.mine ? "  (yours)" : "");
                    if (ImGui::Selectable(lab.c_str(), th::g_theme.font == e.file)) { th::g_theme.font = e.file;  th::touch(); }
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            if (ImGui::Button("Add font file...")) ui_font_browser_open();
            if (th::g_theme.font != th::g_saved.font) { ImGui::SameLine();  if (ImGui::SmallButton("Undo##font")) { th::g_theme.font = th::g_saved.font;  th::touch(); } }
            if (!th::g_theme.font.empty() && ui_font_want_missing()) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(TC(PAD_WARN)), "This font was not found or can't be read: the automatic font is used.");
            else if (!ui_font_in_use_name().empty()) ImGui::TextDisabled("(using %s)", ui_font_in_use_name().c_str());
            else ImGui::TextDisabled("(Smooth text is off or no font was found: the built-in font is used)");
        }
        {   // the text size of this theme: the slider only picks a value, Apply uses it (the layout changes with the size, which would move the slider under the mouse)
            static int pend = -1, seen = -1;
            if (seen != th::g_theme.font_px) { seen = th::g_theme.font_px;  pend = seen; }   // another theme, Undo, a loaded file
            const bool smooth_on = !ui_font_in_use_name().empty();
            row_label("Text size:");
            ImGui::BeginDisabled(!smooth_on);
            ImGui::SetNextItemWidth(160.0f);
            ImGui::SliderInt("##fontpx", &pend, 9, 22, "%d px");
            ImGui::SameLine();
            ImGui::BeginDisabled(pend == th::g_theme.font_px);
            if (ImGui::Button("Apply##fontpx")) { th::g_theme.font_px = pend;  th::touch(); }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Reset##fontpx")) pend = 13;
            if (th::g_theme.font_px != th::g_saved.font_px) { ImGui::SameLine();  if (ImGui::SmallButton("Undo##fontpx")) { th::g_theme.font_px = th::g_saved.font_px;  th::touch(); } }
            ImGui::EndDisabled();
            ImGui::TextDisabled("(now %d px; 13 px is the original size. Monospace fonts usually look big: try 11 px)", th::g_theme.font_px);
            settings_note("The size of the text of this theme at 100% UI scale. The rows and buttons grow and shrink with it, so the size is only used when you press Apply. "
                          "It applies to the smooth text only; the built-in pixel font has one size. Use UI scale to make the whole window larger.");
        }
        if (ImGui::CollapsingHeader("Colours")) {
            ImGui::TextDisabled("Click a colour to change it. Changes apply at once; use Save to keep them as a theme of your own.");
            for (int g = 0; g < th::GROUP_COUNT; ++g) {
                ImGui::PushID(g);
                if (ImGui::TreeNode(th::GROUP_NAMES[g])) {
                    for (int i = 0; i < th::COUNT; ++i) {
                        if (th::defs()[i].group != g) continue;
                        ImGui::PushID(i);
                        ImVec4 v = ImGui::ColorConvertU32ToFloat4(th::g_theme.c[i]);
                        if (ImGui::ColorEdit4("##c", &v.x, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf)) {
                            th::g_theme.c[i] = ImGui::ColorConvertFloat4ToU32(v);
                            th::touch();
                        }
                        ImGui::SameLine();
                        ImGui::TextUnformatted(th::defs()[i].label);
                        if (th::g_theme.c[i] != th::g_saved.c[i]) {
                            ImGui::SameLine();
                            if (ImGui::SmallButton("Undo")) { th::g_theme.c[i] = th::g_saved.c[i];  th::touch(); }
                        }
                        ImGui::PopID();
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
        }
        settings_note(("Theme: the font and the colours of the whole program: the interface, the title bar, the piano keyboard, the piano roll and Control tab, the ruler, the Channels tab and the colour of each channel. "
                      "Dark is the original look. Your own themes are saved as files in " + th::dir().string() + std::string(" (a .theme file copied there shows up in the list). Export writes the theme as one file to send to someone, and Import adds such a file to your themes. ") +
                      "Colours you change and do not save are kept for the next start.").c_str());
    }
    }

    // ---- Note names
    if (grp == 1) {
    card_begin("Note names");
    {
        notenames::Naming& nm = notenames::g_naming;
        static const char* STYLES[] = { "Letters (C4)", "Solfege (Do4)", "MIDI number (60)" };
        static const char* MIDDLE[] = { "C3", "C4", "C5" };
        static const char* ACCS[]   = { "Sharps (C#)", "Flats (Db)", "By the song's key" };
        row_label("Style:");
        ImGui::SetNextItemWidth(150.0f);
        if (ImGui::Combo("##nnstyle", &nm.style, STYLES, 3)) notenames::touch();
        ImGui::BeginDisabled(nm.style == notenames::NUMBER);
        ImGui::SameLine(0.0f, 20.0f);
        ImGui::AlignTextToFramePadding();  ImGui::Text("Middle C is:");  ImGui::SameLine();
        ImGui::SetNextItemWidth(70.0f);
        int mi = nm.middle_c - 3;
        if (ImGui::Combo("##nnmid", &mi, MIDDLE, 3)) { nm.middle_c = mi + 3;  notenames::touch(); }
        row_label("Black keys:");
        ImGui::SetNextItemWidth(170.0f);
        if (ImGui::Combo("##nnacc", &nm.acc, ACCS, 3)) notenames::touch();
        ImGui::EndDisabled();
        ImGui::SameLine(0.0f, 20.0f);
        ImGui::TextDisabled("e.g. %s  %s  %s", notenames::pitch(60).c_str(), notenames::pitch(61).c_str(), notenames::pitch(70).c_str());
        {
            static const char* LABELS[] = { "Only C", "All notes", "White keys", "Black keys" };
            row_label("Piano roll shows names of:");
            ImGui::SetNextItemWidth(130.0f);
            ImGui::Combo("##rolllabels", &g_prefs.roll_labels, LABELS, 4);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Which keys of the Piano Roll's keyboard (left edge) carry their note name.\nA note with your own name always shows it. Rows too thin for text show only the C.");
        }

        // custom names: one list kept in the project, one default list in the app that a project without its own list uses
        static int target = 0;                                           // 0 = this project, 1 = app default
        notenames::CustomMap& map = target == 0 ? notenames::g_proj : notenames::g_app;
        ImGui::Spacing();
        row_label("Own names for:");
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
        if (!map.empty() && ImGui::BeginChild("##cnames", ImVec2(card_inner_w(), row_h * (float)shown + ImGui::GetStyle().WindowPadding.y * 2.0f), ImGuiChildFlags_Borders)) {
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
            row_label("Name another note:");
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
    }

    // ---- Audio recording (a first panel: the Mixer strips of Rec 1 and Rec 2 come next)
    if (grp == 2) {
    card_begin("Audio recording");
    {
        static std::string arm_err[2];
        const auto& devs = arec::devices();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", devs.empty() ? "No audio input found." : (std::to_string(devs.size()) + " input(s) found.").c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Refresh list##arec")) { arec::devices(true);  arec::programs(true); }
        for (int ch = 0; ch < arec::CHANNELS; ++ch) {
            ImGui::PushID(ch);
            arec::Chan& c = arec::g_chan[ch];
            ImGui::AlignTextToFramePadding();
            ImGui::Text("Rec %d input:", ch + 1);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(300.0f);
            const std::string cur = arec::input_name(ch);
            if (ImGui::BeginCombo("##in", cur.empty() ? "Default input" : arec::input_label(cur).c_str())) {
                if (ImGui::Selectable("Default input", cur.empty())) arec::set_input(ch, "");
                if (ImGui::Selectable("Program output (bounce)", cur == arec::BOUNCE_INPUT)) arec::set_input(ch, arec::BOUNCE_INPUT);
                for (const CaptureDevice& d : devs) {
                    const std::string lab = d.name + (d.is_monitor ? "  (sound of an output)" : "");
                    if (ImGui::Selectable(lab.c_str(), d.name == cur)) arec::set_input(ch, d.name);
                }
                ImGui::SeparatorText("Sound of one application");
                for (const CaptureProgram& pr : arec::programs()) {
                    const std::string nm2 = std::string(arec::APP_INPUT_PREFIX) + pr.key;
                    if (ImGui::Selectable((pr.label + (!pr.present ? "  (not playing now)" : pr.playing ? "" : "  (paused)")).c_str(), cur == nm2)) arec::set_input(ch, nm2);
                }
                if (std::none_of(arec::programs().begin(), arec::programs().end(), [](const CaptureProgram& q) { return q.present; })) {
                    if (!arec::programs_why().empty()) { ImGui::PushTextWrapPos(420.0f);  ImGui::TextDisabled("%s", arec::programs_why().c_str());  ImGui::PopTextWrapPos(); }
                    else ImGui::TextDisabled("No application is playing sound now (start it, then press Refresh list).");
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            bool armed = c.armed;
            if (CheckBox("Arm", &armed)) {
                std::string e;
                arm_err[ch].clear();
                if (!arec::arm(ch, armed, e)) { arm_err[ch] = e;  ui_toast(e, true); }
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open this input. While it is armed, Rec records it together with the MIDI recording.");
            if (c.armed) {
                ImGui::SameLine();
                ImGui::ProgressBar(std::min(1.0f, std::max(arec::peak(ch, 0), arec::peak(ch, 1))), ImVec2(120.0f, ImGui::GetFrameHeight() * 0.6f), "");
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%d take%s", (int)c.takes.size(), c.takes.size() == 1 ? "" : "s");
            if (!c.takes.empty() && !g_transport_running.load()) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Delete takes")) arec::delete_takes(ch);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove the takes of this channel from the project (the .wav files stay in the samples folder).");
            }
            if (!arm_err[ch].empty()) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(TC(PAD_WARN)), "%s", arm_err[ch].c_str());
            else if (c.armed) ImGui::TextDisabled("%s", arec::input_info(ch).c_str());
            ImGui::PopID();
        }
        {
            static const char* const FORMATS[] = { "16-bit", "24-bit", "32-bit float" };
            row_label("Take format:");
            ImGui::SetNextItemWidth(ImGui::CalcTextSize("32-bit float").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);
            ImGui::BeginDisabled(arec::recording());
            ImGui::Combo("##arecfmt", &g_prefs.arec_format, FORMATS, 3);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sample format of the .wav files of new takes (stereo).\n16-bit gets a little dither; 32-bit float keeps everything, also peaks above full scale (an effects chain such as Easy Effects can make them), the files are a third bigger than 24-bit.");
        }
        ImGui::SetNextItemWidth(160.0f);
        ImGui::SliderInt("Extra shift##arec", &g_prefs.arec_offset_ms, -250, 250, "%d ms");
        ImGui::SameLine();
        if (ImGui::SmallButton("Reset##arecoff")) g_prefs.arec_offset_ms = 0;
        ImGui::TextDisabled("A take is moved earlier by %d ms (output latency %d ms + the input's buffering + the extra shift).",
                            (int)std::lround(arec::compensation_ms(0)), g_latency_ms.load());
        settings_note("Arm a channel to open its input (a microphone, a line-in, or a \"sound of an output\" input that records another program's sound). "
                      "When you press Rec, the armed channels record together with the MIDI recording, into .wav files in the samples folder; when you stop, the takes join the song "
                      "and play with it (they are saved in the project, the files stay in the samples folder). Not while the loop is on. "
                      "Latency: the sound you record reaches the program a little late (the sound system's input buffer), and you also hear the song late (the output latency above, "
                      "under Recording), so a take is moved earlier by both. If takes still sit early or late, move them with Extra shift: a positive value moves later takes earlier.");
    }
    }

    // ---- MIDI keyboard
    if (grp == 4) {
    card_begin("MIDI keyboard");
    if (!midi_compiled()) {
        ImGui::TextWrapped("This build has no MIDI input. Install the ALSA development files (Debian / Ubuntu: libasound2-dev, Fedora: alsa-lib-devel, Arch: alsa-lib) and run cmake again.");
    } else {
        static std::vector<std::string> ports;
        static double last_scan = -10.0;
        const double now = ImGui::GetTime();
        if (now - last_scan > 1.0) { ports = midi_ports();  last_scan = now; }         // look again every second while this tab is open
        row_label("Device:");
        ImGui::SetNextItemWidth(std::min(360.0f, std::max(120.0f, ImGui::GetContentRegionAvail().x - 100.0f)));
        if (ImGui::BeginCombo("##mididev", midi_connected() ? midi_device_name().c_str() : "(none)")) {
            if (ImGui::Selectable("(none)", !midi_connected())) { midi_close();  g_prefs.midi_device.clear(); }
            for (const std::string& p : ports)
                if (ImGui::Selectable(p.c_str(), p == midi_device_name())) { if (midi_open(p)) g_prefs.midi_device = p; }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("Refresh")) { ports = midi_ports();  last_scan = now; }
        row_label("Second port:");
        ImGui::SetNextItemWidth(std::min(360.0f, std::max(120.0f, ImGui::GetContentRegionAvail().x - 100.0f)));
        if (ImGui::BeginCombo("##mididev2", midi_connected2() ? midi_device2_name().c_str() : "(none)")) {
            if (ImGui::Selectable("(none)", !midi_connected2())) { midi_close2();  g_prefs.midi_device2.clear(); }
            for (const std::string& p : ports)
                if (ImGui::Selectable(p.c_str(), p == midi_device2_name())) { if (midi_open2(p)) g_prefs.midi_device2 = p; }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Some controllers send their transport buttons and knob banks on a port of their own (the SMK-25: the port named SINCO, in Mackie Control language).\nThe messages of this port are only listed in the message log as \"Port 2\" for now; they play nothing.");
        if (midi_connected()) {
            int n_on = 0, n_off = 0;  midi_counts(n_on, n_off);
            ImGui::TextDisabled("Connected. Last message: %s", midi_last_message().empty() ? "none yet" : midi_last_message().c_str());
            int twice = 0, stray = 0;  midi_counts_odd(twice, stray);
            ImGui::TextDisabled("Keys pressed: %d, released: %d (pressed again without a release: %d, release without a press: %d)", n_on, n_off, twice, stray);
            CheckBox("Soft takeover", &g_prefs.midi_takeover);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("On: a knob or slider only moves a value once it reaches it (or passes it), so the value does not jump when the knob is somewhere else.\nIt lets go again when the value is changed another way (on screen, another control, another channel selected).\nNot used for the pitch bend, buttons and pedals.");
            CheckBox("Follow the MIDI channel", &g_prefs.midi_follow_ch);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off: every note you play sounds on the channel selected in the synth.\nOn: a note on MIDI channel 1 plays channel 1, MIDI channel 10 plays channel 10 (the drums), and so on. Use it when the keyboard changes channel with its own buttons.");
            {
                static const int   HS[] = { 0, 10, 20, 30, 60, 120 };
                static const char* HN[] = { "Never", "10 seconds", "20 seconds", "30 seconds", "1 minute", "2 minutes" };
                int cur = 0;  for (int i = 0; i < 6; ++i) if (HS[i] == g_prefs.midi_hold_max_s) cur = i;
                row_label("Let go of a held key after:");
                ImGui::SetNextItemWidth(130.0f);
                if (ImGui::BeginCombo("##midihold", HN[cur])) {
                    for (int i = 0; i < 6; ++i) if (ImGui::Selectable(HN[i], i == cur)) g_prefs.midi_hold_max_s = HS[i];
                    ImGui::EndCombo();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("For a keyboard that loses a key release when many keys come up at once: the note would keep sounding. With this on, a key held for longer than this is let go by itself.\nLeave it on Never if you hold notes for a long time (a drone on a pad or an organ).");
                if (midi_timed_out() > 0) ImGui::TextDisabled("Keys let go by this timeout since the last clear: %d", midi_timed_out());
            }
            if (midi_dropped() > 0) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f), "%d messages were lost (the message queue was full: the window stopped for a while)", midi_dropped());
            static bool show_log = false;
            CheckBox("Message log", &show_log);
            if (show_log) {
                ImGui::SameLine();
                if (ImGui::Button("Clear##midilog")) midi_log_clear();
                if (ImGui::BeginChild("##midilog", ImVec2(card_inner_w(), 150), ImGuiChildFlags_Borders)) {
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
        if (!midi_error().empty()) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(TC(PAD_ERR)), "%s", midi_error().c_str());

        // MIDI learn: which control of the keyboard moves which function
        ImGui::Spacing();
        ImGui::TextUnformatted("Controls (MIDI learn)");
        if (ImGui::BeginTable("##midimap", 4, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg, ImVec2(card_inner_w(), 0.0f))) {      // (the width of the card: the table would take the whole window and its row stripes run out of the card)
            ImGui::TableSetupColumn("fn", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Faders 1-8 (volumes)").x + 12.0f);
            ImGui::TableSetupColumn("src", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Port 2 note 94 (Fast forward)").x + 12.0f);
            ImGui::TableSetupColumn("learn", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Waiting...").x + 20.0f);
            ImGui::TableSetupColumn("reset", ImGuiTableColumnFlags_WidthStretch);
            for (int t = 0; t < MT_COUNT; ++t) {
                ImGui::PushID(t);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(midi_target_name(t));
                if (ImGui::IsItemHovered() && (t == MT_CHANNEL_VOLUME || t == MT_CHANNEL_PAN || t == MT_MODULATION || t == MT_PITCH_BEND || t == MT_SUSTAIN)) ImGui::SetTooltip("Moves the selected channel.");
                if (ImGui::IsItemHovered() && t >= MT_PLAY && t <= MT_FADERS) ImGui::SetTooltip(t == MT_FADERS ? "The knobs of a control surface's second port (SMK-25: knob bank B), one for each of the channels 1-8: its volume.\nLearn: turn any of the knobs." : "A button of the control surface's second port (SMK-25: Play, Stop, Rec). Needs the second port to be open (Second port above).");
                ImGui::TableNextColumn();
                const bool waiting = midi_learning() == t;
                ImGui::TextDisabled("%s", midi_source_name(midi_target_source(t)).c_str());
                ImGui::TableNextColumn();
                if (waiting) ImGui::PushStyleColor(ImGuiCol_Button, TC(SEEKER_PAUSE));
                if (ImGui::Button(waiting ? "Waiting..." : "Learn", ImVec2(ImGui::CalcTextSize("Waiting...").x + 14.0f, 0.0f))) {
                    if (waiting) midi_learn_cancel(); else midi_learn_start(t);
                }
                if (waiting) ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(waiting ? "Move the knob, slider or wheel you want for this, or click to cancel." : "Click, then move the knob, slider or wheel (or press the button) you want for this.");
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
        {   // the plugin parameters learned from a plugin's panel (kept for every project)
            const std::vector<PlugMidiBind> pb = midi_plug_list();
            ImGui::Spacing();
            ImGui::TextDisabled("Plugin parameters (right-click a slider of a plugin in Effects > Aux, then MIDI learn)");
            if (pb.empty()) ImGui::TextDisabled("None yet.");
            else if (ImGui::BeginTable("##plugmidi", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
                ImGui::TableSetupColumn("##pl", ImGuiTableColumnFlags_WidthStretch);                        // (explicit widths: the control's name must not wrap letter by letter)
                ImGui::TableSetupColumn("##ps", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 11.0f);
                ImGui::TableSetupColumn("##pc", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.5f);
                for (size_t i = 0; i < pb.size(); ++i) {
                    ImGui::PushID((int)i);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();  ImGui::TextUnformatted(pb[i].label.c_str());
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", pb[i].plugin.c_str());
                    ImGui::TableNextColumn();  ImGui::TextUnformatted(midi_source_name(pb[i].source).c_str());
                    ImGui::TableNextColumn();
                    if (ImGui::SmallButton("Clear")) { midi_plug_clear(pb[i].plugin, pb[i].param);  ImGui::PopID();  break; }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
        settings_note("Keys play the selected channel, with the velocity of your keys, and are recorded like the computer keyboard. "
                      "Pitch bend and modulation move the Bend / Mod pad of the selected channel (and are recorded in the Control tab), "
                      "CC 7 (volume) the channel volume, and a sustain pedal the Sustain. A volume slider that sends the universal \"master volume\" message moves the master volume. A keyboard's slider sends one of these, depending on its mode; with Learn you choose which control moves which function (a control moves one function). "
                      "The last message above shows what it sends. The device is remembered and connected again when it is plugged in.");
    }
    }

    // ---- Output
    if (grp == 2) {
    card_begin("Output");
    {
        bool lim = g_limiter_on.load();
        if (CheckBox("Safety limiter on the master output", &lim)) g_limiter_on = lim;
        settings_note("Smoothly holds the master output just under full scale, so many notes or a high master volume don't clip. "
                      "While it works, the readout under the master volume shows how many dB it takes off. It adds about 1.5 ms of delay.");
        static const char* VEL_NAMES[] = { "Linear", "GM (like fluidsynth)" };
        int vc = g_vel_curve.load();
        row_label("Velocity response:");
        ImGui::SetNextItemWidth(190.0f);
        if (ImGui::Combo("##velcurve", &vc, VEL_NAMES, 2)) g_vel_curve = vc;
        settings_note("How a note's velocity sets its loudness. GM: the amplitude follows the velocity squared, as the General MIDI / SoundFont standard "
                      "says (what fluidsynth and most players do): soft notes are clearly softer, and a velocity of 100 is about 2 dB below 127. "
                      "Linear: the amplitude follows the velocity directly (louder soft notes, as in earlier versions). It applies to playing, recording and the .wav export, "
                      "but only to the TinySoundFont engine: WASTE (Settings > Soundfont engine) always uses the standard curve.");
    }
    }

    // ---- Audio buffer (dropouts)
    if (grp == 2) {
    {
        static const int SIZES[] = { 128, 256, 512, 1024, 2048 };
        static const char* NAMES[] = { "128 (about 3 ms)", "256 (about 6 ms, default)", "512 (about 12 ms)", "1024 (about 23 ms)", "2048 (about 46 ms)" };
        int idx = 1;
        for (int i = 0; i < 5; ++i) if (g_prefs.audio_buffer == SIZES[i]) idx = i;
        row_label("Audio buffer:");
        ImGui::SetNextItemWidth(230.0f);
        if (ImGui::Combo("##audiobuf", &idx, NAMES, 5)) g_prefs.audio_buffer = SIZES[idx];
        ImGui::SameLine();
        if (g_prefs.audio_buffer != g_audio_buffer.load())                                    // chosen, but the running audio still has the old size
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(TC(PAD_WARN)), "Restart required");
        else
            ImGui::TextDisabled("(restart to apply)");
        {   // playback sample rate (the engine renders at it; exports always render at 44.1 kHz and convert)
            static const int   RATES[] = { 44100, 48000 };
            static const char* NAMES[] = { "44.1 kHz (default)", "48 kHz" };
            int ri = g_prefs.sample_rate == 48000 ? 1 : 0;
            row_label("Sample rate:");
            ImGui::SetNextItemWidth(230.0f);
            if (ImGui::Combo("##srate", &ri, NAMES, 2)) g_prefs.sample_rate = RATES[ri];
            ImGui::SameLine();
            if (g_prefs.sample_rate != g_sample_rate) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(TC(PAD_WARN)), "Restart required");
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
    }

    // ---- SoundFonts
    if (grp == 3) {
    card_begin("SoundFonts");
    {
        const std::vector<std::string> dirs = soundfont_dirs();
        int del = -1;
        for (int i = 0; i < (int)dirs.size(); ++i) {
            ImGui::PushID(i);
            std::error_code ec;
            const bool ok = fs::is_directory(dirs[(size_t)i], ec);
            if (ImGui::SmallButton("Remove")) del = i;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Stop searching this folder (the files stay where they are).");
            ImGui::SameLine();
            if (ok) ImGui::TextUnformatted(dirs[(size_t)i].c_str());
            else    ImGui::TextDisabled("%s  (not found)", dirs[(size_t)i].c_str());
            ImGui::PopID();
        }
        if (dirs.empty()) ImGui::TextDisabled("No folder: no soundfont is searched for (the bundled one is used when there is nothing else).");
        if (del >= 0) {
            soundfont_dirs_edit_begin();
            g_prefs.sf_dirs.erase(g_prefs.sf_dirs.begin() + del);
            soundfonts_rescan(s);
        }
        if (ImGui::Button("Add folder...")) {
            fb_sfdir.SetTitle("Add a folder with SoundFont (.sf2 / .sf3) files");
            fb_sfdir.SetWindowSize(520, 330);
            std::error_code ec;
            fs::path start = g_prefs.sf_custom && !g_prefs.sf_dirs.empty() ? fs::path(g_prefs.sf_dirs.back()) : fs::path();
            if (start.empty() || !fs::is_directory(start, ec)) { const char* h = std::getenv("HOME");  start = h ? fs::path(h) : fs::path("/"); }
            fb_sfdir.SetDirectory(start);
            fb_sfdir.Open();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!g_prefs.sf_custom);
        if (ImGui::Button("Reset to default")) {
            g_prefs.sf_custom = false;  g_prefs.sf_dirs.clear();
            soundfonts_rescan(s);
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Search the default folders again (the ones you removed come back, the ones you added go).");
        ImGui::SameLine();
        ImGui::TextDisabled("%d soundfont%s found", (int)s.fonts.size(), s.fonts.size() == 1 ? "" : "s");
        settings_note("The folders searched for .sf2 and .sf3 files, in this order; the Soundfont list in the main window shows what was found. Any folder can be removed, including "
                      "the default ones. The soundfont that is loaded stays in the list until another one is picked.");
        ImGui::Spacing();
        if (CheckBox("Low memory mode", &g_prefs.sf_lowmem)) g_sf_lowmem.store(g_prefs.sf_lowmem);
        ImGui::SameLine();
        ImGui::TextDisabled(audio_soundfont_mapped() ? "(loaded soundfont: kept on disk, memory-mapped)" : "(loaded soundfont: held in memory)");
        settings_note("On: a soundfont is not read into memory. It stays on disk and the program reads the instruments you use (the ones set on the channels) "
                      "in the background, so a big soundfont costs only the memory of the instruments in use and loads at once. Takes effect the next time a soundfont "
                      "is loaded (pick it again in the Soundfont list, or restart). Off (the default): the whole soundfont is held in memory, which is the safest for live "
                      "playing. Compressed .sf3 files are always held in memory. While a soundfont is loaded in this mode, don't overwrite, shorten or move the file, and don't "
                      "unplug the drive it is on: the program can stop. An instrument picked by a program change in the middle of a song is read ahead the moment it is "
                      "selected; if the disk is slow, its first notes can be late.");
        ImGui::Spacing();
        if (CheckBox("Compact Sampler sounds", &g_prefs.compact_samples)) { g_compact_samples.store(g_prefs.compact_samples);  s.reload_sample_data(); }
        settings_note("On (the default): the sounds of the Sampler are kept in memory as 16 bit, and as one side when both sides are the same (a mono file), so a minute of "
                      "a mono sound takes 2.5 MB and a stereo one 5 MB. The rounding noise is at -96 dB (like a CD); the sound is otherwise the same. Off: every sound is "
                      "kept as stereo 32 bit float (10 MB a minute), the most exact. Sounds already loaded are read again when this is changed.");
    }
    }

    // ---- Sample pads
    if (grp == 4) {
    card_begin("Sample pads");
    {
        CheckBox("Copy a sample into the samples folder", &g_prefs.smp_copy);
        const fs::path sd = smpdir::dir();
        settings_note(("When a file is put on a pad (the file browser or drag and drop), a copy goes into " + (sd.empty() ? std::string("the samples folder (no home folder found)") : sd.string()) +
                       " and the pad uses the copy, so the sound stays even if the original is moved or deleted. A file with the same name is kept: the new one becomes \"name (2)\". "
                       "Big files show a progress box with Cancel. Off = the pad uses the file where it is. Pads you set up before keep the path they have.").c_str());
    }
    }

    // ---- Soundfont engine
    if (grp == 3) {
    card_begin("Soundfont engine");
    {
        static const char* ENGINES[] = { "TinySoundFont", "WASTE" };
        int e = g_sf_engine.load();
        row_label("Engine:");
        ImGui::SetNextItemWidth(180.0f);
        if (ImGui::Combo("##sfengine", &e, ENGINES, 2)) g_sf_engine = e;     // the audio thread switches over and stops the old engine's notes
        static const char* INTERP[] = { "Linear (as TinySoundFont)", "Cubic (default)", "Sinc (8 points; band-limited when played up, more CPU)" };
        int ip = g_waste_interp.load();
        ImGui::BeginDisabled(e != SF_ENGINE_OWN);
        row_label("WASTE interpolation:");
        ImGui::SetNextItemWidth(230.0f);
        if (ImGui::Combo("##wasteinterp", &ip, INTERP, 3)) g_waste_interp = ip;
        static const char* ATTEN[] = { "TinySoundFont (weakest)", "FluidSynth (default)", "Standard (strongest)" };
        int at = g_waste_atten.load();
        row_label("WASTE instrument balance:");
        ImGui::SetNextItemWidth(230.0f);
        if (ImGui::Combo("##wasteatten", &at, ATTEN, 3)) g_waste_atten = at;
        static const char* LOOPXF[] = { "Off (default)", "Short (5 ms)", "Long (20 ms)" };
        int lx = g_waste_loopxf.load();
        row_label("WASTE loop crossfade:");
        ImGui::SetNextItemWidth(230.0f);
        if (ImGui::Combo("##wasteloopxf", &lx, LOOPXF, 3)) g_waste_loopxf = lx;
        int sl = g_waste_sendlvl.load();
        row_label("WASTE soundfont sends:");
        ImGui::SetNextItemWidth(230.0f);
        if (ImGui::SliderInt("##wastesend", &sl, 0, 200, sl == 0 ? "Off" : "%d%%")) g_waste_sendlvl = sl;
        static const char* STEAL[] = { "Release only (as TinySoundFont)", "Then the quietest (default)", "Then the oldest" };
        int st = g_waste_steal.load();
        row_label("WASTE when voices run out:");
        ImGui::SetNextItemWidth(230.0f);
        if (ImGui::Combo("##wastesteal", &st, STEAL, 3)) g_waste_steal = st;
        ImGui::EndDisabled();
        settings_note("Which program plays the notes of the loaded soundfont. TinySoundFont is the library the program started with. WASTE, the Wavetable Audio Synthesis "
                      "& Transmission Engine, is our own voice engine. It plays the soundfont the way the SoundFont standard says: a note's loudness follows the standard's "
                      "velocity curve (the Velocity response setting does not apply to it), a soft note is also darker (velocity lowers the filter cutoff by up to 2400 cents) "
                      "and the instrument's velocity layers are chosen by the real velocity. Interpolation is how the engine reads between two points of a sample: Linear is what "
                      "TinySoundFont does (dull on high notes, some aliasing); Cubic uses four points and sounds clearer for little CPU; Sinc uses eight and is the cleanest. "
                      "Instrument balance: many soundfonts give instruments an \"initial attenuation\" to even out their loudness. The standard counts every unit as 0.1 dB, "
                      "FluidSynth (and the cards soundfonts were tuned on) as 0.04 dB, TinySoundFont as only 0.01 dB. The stronger it is, the quieter the instruments that carry an "
                      "attenuation are next to the others (for the bundled soundfont about 1 dB, 4 dB or 10 dB on average); it applies to notes played afterwards. "
                      "WASTE also lets envelopes fall by the standard's 100 dB per decay / release time (TinySoundFont: 80 dB, so its decays and releases fade about 20 % more slowly and end abruptly at -80 dB) "
                      "and moves the volume and filter smoothly inside each 16-sample block. "
                      "Loop crossfade smooths the join of a sustained sample's loop (a click or a hum on badly looped samples) by fading the end of the loop into the audio before its start; "
                      "it can soften a good loop a little, so it is off by default. "
                      "Soundfont sends: many soundfonts say how much of each instrument belongs in a reverb and a chorus (the standard's \"reverb send\" and \"chorus send\"). WASTE reads them "
                      "and feeds that part of each voice into the Reverb and Chorus of the Effects tab, on top of the channel's own sends in the Mixer; 100% = as the soundfont says, 0 = Off, "
                      "and a send does nothing while its effect is switched off. It is taken before the channel's equalizer. "
                      "When voices run out (the limit is under Performance): a new note always takes the voice that is furthest into its release. If none is releasing, TinySoundFont (and "
                      "\"Release only\") drops the new note; \"Then the quietest\" takes the sounding voice that is softest right now (a fading tail, a quiet layer), \"Then the oldest\" the one "
                      "that has played the longest. A taken voice stops at once, so with very few voices a click is possible. "
                      "The filter follows the standard too: a resonance of 0 is a flat filter (3 dB under TinySoundFont's reading) and a cutoff of 13500 cents means no filter at all. "
                      "Switching is safe at any time: sounding notes stop and the channel settings (instrument, tuning, bend range, volume, pan, pedal) carry over. "
                      "Loading files stays with TinySoundFont. The audio export uses the engine and interpolation chosen here when it renders.");
    }
    }

    // ---- Performance
    if (grp == 2) {
    card_begin("Performance");
    {
        int mv_n = g_max_voices.load();
        row_label("Max voices per channel:");
        if (slider_int_steps("maxvoices", &mv_n, MAX_VOICES_MIN, MAX_VOICES_MAX, "%d", 180.0f)) audio_set_max_voices(mv_n);
        const int now_v = g_voices.load();
        const int peak_v = voices_recent_peak();
        ImGui::SameLine();
        ImGui::Text("Sounding now: %d (recent peak %d)", now_v, peak_v);
        settings_note("One note can use several voices (a soundfont layers its samples). When a channel is full, a new note takes over "
                      "the voice that has been fading the longest; if every voice is still held, that note does not sound (WASTE can also take the quietest or the oldest: Settings > Soundfonts). "
                      "A lower limit keeps the CPU load in check when you play very fast or hold the pedal. Lowering it cuts notes that are sounding. "
                      "The - and + buttons change it by one (hold to repeat); Ctrl+click on the slider types a number. The footer shows the same count as Voices: now (recent peak).");
    }
    }

    card_end();
}

// The Settings tab: a list of groups on the left, the settings of the selected group on the right.
int g_settings_group = 0;   // the group shown in the Settings tab (kept in settings.conf)

void draw_settings_tab(Synth& s) {
    static const char* GROUPS[] = { "General", "Display", "Audio", "Soundfonts", "Input" };
    static bool env_done = false;
    if (!env_done) { env_done = true; if (const char* e = getenv("SETGROUP")) g_settings_group = atoi(e); }       // for screenshots
    int& group = g_settings_group;
    group = std::clamp(group, 0, (int)IM_ARRAYSIZE(GROUPS) - 1);
    float w = 0.0f;
    for (const char* g : GROUPS) w = std::max(w, ImGui::CalcTextSize(g).x);
    w += 2.0f * ImGui::GetStyle().FramePadding.x + 14.0f;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    if (ImGui::BeginChild("##setgroups", ImVec2(w, 0), ImGuiChildFlags_None)) {
        for (int i = 0; i < IM_ARRAYSIZE(GROUPS); ++i)
            if (ImGui::Selectable(GROUPS[i], group == i, ImGuiSelectableFlags_None, ImVec2(0, ImGui::GetFrameHeight()))) group = i;
    }
    ImGui::EndChild();
    const float h = ImGui::GetContentRegionAvail().y;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p0.x + w + 3.0f, p0.y), ImVec2(p0.x + w + 3.0f, p0.y + std::max(h, 40.0f)), ImGui::GetColorU32(ImGuiCol_Text, 0.35f), 1.5f);
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::PushID(group);                                                  // each group scrolls on its own (a new group starts at the top)
    if (ImGui::BeginChild("##setbody", ImVec2(0, 0), ImGuiChildFlags_None)) draw_settings_sections(s, group);
    ImGui::EndChild();
    ImGui::PopID();
}
