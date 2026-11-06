// A square XY pad (joystick) drawn with lines and circles, reusable anywhere in the UI.
//
//   float x = 0.0f, y = 0.0f;
//   if (XYPad("##pad", "BEND / MOD", &x, &y, 64.0f, true, false)) { ... }   // true when x or y changed this frame
//   if (ImGui::IsItemHovered()) ImGui::SetTooltip("...");                   // the pad is the last item
//
// x runs from -1 (left) to +1 (right), y from 0 (bottom) to 1 (top). Drag inside the pad to move the dot.
// x_spring / y_spring: that axis jumps back to 0 when the mouse is released (like a pitch wheel); otherwise it stays.
// Double-click = both axes back to 0. Inside ImGui::BeginDisabled() it is drawn dimmed and ignores the mouse.
// swap: the axes change places on screen: y (0..1) runs left to right and x (-1..1) bottom to top.
// held: the x axis is being held by a lock; the dot is drawn orange.
#pragma once

#include "imgui.h"
#include "hint.h"
#include "theme.h"

#include <algorithm>
#include <cmath>

inline bool XYPad(const char* id, const char* label, float* x, float* y, float size = 64.0f,
                  bool x_spring = true, bool y_spring = false, bool swap = false, bool held = false) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiStorage* store = ImGui::GetStateStorage();
    const ImGuiID k_skip = ImGui::GetID(id) + 1;                      // "ignore the drag until the mouse is released"

    const float lab_h = (label && *label) ? ImGui::GetTextLineHeight() + 3.0f : 0.0f;
    const float lab_w = (label && *label) ? ImGui::CalcTextSize(label).x : 0.0f;
    const float w = std::max(size, lab_w);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 q0(p.x + (w - size) * 0.5f, p.y), q1(q0.x + size, q0.y + size);   // the square itself

    ImGui::InvisibleButton(id, ImVec2(w, size + lab_h));
    const bool hovered = ImGui::IsItemHovered();
    const bool active  = ImGui::IsItemActive();
    if (hovered) ui_hint(swap ? "Pad: drag up/down = pitch bend (springs back), right = modulation (stays) | double-click centres both"
                              : "Pad: drag left/right = pitch bend (springs back), up = modulation (stays) | double-click centres both");

    // ---- input ----
    const float bx = *x, by = *y;
    const float inset = size * 0.09f;                                 // the dot can reach the edges without leaving the square
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        *x = 0.0f;  *y = 0.0f;
        store->SetInt(k_skip, 1);                                     // the mouse is still down: don't let the drag undo the reset
    }
    if (store->GetInt(k_skip, 0) && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) store->SetInt(k_skip, 0);
    if (active && !store->GetInt(k_skip, 0)) {
        const ImVec2 m = ImGui::GetIO().MousePos;
        const float span = size - 2.0f * inset;
        const float fh = std::clamp((m.x - (q0.x + inset)) / span, 0.0f, 1.0f);          // 0..1 across the pad
        const float fv = std::clamp(((q1.y - inset) - m.y) / span, 0.0f, 1.0f);          // 0..1 up the pad
        if (swap) { *x = fv * 2.0f - 1.0f;  *y = fh; }
        else      { *x = fh * 2.0f - 1.0f;  *y = fv; }
    }
    if (ImGui::IsItemDeactivated()) {                                 // let go: the spring axes return to the middle / bottom
        if (x_spring) *x = 0.0f;
        if (y_spring) *y = 0.0f;
    }
    const bool changed = *x != bx || *y != by;

    // ---- drawing ----
    const float fade = ImGui::GetStyle().Alpha;                       // colours bypass ImGui styles, so apply the disabled fade
    const bool lit = hovered || active;
    const float rad = size * 0.06f;

    dl->AddRectFilled(q0, q1, TC(XY_BG), 3.0f);
    for (int i = 1; i < 4; ++i) {                                     // faint grid, quarters
        const float t = size * i * 0.25f;
        dl->AddLine(ImVec2(q0.x + t, q0.y), ImVec2(q0.x + t, q1.y), TCA(XY_GRID, (int)(((i == 2 && !swap) ? 200 : 90) * fade)));
        dl->AddLine(ImVec2(q0.x, q0.y + t), ImVec2(q1.x, q0.y + t), TCA(XY_GRID, (int)(((i == 2 && swap) ? 200 : 90) * fade)));
    }
    dl->AddRect(q0, q1, TC(KNOB_TRACK), 3.0f);

    const float span = size - 2.0f * inset;
    const float dh = swap ? *y : (*x + 1.0f) * 0.5f, dv = swap ? (*x + 1.0f) * 0.5f : *y;
    const ImVec2 d(q0.x + inset + dh * span, (q1.y - inset) - dv * span);
    dl->AddLine(ImVec2(d.x, q0.y), ImVec2(d.x, q1.y), TCA(KNOB_VALUE, (int)(90 * fade)));       // crosshair through the dot
    dl->AddLine(ImVec2(q0.x, d.y), ImVec2(q1.x, d.y), TCA(KNOB_VALUE, (int)(90 * fade)));
    dl->AddCircleFilled(d, rad * 1.8f, held ? TCA(XY_HELD, (int)(70 * fade)) : TCA(KNOB_VALUE, (int)(60 * fade)));   // soft glow
    dl->AddCircleFilled(d, rad, held ? TCA(XY_HELD, (int)(255 * fade)) : lit ? TCA(KNOB_VALUE_LIT, (int)(255 * fade)) : TCA(KNOB_VALUE, (int)(255 * fade)));

    if (lab_h > 0.0f)
        dl->AddText(ImVec2(std::floor(p.x + (w - lab_w) * 0.5f), q1.y + 2.0f), TCA(KNOB_TEXT, (int)(255 * fade)), label);
    return changed;
}
