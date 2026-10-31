// The bend / mod control of a Mixer strip, in four looks (Settings > Mixer > Bend / mod control):
//   0 Pad: bend sideways: pad, bend left / right, modulation up
//   1 Pad: bend up/down : pad, bend up / down, modulation left / right
//   2 Sliders: upright  : two upright bars, bend (centre = 0) and modulation
//   3 Sliders: flat     : two flat bars
// bend runs -1..1, mod 0..1. The bend springs back to 0 when the mouse is released, unless bend_lock is on: then it stays
// where it was left (and can still be moved, or centred with a double-click). Modulation always stays. Header-only.
#pragma once

#include "xypad.h"

constexpr int BM_TYPES = 4;
inline const char* const* bm_type_names() {
    static const char* const n[BM_TYPES] = { "Pad: bend sideways", "Pad: bend up/down", "Sliders: upright", "Sliders: flat" };
    return n;
}

// Two bars in a square of `size`. Returns true when a value changed.
inline bool BendModSliders(const char* id, const char* label, float* bend, float* mod, float size, bool horizontal, bool bend_lock) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiStorage* store = ImGui::GetStateStorage();
    const float fade = ImGui::GetStyle().Alpha;
    auto col = [&](int r, int g, int b, int a) { return IM_COL32(r, g, b, (int)(a * fade)); };

    const float lab_h = (label && *label) ? ImGui::GetTextLineHeight() + 3.0f : 0.0f;
    const float lab_w = (label && *label) ? ImGui::CalcTextSize(label).x : 0.0f;
    const float w = std::max(size, lab_w);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 q0(p.x + (w - size) * 0.5f, p.y), q1(q0.x + size, q0.y + size);
    const float gap = size * 0.08f;
    const float bar = (size - gap) * 0.5f;                                      // thickness of each bar

    ImGui::PushID(id);
    bool changed = false, any_hover = false;
    for (int k = 0; k < 2; ++k) {                                               // k = 0: bend, k = 1: modulation
        ImVec2 a, b;                                                            // the bar's rectangle
        if (!horizontal) { a = ImVec2(q0.x + k * (bar + gap), q0.y);  b = ImVec2(a.x + bar, q1.y); }
        else             { a = ImVec2(q0.x, q0.y + k * (bar + gap));  b = ImVec2(q1.x, a.y + bar); }
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(k);
        ImGui::InvisibleButton("##bar", ImVec2(b.x - a.x, b.y - a.y));
        const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
        any_hover |= hov;
        const ImGuiID k_skip = ImGui::GetID("##skip");
        float* v = k == 0 ? bend : mod;
        const float old = *v;
        if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { *v = 0.0f;  store->SetInt(k_skip, 1); }
        if (store->GetInt(k_skip, 0) && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) store->SetInt(k_skip, 0);
        if (act && !store->GetInt(k_skip, 0)) {
            const ImVec2 m = ImGui::GetIO().MousePos;
            const float f = std::clamp(horizontal ? (m.x - a.x) / (b.x - a.x) : (b.y - m.y) / (b.y - a.y), 0.0f, 1.0f);
            if (k == 0) { *v = f * 2.0f - 1.0f;  if (std::fabs(*v) < 0.04f) *v = 0.0f; }     // a little dead zone to find the middle
            else        *v = f;
        }
        if (k == 0 && ImGui::IsItemDeactivated() && !bend_lock) *v = 0.0f;                   // the bend springs back
        changed |= *v != old;

        const bool lit = hov || act;
        const bool held = k == 0 && bend_lock;
        dl->AddRectFilled(a, b, col(18, 26, 38, 255), 3.0f);
        const float f = k == 0 ? (*v + 1.0f) * 0.5f : *v;                       // 0..1 along the bar
        const float f0 = k == 0 ? 0.5f : 0.0f;                                  // where the fill starts
        const ImU32 fillc = held ? col(200, 140, 50, 150) : col(58, 115, 184, lit ? 190 : 150);
        const ImU32 knobc = held ? col(240, 185, 90, 255) : lit ? col(120, 175, 235, 255) : col(88, 150, 220, 255);
        float lo = std::min(f, f0), hi = std::max(f, f0);
        float pos;                                                              // screen position of the handle
        if (!horizontal) {
            dl->AddRectFilled(ImVec2(a.x + 1, b.y - hi * (b.y - a.y)), ImVec2(b.x - 1, b.y - lo * (b.y - a.y)), fillc, 2.0f);
            pos = b.y - f * (b.y - a.y);
            if (k == 0) dl->AddLine(ImVec2(a.x, (a.y + b.y) * 0.5f), ImVec2(b.x, (a.y + b.y) * 0.5f), col(40, 64, 96, 220));
            dl->AddRectFilled(ImVec2(a.x, std::clamp(pos - 2.0f, a.y, b.y - 4.0f)), ImVec2(b.x, std::clamp(pos + 2.0f, a.y + 4.0f, b.y)), knobc, 2.0f);
        } else {
            dl->AddRectFilled(ImVec2(a.x + lo * (b.x - a.x), a.y + 1), ImVec2(a.x + hi * (b.x - a.x), b.y - 1), fillc, 2.0f);
            pos = a.x + f * (b.x - a.x);
            if (k == 0) dl->AddLine(ImVec2((a.x + b.x) * 0.5f, a.y), ImVec2((a.x + b.x) * 0.5f, b.y), col(40, 64, 96, 220));
            dl->AddRectFilled(ImVec2(std::clamp(pos - 2.0f, a.x, b.x - 4.0f), a.y), ImVec2(std::clamp(pos + 2.0f, a.x + 4.0f, b.x), b.y), knobc, 2.0f);
        }
        dl->AddRect(a, b, col(30, 47, 71, 255), 3.0f);
        const char* tag = k == 0 ? "B" : "M";                                    // which bar is which
        const ImVec2 ts = ImGui::CalcTextSize(tag);
        const ImVec2 tp = !horizontal ? ImVec2(a.x + (bar - ts.x) * 0.5f, a.y + 2.0f) : ImVec2(a.x + 3.0f, a.y + (bar - ts.y) * 0.5f);
        dl->AddText(tp, col(255, 255, 255, 170), tag);
        ImGui::PopID();
    }
    ImGui::PopID();

    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(w, size + lab_h));                                      // the whole control is the last item
    if (any_hover)
        ui_hint(horizontal ? "Bars: top = pitch bend (springs back unless locked), bottom = modulation (stays) | double-click centres a bar"
                           : "Bars: left = pitch bend (springs back unless locked), right = modulation (stays) | double-click centres a bar");
    if (lab_h > 0.0f)
        dl->AddText(ImVec2(std::floor(p.x + (w - lab_w) * 0.5f), q1.y + 2.0f), col(255, 255, 255, 255), label);
    return changed;
}

// type: 0..3 as above. Returns true when bend or mod changed.
inline bool BendModControl(const char* id, const char* label, int type, float* bend, float* mod, float size, bool bend_lock) {
    if (type == 2 || type == 3) return BendModSliders(id, label, bend, mod, size, type == 3, bend_lock);
    return XYPad(id, label, bend, mod, size, !bend_lock, false, type == 1, bend_lock);
}
