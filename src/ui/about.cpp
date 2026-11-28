#include "about.h"

#include "frame.h"
#include "synth.h"
#include "version.h"

#include <imgui.h>

#include <algorithm>

static const char* PROJECT_URL = "https://github.com/MaryShroom/average-synth-software-gui";

struct Credit { const char* name; const char* use; const char* licence; };
static const Credit CREDITS[] = {
    { "SDL2",                "window, input, audio device",              "zlib" },
    { "Dear ImGui",          "the whole interface",                      "MIT" },
    { "miniaudio",           "audio output and capture",                 "MIT-0 / PD" },
    { "TinySoundFont",       "SoundFont engine (WASTE is based on it)",  "MIT" },
    { "stb_vorbis",          "reads .sf3 SoundFonts",                    "MIT / PD" },
    { "nanosvg",             "draws the icons",                          "zlib" },
    { "RtMidi",              "MIDI keyboard input",                      "MIT-style" },
    { "imgui-filebrowser",   "file dialogs",                             "MIT" },
};

void draw_about(Synth& s) {
    if (!s.show_about) return;
    static bool was_open = false;
    ImGuiIO& io = ImGui::GetIO();
    const float w = std::min(560.0f, std::max(260.0f, io.DisplaySize.x - 24.0f));
    ImGui::SetNextWindowSize(ImVec2(w, 0.0f));
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, (io.DisplaySize.y + g_tb_logical_h) * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    const bool opening = !was_open;                          // the frame the button was clicked: that click must not close it again
    if (opening) ImGui::SetNextWindowFocus();
    was_open = true;
    if (ImGui::Begin("About##about", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                              ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar)) {
        ImGui::SetWindowFontScale(1.4f);
        ImGui::TextUnformatted(APP_NAME);
        ImGui::SetWindowFontScale(1.0f);
        ImGui::TextDisabled("version %s", APP_VERSION);
        ImGui::Spacing();
        ImGui::PushTextWrapPos(w - 16.0f);
        ImGui::TextWrapped("A Linux synthesizer, sampler and note recorder. Free software under the MIT licence: you may use, copy, change and share it; "
                           "the licence text is in the LICENSE file next to the program.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        ImGui::TextDisabled("%s", PROJECT_URL);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to copy the address");
        if (ImGui::IsItemClicked()) ImGui::SetClipboardText(PROJECT_URL);
        ImGui::Separator();
        ImGui::TextUnformatted("Built with");
        if (ImGui::BeginTable("##credits", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
            for (const Credit& c : CREDITS) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(c.name);
                ImGui::TableSetColumnIndex(1); ImGui::TextDisabled("%s", c.use);
                ImGui::TableSetColumnIndex(2); ImGui::TextDisabled("%s", c.licence);
            }
            ImGui::EndTable();
        }
        ImGui::Spacing();
        ImGui::PushTextWrapPos(w - 16.0f);
        ImGui::TextWrapped("PD = public domain. Sounds: fm80s.sf3 is our own FM soundfont (MIT, made from scratch). TimGM6mb.sf2 (GPL-2) is by Tim Brechbill and David Bolton. "
                           "The full licence texts are in the licenses folder; THIRD_PARTY.md lists everything.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        const float bw = 90.0f;
        ImGui::SetCursorPosX(std::max(0.0f, (ImGui::GetWindowWidth() - bw) * 0.5f));
        if (ImGui::Button("Close", ImVec2(bw, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) s.show_about = false;
        // a click outside closes it (before, it only went behind the main window, still "open", so the About button had to be pressed twice)
        if (!opening && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows)) s.show_about = false;
    }
    ImGui::End();
    if (!s.show_about) was_open = false;
}
