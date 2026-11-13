// The saved-presets list shared by the channel presets (ui_channels.cpp) and the mixer presets (ui_mixer.cpp): one row per preset with its name
// (click = choose it), "e" (export the file), "r" (rename) and "x" (delete, asks once more). NS is chp or mixp (list / file_of / rename / remove / exists / clean_name / EXT).
#pragma once
#include "ui_internal.h"
#include "chpreset.h"
#include "mixpreset.h"
#include "factory_presets.h"

// The two kinds of preset behind one interface (a namespace can not be a template argument).
struct ChpApi {
    static const char* ext() { return chp::EXT; }
    static std::vector<std::string> list() { return chp::list(); }
    static fs::path file_of(const std::string& n) { return chp::file_of(n); }
    static bool exists(const std::string& n) { return chp::exists(n); }
    static bool rename(const std::string& a, const std::string& b) { return chp::rename(a, b); }
    static bool remove(const std::string& n) { return chp::remove(n); }
    static std::string clean_name(const std::string& n) { return chp::clean_name(n); }
    static std::vector<std::string> factory() { return fp::chan_names(); }
};
struct MixApi {
    static const char* ext() { return mixp::EXT; }
    static std::vector<std::string> list() { return mixp::list(); }
    static fs::path file_of(const std::string& n) { return mixp::file_of(n); }
    static bool exists(const std::string& n) { return mixp::exists(n); }
    static bool rename(const std::string& a, const std::string& b) { return mixp::rename(a, b); }
    static bool remove(const std::string& n) { return mixp::remove(n); }
    static std::string clean_name(const std::string& n) { return mixp::clean_name(n); }
    static std::vector<std::string> factory() { return fp::mix_names(); }
};

struct PresetListState {
    std::vector<std::string> names;
    std::string del_pending;                 // the preset whose x was clicked once
    std::string ren_from;                    // the preset being renamed ("" = none)
    char        ren_buf[64] = {};
    bool        ren_focus = false;
};

// Draws the list. Returns the name that was clicked ("" = none); `picked` marks the row that is chosen already.
template <class NS>
std::string preset_list(PresetListState& st, const char* id, float w, const std::string& picked, const char* export_title) {
    std::string clicked;
    static const std::vector<std::string> factory = NS::factory();                  // the ones that come with the program: read only, below the saved ones
    const float rows = (float)std::max<size_t>(st.names.size(), 1) + (factory.empty() ? 0.0f : (float)factory.size() + 1.0f);
    if (!ImGui::BeginChild(id, ImVec2(w, std::min(rows, 9.0f) * ImGui::GetFrameHeightWithSpacing() + 4.0f), ImGuiChildFlags_Borders)) { ImGui::EndChild();  return clicked; }
    if (st.names.empty()) ImGui::TextDisabled("(none saved yet)");
    for (size_t i = 0; i < st.names.size(); ++i) {
        ImGui::PushID((int)i);
        const std::string name = st.names[i];
        const float bw = ImGui::CalcTextSize("Delete?").x + 12.0f;
        if (st.ren_from == name) {                                                       // renaming: a text box in place of the name
            ImGui::SetNextItemWidth(w - 78.0f);
            if (st.ren_focus) { ImGui::SetKeyboardFocusHere();  st.ren_focus = false; }
            const bool enter = ImGui::InputText("##ren", st.ren_buf, sizeof st.ren_buf, ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::SameLine();
            const bool ok = ImGui::SmallButton("OK");
            ImGui::SameLine();
            const bool cancel = ImGui::SmallButton("X") || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
            if (enter || ok) {
                const std::string to = NS::clean_name(st.ren_buf);
                if (to.empty()) ui_toast("Type a name for the preset", true);
                else if (to == name) st.ren_from.clear();
                else if (NS::exists(to)) ui_toast("A preset named \"" + to + "\" exists already", true);
                else if (NS::rename(name, to)) { st.names = NS::list();  st.ren_from.clear();  ui_toast("Renamed to \"" + to + "\"", false);  ImGui::PopID();  break; }
                else ui_toast("Can't rename the preset file", true);
            } else if (cancel) st.ren_from.clear();
            ImGui::PopID();
            continue;
        }
        if (ImGui::Selectable(name.c_str(), picked == name, ImGuiSelectableFlags_None, ImVec2(w - bw - 52.0f, 0))) clicked = name;
        ImGui::SameLine();
        if (ImGui::SmallButton("e")) {
            if (g_eq_io_dir.empty()) { const char* h = std::getenv("HOME");  g_eq_io_dir = h && *h ? fs::path(h) : fs::path("."); }
            g_preset_export_src = NS::file_of(name);
            open_browser(fb_preset_export, export_title, NS::ext(), g_eq_io_dir, name + NS::ext());
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Export \"%s\" as a file you can share.", name.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("r")) { st.ren_from = name;  std::snprintf(st.ren_buf, sizeof st.ren_buf, "%s", name.c_str());  st.ren_focus = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Rename \"%s\".", name.c_str());
        ImGui::SameLine();
        const bool ask = st.del_pending == name;
        if (ImGui::SmallButton(ask ? "Delete?" : "x")) {
            if (ask) { NS::remove(name);  st.names = NS::list();  st.del_pending.clear();  ImGui::PopID();  break; }
            else st.del_pending = name;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(ask ? "Click again to delete the preset file." : "Delete this preset (asks once more).");
        ImGui::PopID();
    }
    if (!factory.empty()) {
        ImGui::Separator();
        ImGui::TextDisabled("Factory presets");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Come with the program and can't be changed. Load one and save it under your own name to keep a version of it.");
        for (size_t i = 0; i < factory.size(); ++i) {
            ImGui::PushID(100000 + (int)i);
            const std::string mark = std::string(fp::MARK) + factory[i];
            if (ImGui::Selectable(factory[i].c_str(), picked == mark, ImGuiSelectableFlags_None, ImVec2(w - 16.0f, 0))) clicked = mark;
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    return clicked;
}
