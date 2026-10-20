#include "piano.h"

#include "imgui.h"
#include "hint.h"
#include "synth.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>

// Clickable piano covering every note TinySoundFont can play: MIDI 0..127 (C-1 .. G9), in a scrollable strip.
// The 17 notes the computer keyboard plays right now are tinted and carry their key letter.
void draw_piano(Synth& s, float keys_h) {
    static const char* note_name[12] = {"C","Db","D","Eb","E","F","Gb","G","Ab","A","Bb","B"};
    static const char* comp_key[17]  = {"A","W","S","E","D","F","T","G","Y","H","U","J","K","O","L","P",";"};
                                       // ^ same order as key_to_semitone
    auto is_black = [](int n) { const int pc = n % 12; return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10; };

    int white_idx[128], whites = 0;                         // black keys are never adjacent, so note n-1 is
    for (int n = 0; n < 128; ++n)                           // always white when n is black
        white_idx[n] = is_black(n) ? -1 : whites++;         // 75 white keys in total

    const float ww   = std::round(ImGui::GetFontSize() * 2.8f);     // white key width (36 px at the default font)
    const float bw   = std::round(ww * 0.66f), bh = keys_h * 0.6f;  // black key size
    const int   low  = Synth::base_note + s.octave_shift * 12;      // note played by computer key "A"
    const int   high = std::min(low + 16, 127);                     // note played by ";" (clamped at the top)

    if (ImGui::BeginChild("piano", ImVec2(0, keys_h + ImGui::GetStyle().ScrollbarSize), ImGuiChildFlags_None,
                          ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {

        // Wider window than the keyboard: push it right by half the spare space so it sits centred.
        // When the keyboard is wider, the offset is 0 and the scrollbar takes over as before.
        const float spare = ImGui::GetContentRegionAvail().x - whites * ww;
        if (spare > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::floor(spare * 0.5f));

        const ImVec2 p0   = ImGui::GetCursorScreenPos();    // top-left of the whole keyboard (moves as it scrolls)
        const ImVec2 wmin = ImGui::GetWindowPos();
        const ImVec2 wsz  = ImGui::GetWindowSize();
        const ImVec2 wmax(wmin.x + wsz.x, wmin.y + wsz.y);  // visible part of the piano

        ImGui::InvisibleButton("##keys", ImVec2(whites * ww, keys_h));   // owns the mouse for the whole keyboard
        const bool active  = ImGui::IsItemActive();         // pressed on the piano and still held
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) ui_hint("Piano: hold a key to play, drag across keys | lower on a key = harder (By height) | wheel scrolls");

        // ---- Scrolling: mouse wheel pans sideways; octave changes recentre on the computer-keyboard keys ----
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsWindowHovered() && io.MouseWheel != 0.0f)
            ImGui::SetScrollX(ImGui::GetScrollX() - io.MouseWheel * ww * 3.0f);
        if (s.piano_recenter > 0) {
            const float x0 = white_idx[low] * ww, x1 = (white_idx[high] + 1) * ww;   // low and high are always white
            ImGui::SetScrollX((x0 + x1) * 0.5f - ImGui::GetWindowWidth() * 0.5f);
            --s.piano_recenter;
        }

        // ---- Key geometry and hit testing ----
        auto rect = [&](int n, ImVec2& a, ImVec2& b) {
            if (!is_black(n)) {
                a = ImVec2(p0.x + white_idx[n] * ww, p0.y);
                b = ImVec2(a.x + ww, p0.y + keys_h);
            } else {                                        // centred on the seam after white key n-1
                const float cx = p0.x + (white_idx[n - 1] + 1) * ww;
                a = ImVec2(cx - bw * 0.5f, p0.y);
                b = ImVec2(cx + bw * 0.5f, p0.y + bh);
            }
        };
        auto key_at = [&](ImVec2 m) -> int {
            if (m.x < wmin.x || m.x >= wmax.x) return -1;   // outside the visible piano, don't hit unseen keys
            for (int pass = 1; pass >= 0; --pass)           // black keys first, they sit on top
                for (int n = 0; n < 128; ++n) {
                    if (is_black(n) != (pass == 1)) continue;
                    ImVec2 a, b; rect(n, a, b);
                    if (m.x >= a.x && m.x < b.x && m.y >= a.y && m.y < b.y) return n;
                }
            return -1;
        };

        // ---- Mouse -> notes (also handles dragging from key to key) ----
        const ImVec2 mouse  = ImGui::GetMousePos();
        const int    target = active ? key_at(mouse) : -1;
        if (target != s.mouse_key) {                        // only act when the key under the mouse changes
            if (s.mouse_key >= 0) s.note_off(Synth::MOUSE_ID);
            if (target >= 0) {
                int vel = -1;                               // -1 = use the Velocity slider as is
                if (s.strike_velocity) {                    // lower on the key = harder
                    ImVec2 a, b; rect(target, a, b);
                    const float t = std::clamp((mouse.y - a.y) / (b.y - a.y), 0.0f, 1.0f);
                    vel = std::max(1, (int)(s.cur().velocity * (0.25f + 0.75f * t)));
                }
                s.start_note(Synth::MOUSE_ID, target, vel);
            }
            s.mouse_key = target;
        }

        // ---- Which keys are sounding: keys you hold (mouse / computer keyboard) and notes played back ----
        int lit[128];                                       // channel that owns the lit key, -1 = not lit
        for (int n = 0; n < 128; ++n) {
            lit[n] = -1;
            const uint16_t m = g_playing[n].load(std::memory_order_relaxed);
            for (int c = 0; c < AUDIO_CHANNELS && m; ++c) if (m & (1u << c)) { lit[n] = c; break; }
        }
        for (const auto& kv : s.held)                       // your own keys win
            if (kv.second.note >= 0 && kv.second.note < 128) lit[kv.second.note] = kv.second.channel;
        const int hover = (hovered && !active) ? key_at(mouse) : -1;

        // ---- Draw: white keys first, black keys on top ----
        ImDrawList*  dl    = ImGui::GetWindowDrawList();
        const ImVec2 cmin  = dl->GetClipRectMin(), cmax = dl->GetClipRectMax();
        const float  fs    = ImGui::GetFontSize();
        const float  small = fs * 0.75f;                    // note names are drawn smaller so "Gb-1" fits a black key
        ImFont*      font  = ImGui::GetFont();

        for (int pass = 0; pass < 2; ++pass)
            for (int n = 0; n < 128; ++n) {
                const bool black = is_black(n);
                if (black != (pass == 1)) continue;
                ImVec2 a, b; rect(n, a, b);
                if (b.x < cmin.x || a.x > cmax.x) continue; // off screen
                a.x += 1; b.x -= 1;                         // 1px gap between keys

                const int  sem      = n - low;
                const bool in_range = sem >= 0 && sem <= 16;    // played by the computer keyboard right now

                ImU32 fill = black ? (in_range ? IM_COL32(48, 56, 84, 255)    : IM_COL32(30, 30, 34, 255))
                                   : (in_range ? IM_COL32(214, 228, 250, 255) : IM_COL32(240, 240, 235, 255));
                if (n == hover)  fill = black ? IM_COL32(70, 70, 84, 255)  : IM_COL32(200, 215, 240, 255);
                if (lit[n] >= 0) fill = ImColor::HSV(lit[n] / 16.0f, 0.60f, black ? 0.80f : 0.95f);   // channel colour

                dl->AddRectFilled(a, b, fill, 3.0f, ImDrawFlags_RoundCornersBottom);
                dl->AddRect(a, b, IM_COL32(15, 15, 18, 255), 3.0f, ImDrawFlags_RoundCornersBottom);

                // Note name at the bottom of every key: Db5, D5, ...
                char name[8];
                std::snprintf(name, sizeof(name), "%s%d", note_name[n % 12], n / 12 - 1);
                const ImVec2 ns = font->CalcTextSizeA(small, FLT_MAX, 0.0f, name);
                const float  ny = b.y - ns.y - 3.0f;
                dl->AddText(font, small, ImVec2((a.x + b.x - ns.x) * 0.5f, ny),
                            black ? IM_COL32(190, 190, 196, 255) : IM_COL32(90, 90, 95, 255), name);

                // Computer key letter, just above the note name, only on the keys it plays
                if (in_range) {
                    const ImVec2 ls = ImGui::CalcTextSize(comp_key[sem]);
                    dl->AddText(ImVec2((a.x + b.x - ls.x) * 0.5f, ny - fs - 1.0f),
                                black ? IM_COL32(140, 190, 255, 255) : IM_COL32(30, 80, 170, 255), comp_key[sem]);
                }
            }
    }
    ImGui::EndChild();
}
