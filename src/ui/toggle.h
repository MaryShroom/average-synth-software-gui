// A small on/off indicator with a text next to it (a glowing dot), reusable anywhere in the UI.
//
//   bool on = true;
//   if (Toggle("##mono", &on, "Mono", "Stereo", IM_COL32(80, 200, 255, 255))) { ... }   // true when clicked this frame
//   if (ImGui::IsItemHovered()) ImGui::SetTooltip("...");                                  // the toggle is the last item
//
// A click flips *value. The dot lights up in `color` when on and is dull grey when off. Inside ImGui::BeginDisabled()
// it is drawn dimmed and ignores the mouse.
#pragma once

#include "imgui.h"

#include <algorithm>

// id        unique ImGui id (use "##name")
// value     in/out
// text_on   shown while on; text_off shown while off (nullptr = the same text)
// color     the dot colour while on (alpha is ignored)
inline bool Toggle(const char* id, bool* value, const char* text_on, const char* text_off, ImU32 color) {
    const char* text = *value ? text_on : (text_off ? text_off : text_on);
    const float fh = ImGui::GetFrameHeight();
    const float w  = fh * 0.8f + std::max(ImGui::CalcTextSize(text_on).x, ImGui::CalcTextSize(text_off ? text_off : text_on).x);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, fh));
    if (clicked) *value = !*value;

    // colours go straight into the draw list, so apply the "disabled" fade by hand
    const float fade = ImGui::GetStyle().Alpha;
    auto rgba = [&](int r, int g, int b, int a) { return IM_COL32(r, g, b, (int)(a * fade)); };
    const int cr = (int)(color & 0xFF), cg = (int)((color >> 8) & 0xFF), cb = (int)((color >> 16) & 0xFF);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c(p0.x + fh * 0.35f, p0.y + fh * 0.5f);
    const float  r = fh * 0.2f;
    if (*value) {
        dl->AddCircleFilled(c, r * 1.7f, rgba(cr, cg, cb, 55));              // soft glow
        dl->AddCircleFilled(c, r,        rgba(cr, cg, cb, 255));
    } else {
        dl->AddCircleFilled(c, r, TCA(TOGGLE_OFF, (int)(255 * fade)));                    // dull grey
    }
    const ImU32 col_text = *value ? rgba(cr + (255 - cr) * 7 / 10, cg + (255 - cg) * 7 / 10, cb + (255 - cb) * 7 / 10, 255)
                                  : TCA(TOGGLE_OFF_TEXT, (int)(255 * fade));
    dl->AddText(ImVec2(p0.x + fh * 0.8f, p0.y + (fh - ImGui::GetTextLineHeight()) * 0.5f), col_text, text);
    return clicked;
}
