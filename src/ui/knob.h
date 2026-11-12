// A round knob drawn with circles and arcs (no images), reusable anywhere in the UI.
//
//   float v = 70.0f;
//   if (Knob("##vol", "CH 1 VOL", &v, 0.0f, 100.0f, 100.0f, "70")) { ... }   // true when the value changed this frame
//   if (ImGui::IsItemHovered()) ImGui::SetTooltip("...");                     // the knob is the last item
//
// Mouse: drag up/right = more, down/left = less (hold Shift for fine steps); wheel over the knob; double-click = default.
// Inside ImGui::BeginDisabled() it is drawn dimmed and ignores the mouse.
#pragma once

#include "imgui.h"
#include "hint.h"
#include "icons.h"
#include "prefs.h"
#include "theme.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

constexpr float KNOB_PI = 3.14159265358979f;

// id           unique ImGui id (use "##name")
// label        small text under the knob ("" for none)
// value        in/out, between vmin and vmax
// def          what a double-click resets to
// center_text  text inside the ring (the caller formats it: "100", "L25", "-6 dB" ...)
// diameter     size of the ring in pixels
// bipolar      true: the coloured arc starts at the middle (pan) instead of at the left end
// snap         > 0: the value moves in steps of this size (1 for whole numbers)
inline bool Knob(const char* id, const char* label, float* value, float vmin, float vmax, float def,
                 const char* center_text, float diameter = 64.0f, bool bipolar = false, float snap = 0.0f) {
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiStorage* store = ImGui::GetStateStorage();
    const ImGuiID uid = ImGui::GetID(id);

    const float lab_h = (label && *label) ? ImGui::GetTextLineHeight() + 3.0f : 0.0f;
    const float lab_w = (label && *label) ? ImGui::CalcTextSize(label).x : 0.0f;
    const float w = std::max(diameter, lab_w);
    const ImVec2 p = ImGui::GetCursorScreenPos();

    ImGui::InvisibleButton(id, ImVec2(w, diameter + lab_h));
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);                   // the wheel turns the knob, it must not scroll the window under it
    const bool hovered = ImGui::IsItemHovered();
    const bool active  = ImGui::IsItemActive();
    if (hovered) ui_hint("Knob: drag up or right for more (Shift = fine) | mouse wheel | double-click resets");

    // ---- input ----
    const float range = vmax - vmin;
    const float before = *value;
    const ImGuiID k_raw = uid + 1, k_skip = uid + 2;                // per-knob memory: unsnapped value, "ignore drag until release"
    auto snapped = [&](float v) {
        if (snap > 0.0f) v = vmin + std::round((v - vmin) / snap) * snap;
        return std::clamp(v, vmin, vmax);
    };
    if (ImGui::IsItemActivated()) store->SetFloat(k_raw, *value);
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        *value = def;
        store->SetFloat(k_raw, def);
        store->SetInt(k_skip, 1);                                   // the mouse is still down: don't let the drag undo the reset
    }
    if (store->GetInt(k_skip, 0) && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) store->SetInt(k_skip, 0);
    if (active && !store->GetInt(k_skip, 0)) {
        const float px_full = 200.0f * (io.KeyShift ? 5.0f : 1.0f); // pixels of mouse travel for the whole range
        float raw = store->GetFloat(k_raw, *value);
        raw = std::clamp(raw + (io.MouseDelta.x - io.MouseDelta.y) * range / px_full, vmin, vmax);
        store->SetFloat(k_raw, raw);
        *value = snapped(raw);
    }
    if (hovered && io.MouseWheel != 0.0f) {
        const float step = snap > 0.0f ? snap : range * 0.01f;
        *value = snapped(*value + (io.MouseWheel > 0 ? 1.0f : -1.0f) * step * (io.KeyShift ? 1.0f : 5.0f));
        store->SetFloat(k_raw, *value);
    }
    const bool changed = *value != before;

    // ---- drawing ----
    const float cx = p.x + w * 0.5f, cy = p.y + diameter * 0.5f;
    const float r_out = diameter * 0.5f;
    const float thick = diameter * 0.17f;
    const float r_mid = r_out - thick * 0.5f;                       // the arc is stroked around this radius
    const float a_min = 0.75f * KNOB_PI, a_max = 2.25f * KNOB_PI;   // 270 degrees, the gap is at the bottom
    const float t     = range > 0.0f ? std::clamp((*value - vmin) / range, 0.0f, 1.0f) : 0.0f;
    const float a_val = a_min + (a_max - a_min) * t;
    const float a_from = bipolar ? (a_min + a_max) * 0.5f : a_min;

    const bool lit = hovered || active;
    const ImU32 col_track = TC(KNOB_TRACK);
    const ImU32 col_value = lit ? TC(KNOB_VALUE_LIT) : TC(KNOB_VALUE);
    const ImU32 col_text  = TC(KNOB_TEXT);

    const ImVec2 c(cx, cy);
    const bool use_img = g_prefs.knob_image && icon_available(IC_KNOB);                   // icons/knob.svg: the whole knob is that one image, turned so its mark points at the value
    float r_text = r_out - thick;                                   // the room for the number: inside the ring, or inside the body
    if (use_img) {
        const float half = (r_out - 1.0f) / 0.9449f;                // the disc of the SVG fills 3 / 3.175 of its square
        const float rot = a_val - 1.5f * KNOB_PI, cs = std::cos(rot), sn = std::sin(rot);
        const float ox[4] = { -half, half, half, -half }, oy[4] = { -half, -half, half, half };
        ImVec2 q[4];
        for (int i = 0; i < 4; ++i) q[i] = ImVec2(cx + ox[i] * cs - oy[i] * sn, cy + ox[i] * sn + oy[i] * cs);
        ImVec2 uv0, uv1;  icon_uv(IC_KNOB, uv0, uv1);
        dl->AddImageQuad(g_icon_tex, q[0], q[1], q[2], q[3], uv0, ImVec2(uv1.x, uv0.y), uv1, ImVec2(uv0.x, uv1.y), lit ? TC(KNOB_BODY_LIT) : TC(KNOB_BODY));
        r_text = r_out - 2.0f;
    } else {                                                        // no knob.svg: the ring with its arc
        const int segs = std::clamp((int)(r_mid * 1.1f), 8, 24);    // one segment per ~3 px of arc: 48 gave the Mixer (100+ knobs) 30k vertices
        dl->PathArcTo(c, r_mid, a_min, a_max, segs);
        dl->PathStroke(col_track, ImDrawFlags_None, thick);
        const float a0 = std::min(a_from, a_val), a1 = std::max(a_from, a_val);
        if (a1 - a0 > 0.002f) {
            dl->PathArcTo(c, r_mid, a0, a1, std::max(3, (int)(segs * (a1 - a0) / (a_max - a_min) + 0.999f)));
            dl->PathStroke(col_value, ImDrawFlags_None, thick);
        }
    }

    if (center_text && *center_text) {                              // value, centred in the ring
        ImFont* f = ImGui::GetFont();
        float fs = std::max(ImGui::GetFontSize(), diameter * 0.20f);
        ImVec2 ts = f->CalcTextSizeA(fs, FLT_MAX, 0.0f, center_text);
        const float max_w = r_text * 2.0f - 4.0f;          // must fit inside the ring
        if (ts.x > max_w) { fs *= max_w / ts.x; ts = f->CalcTextSizeA(fs, FLT_MAX, 0.0f, center_text); }
        dl->AddText(f, fs, ImVec2(std::floor(cx - ts.x * 0.5f), std::floor(cy - ts.y * 0.5f)), col_text, center_text);
    }
    if (lab_h > 0.0f)                                               // label, centred under the ring
        dl->AddText(ImVec2(std::floor(cx - lab_w * 0.5f), p.y + diameter + 2.0f), col_text, label);

    return changed;
}
