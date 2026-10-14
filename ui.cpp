#include "ui.h"

#include "audio.h"
#include "piano.h"
#include "synth.h"
#include "imgui.h"
#include "imfilebrowser.h"
#include "project.h"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cassert>
#include <cstdint>
#include <iterator>
#include <string>
#include <cmath>
#include <vector>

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

// One preview of a channel's notes inside a table cell: p0 = top-left, size = w x h.
// pv_start = first tick shown, tick_px = pixels per tick, cur_tick = transport position (< 0: not running).
static void draw_channel_preview(const Synth& s, int c, ImVec2 p0, float w, float h,
                                 int64_t pv_start, float tick_px, int64_t cur_tick) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p1(p0.x + w, p0.y + h);
    dl->PushClipRect(p0, p1, true);
    dl->AddRectFilled(p0, p1, IM_COL32(22, 22, 27, 255));

    // beat and bar lines
    const int bar_ticks = PPQ * BEATS_PER_BAR;
    const int64_t t_end = pv_start + (int64_t)std::ceil(w / tick_px);
    for (int64_t k = (pv_start + PPQ - 1) / PPQ * PPQ; k <= t_end; k += PPQ) {
        const float x = std::floor(p0.x + (k - pv_start) * tick_px);
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), (k % bar_ticks == 0) ? IM_COL32(95, 95, 110, 255) : IM_COL32(45, 45, 54, 255));
    }

    // vertical range: this channel's lowest..highest note, at least one octave
    const std::vector<NoteEvent>& notes = s.tracks[c].notes;
    int lo = 127, hi = 0;
    for (const NoteEvent& n : notes) { lo = std::min(lo, n.note); hi = std::max(hi, n.note); }
    if (lo > hi) { lo = 60; hi = 72; }
    lo -= 1;  hi += 1;
    if (hi - lo < 12) { const int mid = (lo + hi) / 2; lo = mid - 6; hi = lo + 12; }
    const float pad = 4.0f, rows = (float)(hi - lo + 1);
    const float nh  = std::clamp((h - 2 * pad) / rows, 2.0f, 8.0f);
    const float top = p0.y + (h - nh * rows) * 0.5f;                       // centre the notes when they are few

    const float hue = c / 16.0f;                                           // same colour as the piano roll and the cell on the left
    for (const NoteEvent& n : notes) {
        const int64_t len = n.length < 0 ? std::max<int64_t>(1, cur_tick - n.start) : n.length;
        const float x0 = p0.x + (n.start - pv_start) * tick_px;
        const float x1 = x0 + std::max(2.0f, len * tick_px);
        if (x1 < p0.x || x0 > p1.x) continue;
        const float y0 = top + (hi - n.note) * nh;
        const bool sounding = cur_tick >= 0 && cur_tick >= n.start && (n.length < 0 || cur_tick < n.start + n.length);
        const ImU32 fill = sounding ? ImColor::HSV(hue, 0.25f, 1.0f)
        : ImColor::HSV(hue, 0.55f, 0.45f + 0.5f * n.velocity / 127.0f);
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + std::max(1.0f, nh - 1.0f)), fill);
    }

    if (cur_tick >= 0) {                                                   // playhead
        const float x = std::floor(p0.x + (cur_tick - pv_start) * tick_px);
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), IM_COL32(230, 70, 60, 255), 2.0f);
    }
    if (c == s.channel) dl->AddRect(p0, p1, IM_COL32(255, 255, 255, 90));
    dl->PopClipRect();
}

static void draw_channel_list(Synth& s) {
    static float   pv_ppb   = 24.0f;       // preview zoom: pixels per beat
    static int64_t pv_start = 0;           // first tick shown in every preview
    static bool    was_running = false;
    static bool    pv_dragging = false;    // a drag started on a preview: pan instead of selecting
    static int64_t pv_origin   = 0;        // pv_start when the mouse went down on a preview
    static float   pv_wheel    = 0.0f;     // Shift+wheel seen over a preview in the last frame, applied before the rows are drawn
    constexpr float LEAD = 0.25f;          // while playing, the playhead moves to 75% of the width, then the view follows

    const bool running = g_transport_running.load();
    const int bar_ticks = PPQ * BEATS_PER_BAR;
    const int64_t cur_tick = running ? frames_to_ticks(g_song_pos.load()) : -1;
    if (was_running && !running) pv_start = 0;                             // stopped: back to the start
    was_running = running;
    const float tick_px = pv_ppb / PPQ;

    // ---- controls: zoom, and where the previews start (while stopped) ----
    int64_t end_tick = 0;
    for (const Track& t : s.tracks) for (const NoteEvent& n : t.notes) end_tick = std::max(end_tick, n.start + std::max<int64_t>(n.length, 0));
    const int last_bar = (int)(end_tick / bar_ticks) + 1;                  // 1-based number of the last bar that has notes
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Zoom:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::SliderFloat("##pvzoom", &pv_ppb, 8.0f, 80.0f, "%.0f px/beat");
    ImGui::SameLine();
    ImGui::Text("View:");
    ImGui::SameLine();
    ImGui::BeginDisabled(running || last_bar <= 1);
    float view_bar = (float)pv_start / bar_ticks + 1.0f;                   // bar number, with a fraction
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::SliderFloat("##pvbar", &view_bar, 1.0f, (float)std::max(1, last_bar), "bar %.1f", ImGuiSliderFlags_AlwaysClamp))
        pv_start = (int64_t)std::llround((view_bar - 1.0f) * bar_ticks);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Or drag any preview left and right (while stopped).");

    // Dragging a preview pans all of them. The drag is detected in the loop below (it needs the row that is active),
    // and applied here, before any row is drawn, so every row uses the same start in the same frame.
    // It follows the total mouse movement since the press, so the preview stays under the pointer.
    if (pv_dragging && !running && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        pv_start = std::clamp<int64_t>(pv_origin - (int64_t)std::llround(ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f).x / tick_px), 0, end_tick);
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    }

    if (pv_wheel != 0.0f) {                                                // Shift + wheel: one notch = 60 px, wheel up = earlier
        if (!running) pv_start = std::clamp<int64_t>(pv_start - (int64_t)std::llround(pv_wheel * 60.0f / tick_px), 0, end_tick);
        pv_wheel = 0.0f;
    }

    const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;   // no borders at all
    if (!ImGui::BeginTable("##channels", 2, tf, ImVec2(0, 0))) return;
    const float ch_w = ImGui::CalcTextSize("Channel 16").x + BARS_W + ImGui::GetStyle().CellPadding.x * 2 + 28.0f;
    ImGui::TableSetupColumn("Channel", ImGuiTableColumnFlags_WidthFixed, ch_w);
    ImGui::TableSetupColumn("Notes", ImGuiTableColumnFlags_WidthStretch);

    const float row_h = ImGui::GetFrameHeight() * 4.0f;

    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        ImGui::PushID(c);
        ImGui::TableNextRow();

        // Column 1: "Channel N" with the two level bars at the right end of the same cell
        ImGui::TableNextColumn();
        ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ImColor::HSV(c / 16.0f, 0.5f, 0.45f));
        char num[24]; std::snprintf(num, sizeof num, "Channel %d", c + 1);
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));       // the blue bar marks the selection
        ImGui::PushStyleColor(ImGuiCol_HeaderActive,  ImVec4(0, 0, 0, 0));
        if (ImGui::Selectable("##channel", false, ImGuiSelectableFlags_None, ImVec2(0, row_h)))
            s.select_channel(c);
        ImGui::PopStyleColor(2);
        item_text(num, 14.0f);
        const ImVec2 rmin = ImGui::GetItemRectMin(), rmax = ImGui::GetItemRectMax();
        if (c == s.channel) {                                              // selected channel: light-blue bar on the left edge
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float bx = std::max(rmin.x, dl->GetClipRectMin().x);     // the item rect starts left of the visible cell
            dl->AddRectFilled(ImVec2(bx, rmin.y), ImVec2(bx + 5.0f, rmax.y), IM_COL32(120, 200, 255, 255));
        }
        draw_level_bars(ImVec2(rmax.x - BARS_W - 8.0f, rmin.y),
                        g_level[c][0].load(), g_level[c][1].load(), rmax.y - rmin.y);

        // Column 2: a preview of this channel's notes; clicking selects the channel, with no hover highlight
        ImGui::TableNextColumn();
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const float  w  = ImGui::GetContentRegionAvail().x;
        if (c == 0 && running) {                                           // same width for every row: update the view once
            const int64_t lead = (int64_t)(w * LEAD / tick_px);
            if (cur_tick < pv_start || cur_tick - pv_start > lead) pv_start = std::max<int64_t>(0, cur_tick - lead);
        }
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive,  ImVec4(0, 0, 0, 0));
        const bool clicked = ImGui::Selectable("##preview", false, ImGuiSelectableFlags_None, ImVec2(0, row_h));
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemActivated()) pv_origin = pv_start;                // remember where the view was when the mouse went down
        if (!running && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) pv_dragging = true;
        if (clicked && !pv_dragging) s.select_channel(c);                  // a drag is a pan, not a click
        if (ImGui::IsItemHovered()) {                                      // Shift + wheel over a preview scrolls them sideways
            const ImGuiIO& io = ImGui::GetIO();
            const float wheel = io.MouseWheelH != 0.0f ? io.MouseWheelH : (io.KeyShift ? io.MouseWheel : 0.0f);
            if (wheel != 0.0f) pv_wheel += wheel;
        }
        draw_channel_preview(s, c, p0, w, row_h, pv_start, tick_px, cur_tick);

        const int p = s.ch[c].preset;                                      // instrument name, small and dim, in the corner
        ImGui::GetWindowDrawList()->AddText(ImVec2(p0.x + 6.0f, p0.y + 3.0f), IM_COL32(200, 200, 210, 130),
                                            p < (int)s.preset_names.size() ? s.preset_names[p].c_str() : "?");

        ImGui::PopID();
    }
    ImGui::EndTable();
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) pv_dragging = false;
}

static const char* NOTE_NAMES[12] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" };

static void fmt_time(char* buf, size_t n, int64_t ticks) {            // ticks -> m:ss.mmm, following the tempo map
    const double secs = ticks_to_frames(ticks) / (double)SAMPLE_RATE;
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

// ---------------------------------------------------------------- piano roll

constexpr float ROLL_ROW_H   = 14.0f;     // pixels per semitone
constexpr float ROLL_KEY_W   = 56.0f;     // keyboard column (stays fixed on the left)
constexpr float ROLL_RULER_H = 20.0f;     // bar ruler (stays fixed on top)

static bool is_black_key(int n) { const int k = n % 12; return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; }

static int64_t snap_floor(int64_t v, int step) { return v < 0 ? 0 : v / step * step; }
static int64_t snap_round(int64_t v, int step) { return v < 0 ? 0 : (v + step / 2) / step * step; }

static void sort_track(Track& t) {
    std::stable_sort(t.notes.begin(), t.notes.end(),
                     [](const NoteEvent& a, const NoteEvent& b) { return a.start < b.start; });
}

static void quantize_track(Track& t, int step) {
    for (NoteEvent& n : t.notes) {
        if (n.length < 0) continue;
        n.start  = snap_round(n.start, step);
        n.length = std::max<int64_t>(step, snap_round(n.length, step));
    }
    sort_track(t);
}

static void draw_piano_roll(Synth& s) {
    static const char* SNAP_NAMES[] = { "1/4", "1/8", "1/16", "1/32", "Off" };
    static const int   SNAP_TICKS[] = { PPQ, PPQ / 2, PPQ / 4, PPQ / 8, 1 };
    static int     snap_idx  = 2;             // 1/16
    static float   ppb       = 80.0f;         // pixels per beat (zoom)
    static int     drag_note = -1;            // index of the note being edited
    static int     drag_mode = 0;             // 1 = move, 2 = resize
    static bool    drag_new  = false;         // the note was just created by this click
    static int64_t drag_dt   = 0;             // move: ticks between the mouse and the note start
    static bool    ghost     = true;          // faint notes of the other channels

    const ImGuiIO& io = ImGui::GetIO();
    Track& t = s.tracks[s.channel];
    const bool running  = g_transport_running.load();
    const bool can_edit = !running;
    const int  step     = SNAP_TICKS[snap_idx];
    if (!can_edit || drag_note >= (int)t.notes.size()) drag_note = -1;

    // ---- controls ----
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Snap:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    ImGui::Combo("##snap", &snap_idx, SNAP_NAMES, IM_ARRAYSIZE(SNAP_NAMES));
    ImGui::SameLine();
    ImGui::Text("Zoom:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::SliderFloat("##zoom", &ppb, 20.0f, 300.0f, "%.0f px/beat");
    ImGui::SameLine();
    ImGui::BeginDisabled(!can_edit || t.notes.empty() || step <= 1);
    if (ImGui::Button("Quantize")) {
        quantize_track(t, step);
        s.status = "Quantized channel " + std::to_string(s.channel + 1) + " to " + SNAP_NAMES[snap_idx];
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Move every note's start and length to the nearest snap step.");
    ImGui::SameLine();
    ImGui::Checkbox("Ghost notes", &ghost);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show the other channels' notes faintly, in their channel colour.\nThey can't be edited from here.");
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Click: add a note (drag right to lengthen)\nDrag a note: move it\nDrag its right edge: resize\n"
        "Right-click a note: delete\nCtrl+wheel: zoom\nOnly the selected channel is editable; the others show as ghosts.");
    if (!can_edit) { ImGui::SameLine(); ImGui::TextDisabled("locked while playing"); }

    // ---- canvas size ----
    const int64_t cur_tick = frames_to_ticks(g_song_pos.load());
    const int bar_ticks = PPQ * BEATS_PER_BAR;
    int64_t end_tick = running ? cur_tick : 0;
    for (const NoteEvent& n : t.notes) end_tick = std::max(end_tick, n.start + std::max<int64_t>(n.length, 0));
    const int64_t total_ticks = std::max<int64_t>(8 * bar_ticks, (end_tick / bar_ticks + 3) * bar_ticks);   // 8+ bars
    const float tick_px  = ppb / PPQ;
    const float canvas_w = ROLL_KEY_W + total_ticks * tick_px;
    const float canvas_h = ROLL_RULER_H + 128 * ROLL_ROW_H;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool child_ok = ImGui::BeginChild("##roll", ImVec2(0, 0), ImGuiChildFlags_Borders,
                                            ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleVar();
    if (!child_ok) { ImGui::EndChild(); return; }

    if (ImGui::IsWindowAppearing()) ImGui::SetScrollY((127 - 84) * ROLL_ROW_H);   // start around C4..C6

    const ImVec2 origin = ImGui::GetCursorScreenPos();                    // canvas top-left (scroll applied)
    ImGui::InvisibleButton("##canvas", ImVec2(canvas_w, canvas_h));
    const bool hovered = ImGui::IsItemHovered();

    const ImVec2 view_min(origin.x + ImGui::GetScrollX(), origin.y + ImGui::GetScrollY());   // visible area
    const ImVec2 view_max(view_min.x + ImGui::GetWindowWidth(), view_min.y + ImGui::GetWindowHeight());
    const float x_tick0 = origin.x + ROLL_KEY_W;                          // x of tick 0
    const float row0_y  = origin.y + ROLL_RULER_H;                        // y of the top of note 127
    const float x_l = view_min.x + ROLL_KEY_W;
    const float x_r = std::min(view_max.x, origin.x + canvas_w);

    // ---- mouse -> tick / note ----
    const ImVec2 mp = ImGui::GetMousePos();
    const float  mx = mp.x - x_tick0;
    const int64_t m_tick = (int64_t)std::floor(mx / tick_px);
    const int m_note = std::clamp(127 - (int)std::floor((mp.y - row0_y) / ROLL_ROW_H), 0, 127);
    const bool in_area = hovered && mp.x > x_l && mp.y > view_min.y + ROLL_RULER_H;

    if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f)
        ppb = std::clamp(ppb * (io.MouseWheel > 0 ? 1.15f : 1.0f / 1.15f), 20.0f, 300.0f);

    auto note_len = [&](const NoteEvent& n) { return n.length < 0 ? std::max<int64_t>(1, cur_tick - n.start) : n.length; };

    int hit = -1;  bool edge = false;                                     // note under the mouse
    if (in_area) {
        for (int i = (int)t.notes.size() - 1; i >= 0; --i) {
            const NoteEvent& n = t.notes[i];
            if (n.note != m_note) continue;
            const float a = n.start * tick_px, b = (n.start + note_len(n)) * tick_px;     // px from tick 0
            if (mx >= a && mx <= b) { hit = i; edge = (b - a) > 14.0f && (b - mx) < 6.0f && n.length >= 0; break; }
        }
    }

    // ---- editing ----
    if (can_edit && in_area) {
        if (hit >= 0) ImGui::SetMouseCursor(edge ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (hit >= 0) {
                drag_note = hit;  drag_mode = edge ? 2 : 1;  drag_new = false;
                drag_dt = m_tick - t.notes[hit].start;
            } else {
                t.notes.push_back(NoteEvent{ snap_floor(m_tick, step), step, m_note, s.cur().velocity });
                drag_note = (int)t.notes.size() - 1;  drag_mode = 2;  drag_new = true;
            }
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hit >= 0) {
            t.notes.erase(t.notes.begin() + hit);
            drag_note = -1;
            hit = -1;
        }
    }
    if (drag_note >= 0) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            NoteEvent& n = t.notes[drag_note];
            if (drag_new || ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {   // existing notes wait for a real drag
                if (drag_mode == 1) { n.start = snap_round(m_tick - drag_dt, step);  n.note = m_note; }
                else                { n.length = std::max<int64_t>(step, snap_round(m_tick, step) - n.start); }
            }
        } else {
            drag_note = -1;
            sort_track(t);                                                // keep the Notes tab in time order
        }
    }

    // ---- draw: rows ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int n = 0; n < 128; ++n) {
        const float y = row0_y + (127 - n) * ROLL_ROW_H;
        dl->AddRectFilled(ImVec2(x_l, y), ImVec2(x_r, y + ROLL_ROW_H),
                          is_black_key(n) ? IM_COL32(26, 26, 30, 255) : IM_COL32(38, 38, 44, 255));
        if (n % 12 == 0) dl->AddLine(ImVec2(x_l, y + ROLL_ROW_H), ImVec2(x_r, y + ROLL_ROW_H), IM_COL32(70, 70, 80, 255));
    }

    // ---- draw: vertical grid ----
    int grid = step;
    if (grid * tick_px < 6.0f) grid = PPQ;                                // too dense: beats only
    const int64_t t_first = std::max<int64_t>(0, (int64_t)std::floor((x_l - x_tick0) / tick_px));
    const int64_t t_last  = std::min<int64_t>(total_ticks, (int64_t)std::ceil((x_r - x_tick0) / tick_px));
    for (int64_t k = t_first / grid * grid; k <= t_last; k += grid) {
        const float x = x_tick0 + k * tick_px;
        const ImU32 col = (k % bar_ticks == 0) ? IM_COL32(120, 120, 135, 255)
        : (k % PPQ == 0)       ? IM_COL32(80, 80, 92, 255) : IM_COL32(52, 52, 60, 255);
        dl->AddLine(ImVec2(x, row0_y), ImVec2(x, row0_y + 128 * ROLL_ROW_H), col);
    }

    // ---- draw: ghost notes (other channels, behind the selected one) ----
    if (ghost) {
        for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
            if (c == s.channel) continue;
            const ImU32 gfill = ImColor::HSV(c / 16.0f, 0.50f, 0.85f, 0.32f);
            for (const NoteEvent& n : s.tracks[c].notes) {
                const float x0 = x_tick0 + n.start * tick_px;
                if (x0 > x_r && !s.recording) break;                      // tracks are sorted by start, except while recording
                const float x1 = x0 + std::max(3.0f, note_len(n) * tick_px) + 1.0f;
                if (x1 < x_l || x0 > x_r) continue;
                const float y0 = row0_y + (127 - n.note) * ROLL_ROW_H;
                if (y0 + ROLL_ROW_H < view_min.y || y0 > view_max.y) continue;
                dl->AddRectFilled(ImVec2(x0, y0 + 1), ImVec2(x1, y0 + ROLL_ROW_H - 1), gfill, 2.0f);
            }
        }
    }

    // ---- draw: notes ----
    const float hue = s.channel / 16.0f;                                  // same colour as the channel list
    for (int i = 0; i < (int)t.notes.size(); ++i) {
        const NoteEvent& n = t.notes[i];
        const float x0 = x_tick0 + n.start * tick_px;
        const float x1 = x0 + std::max(3.0f, note_len(n) * tick_px) + 1.0f;
        if (x1 < x_l || x0 > x_r) continue;
        const float y0 = row0_y + (127 - n.note) * ROLL_ROW_H;
        const ImU32 fill = ImColor::HSV(hue, 0.55f, 0.45f + 0.5f * n.velocity / 127.0f);
        dl->AddRectFilled(ImVec2(x0, y0 + 1), ImVec2(x1, y0 + ROLL_ROW_H - 1), fill, 2.0f);
        dl->AddRect(ImVec2(x0, y0 + 1), ImVec2(x1, y0 + ROLL_ROW_H - 1),
                    i == drag_note ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 160), 2.0f);
    }

    // ---- draw: playhead (and keep it in view) ----
    if (running) {
        const float x = x_tick0 + cur_tick * tick_px;
        dl->AddLine(ImVec2(x, view_min.y), ImVec2(x, view_max.y), IM_COL32(230, 70, 60, 255), 2.0f);
        const float px = ROLL_KEY_W + cur_tick * tick_px, sx = ImGui::GetScrollX(), vw = ImGui::GetWindowWidth();
        if (px > sx + vw - 24.0f || px < sx + ROLL_KEY_W) ImGui::SetScrollX(std::max(0.0f, px - ROLL_KEY_W - 24.0f));
    }

    // ---- draw: fixed ruler on top ----
    dl->PushClipRect(ImVec2(x_l, view_min.y), ImVec2(view_max.x, view_min.y + ROLL_RULER_H), true);
    dl->AddRectFilled(ImVec2(x_l, view_min.y), ImVec2(view_max.x, view_min.y + ROLL_RULER_H), IM_COL32(30, 30, 36, 255));
    for (int64_t k = t_first / bar_ticks * bar_ticks; k <= t_last; k += bar_ticks) {
        const float x = x_tick0 + k * tick_px;
        char b[16];  std::snprintf(b, sizeof b, "%d", (int)(k / bar_ticks) + 1);
        dl->AddLine(ImVec2(x, view_min.y), ImVec2(x, view_min.y + ROLL_RULER_H), IM_COL32(120, 120, 135, 255));
        dl->AddText(ImVec2(x + 4.0f, view_min.y + 2.0f), IM_COL32(200, 200, 210, 255), b);
    }
    for (const TempoPoint& tp : g_tempo) {                                // tempo changes: orange tick and the new BPM
        const float x = x_tick0 + tp.tick * tick_px;
        if (x < x_l - 60.0f || x > x_r) continue;
        char b[16];  std::snprintf(b, sizeof b, "%.4g", tp.bpm);
        dl->AddLine(ImVec2(x, view_min.y), ImVec2(x, view_min.y + ROLL_RULER_H), IM_COL32(255, 160, 60, 255), 2.0f);
        dl->AddText(ImVec2(x + (tp.tick % bar_ticks == 0 ? 30.0f : 6.0f), view_min.y + 2.0f), IM_COL32(255, 170, 70, 255), b);
    }
    dl->PopClipRect();

    // ---- draw: fixed keyboard on the left ----
    dl->PushClipRect(view_min, ImVec2(x_l, view_max.y), true);
    dl->AddRectFilled(view_min, ImVec2(x_l, view_max.y), IM_COL32(30, 30, 36, 255));
    for (int n = 0; n < 128; ++n) {
        const float y = row0_y + (127 - n) * ROLL_ROW_H;
        if (y + ROLL_ROW_H < view_min.y || y > view_max.y) continue;
        dl->AddRectFilled(ImVec2(view_min.x, y), ImVec2(x_l, y + ROLL_ROW_H), IM_COL32(225, 225, 230, 255));
        if (is_black_key(n))
            dl->AddRectFilled(ImVec2(view_min.x, y), ImVec2(x_l - 16.0f, y + ROLL_ROW_H), IM_COL32(20, 20, 22, 255));
        dl->AddLine(ImVec2(view_min.x, y + ROLL_ROW_H), ImVec2(x_l, y + ROLL_ROW_H), IM_COL32(90, 90, 100, 255));
        if (n % 12 == 0) {
            char b[8];  std::snprintf(b, sizeof b, "C%d", n / 12 - 1);
            dl->AddText(ImVec2(view_min.x + 4.0f, y + (ROLL_ROW_H - ImGui::GetTextLineHeight()) * 0.5f),
                        IM_COL32(20, 20, 22, 255), b);
        }
    }
    dl->PopClipRect();
    dl->AddRectFilled(view_min, ImVec2(x_l, view_min.y + ROLL_RULER_H), IM_COL32(30, 30, 36, 255));   // corner

    ImGui::EndChild();
}

// ---------------------------------------------------------------- project tab (in-app file browser)

static ImGui::FileBrowser fb_open(ImGuiFileBrowserFlags_CloseOnEsc);
static ImGui::FileBrowser fb_save(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir |
ImGuiFileBrowserFlags_CloseOnEsc);
static ImGui::FileBrowser fb_midi(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir |
ImGuiFileBrowserFlags_CloseOnEsc);

static fs::path current_project;          // the file "Save" writes to; empty = never saved or opened
static fs::path pending_path;             // a save target that already exists, waiting for "Replace?"
static bool     pending_is_midi = false;

static void open_browser(ImGui::FileBrowser& fb, const char* title, const std::string& ext,
                         const fs::path& dir, const std::string& name = "") {
    fb.SetTitle(title);
    fb.SetWindowSize(520, 330);
    fb.SetTypeFilters({ ext });
    fb.SetDirectory(dir);
    if (!name.empty()) fb.SetInputName(name);                 // only for the "save" browsers
    fb.Open();
}

static void do_save(Synth& s, const fs::path& p, bool midi) {
    std::string m;
    if (midi) export_midi(s, p, m);
    else if (save_project(s, p, m)) current_project = p;
    s.status = m;
}

// Adds the extension if the user left it off, and asks before replacing an existing file.
static void request_save(Synth& s, fs::path p, bool midi) {
    const char* ext = midi ? ".mid" : ".asproj";
    if (p.extension() != ext) p += ext;
    std::error_code ec;
    if (fs::exists(p, ec)) {
        pending_path = p;
        pending_is_midi = midi;
        ImGui::OpenPopup("Replace file?");
    } else {
        do_save(s, p, midi);
    }
}

// Call once per frame at the top level of the window (not inside a child).
static void draw_file_dialogs(Synth& s) {
    fb_open.Display();
    fb_save.Display();
    fb_midi.Display();

    if (fb_open.HasSelected()) {
        const fs::path p = fb_open.GetSelected();
        fb_open.ClearSelected();
        std::string m;
        if (load_project(s, p, m)) current_project = p;
        s.status = m;
    }
    if (fb_save.HasSelected()) {
        const fs::path p = fb_save.GetSelected();
        fb_save.ClearSelected();
        request_save(s, p, false);
    }
    if (fb_midi.HasSelected()) {
        const fs::path p = fb_midi.GetSelected();
        fb_midi.ClearSelected();
        request_save(s, p, true);
    }

    if (ImGui::BeginPopupModal("Replace file?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s already exists.", pending_path.filename().string().c_str());
        ImGui::Text("Replace it?");
        ImGui::Spacing();
        if (ImGui::Button("Replace", ImVec2(100, 0))) { do_save(s, pending_path, pending_is_midi); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

static void draw_project_tab(Synth& s) {
    static const fs::path default_dir = project_dir();         // ~/AverageSynthSoftware, created once
    const bool locked = g_transport_running.load();
    const fs::path dir = current_project.empty() ? default_dir : current_project.parent_path();
    const std::string stem = current_project.empty() ? "untitled" : current_project.stem().string();

    ImGui::Text("Project: %s", current_project.empty() ? "(not saved yet)" : current_project.filename().string().c_str());
    ImGui::Spacing();

    ImGui::BeginDisabled(locked);
    if (ImGui::Button("Open..."))
        open_browser(fb_open, "Open project", ".asproj", dir);
    ImGui::SameLine();
    if (ImGui::Button("Save")) {
        if (!current_project.empty()) { std::string m; save_project(s, current_project, m); s.status = m; }
        else open_browser(fb_save, "Save project", ".asproj", dir, stem + ".asproj");
    }
    ImGui::SameLine();
    if (ImGui::Button("Save As..."))
        open_browser(fb_save, "Save project as", ".asproj", dir, stem + ".asproj");
    ImGui::SameLine();
    if (ImGui::Button("Export .mid..."))
        open_browser(fb_midi, "Export MIDI", ".mid", dir, stem + ".mid");
    ImGui::EndDisabled();

    ImGui::Spacing();
    if (locked) ImGui::TextDisabled("Stop playing or recording to save or open.");
    else        ImGui::TextDisabled("Save writes to the current project. The result shows in the status line below.");
}

// ---------------------------------------------------------------- tempo tab

static void draw_tempo_tab(Synth& s) {
    static int   add_bar  = 2;
    static int   add_beat = 1;
    static float add_bpm  = 120.0f;
    const bool locked = g_transport_running.load();

    ImGui::TextWrapped("The tempo can change inside the song. Each row takes over at its position and lasts until the next row. "
                       "Notes are stored in beats, so a change moves everything after it in time, not in beats.");
    if (locked) ImGui::TextDisabled("Locked while playing or recording.");
    ImGui::BeginDisabled(locked);

    const ImGuiStyle& gs = ImGui::GetStyle();
    const std::vector<TempoPoint> pts = g_tempo;                          // a copy: the buttons below edit g_tempo
    const float add_h = ImGui::GetFrameHeightWithSpacing() + gs.ItemSpacing.y;
    if (ImGui::BeginTable("##tempo", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV,
                          ImVec2(0, -add_h))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Position (bar.beat.tick)", ImGuiTableColumnFlags_WidthFixed, 190.0f);
        ImGui::TableSetupColumn("Tempo", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed, 80.0f);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < pts.size(); ++i) {
            ImGui::PushID((int)i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if (i == 0) ImGui::TextUnformatted("Start");
            else { char b[32]; fmt_pos(b, sizeof b, pts[i].tick); ImGui::TextUnformatted(b); }
            ImGui::TableNextColumn();
            float v = (float)pts[i].bpm;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::DragFloat("##bpm", &v, 0.5f, 20.0f, 300.0f, "%.1f BPM", ImGuiSliderFlags_AlwaysClamp))
                s.set_tempo_at(pts[i].tick, v);
            ImGui::TableNextColumn();
            if (i > 0 && ImGui::Button("Remove")) s.remove_tempo_at(pts[i].tick);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    ImGui::AlignTextToFramePadding();
    ImGui::Text("Add a change at bar");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    ImGui::InputInt("##addbar", &add_bar, 1, 4);
    ImGui::SameLine();
    ImGui::Text("beat");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    ImGui::InputInt("##addbeat", &add_beat, 1, 1);
    add_bar  = std::max(1, add_bar);
    add_beat = std::clamp(add_beat, 1, BEATS_PER_BAR);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f);
    ImGui::DragFloat("##addbpm", &add_bpm, 0.5f, 20.0f, 300.0f, "%.1f BPM", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    if (ImGui::Button("Add")) s.set_tempo_at((int64_t)((add_bar - 1) * BEATS_PER_BAR + (add_beat - 1)) * PPQ, add_bpm);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bar 1 beat 1 changes the starting tempo. An existing change at that spot is replaced.");
    ImGui::EndDisabled();
}

static void draw_settings_tab() {
    int ms = g_latency_ms.load();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Latency compensation:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(180.0f);
    if (ImGui::SliderInt("##latency", &ms, 0, 250, "%d ms", ImGuiSliderFlags_AlwaysClamp)) g_latency_ms = ms;
    ImGui::Spacing();
    ImGui::TextWrapped("What you hear is a little later than the song clock, so notes you play along to the metronome or "
    "to earlier takes are recorded a bit late. This moves recorded notes earlier by that amount.\n\n"
    "To tune it: record a part, then record a second part on the same notes while the first plays back. "
    "In the Piano Roll the two should start together. If the new notes sit late, raise the value; "
    "if they sit early, lower it. The starting value is the audio buffer size, but PipeWire or "
    "PulseAudio often add more.");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    float mv = g_metro_vol.load() * 100.0f;
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Metronome volume:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(180.0f);
    if (ImGui::SliderFloat("##metvol", &mv, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) g_metro_vol = mv / 100.0f;
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("The metronome ignores the master volume and Mute, so you can record silently to the click.");
    ImGui::PopStyleColor();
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

        const float mix_w = std::max(ImGui::CalcTextSize("Show mix").x, ImGui::CalcTextSize("Hide mix").x) + pad;
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - mix_w));
        if (ImGui::Button(s.show_mix ? "Hide mix###mix" : "Show mix###mix", ImVec2(mix_w, 0)))
            s.show_mix = !s.show_mix;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show or hide this channel's volume, pan and velocity.");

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

        if (s.show_mix) {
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

        }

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
        const int64_t cur_beat = frames_to_ticks(g_song_pos.load()) / PPQ;
        const float x0 = ImGui::GetCursorPosX();
        char pos[48];
        std::snprintf(pos, sizeof pos, "%d:%06.3f  %d.%d", (int)(secs / 60.0), std::fmod(secs, 60.0),
                      (int)(cur_beat / BEATS_PER_BAR) + 1, (int)(cur_beat % BEATS_PER_BAR) + 1);
        ImGui::TextUnformatted(pos);
        // Fixed width so the tempo box doesn't shift, but never narrower than the text itself (bar 1000+, minutes 10+)
        ImGui::SameLine(x0 + std::max(ImGui::CalcTextSize("00:00.000  0000.0").x, ImGui::CalcTextSize(pos).x + gs.ItemSpacing.x));

        ImGui::BeginDisabled(running);                                 // tempo is locked while playing or recording
        float bpm = (float)g_tempo[0].bpm;
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("000.0 BPM").x + gs.FramePadding.x * 2 + 8.0f);
        if (ImGui::DragFloat("##bpm", &bpm, 0.5f, 20.0f, 300.0f, "%.1f BPM", ImGuiSliderFlags_AlwaysClamp))
            s.set_bpm(bpm);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Starting tempo: drag, or Ctrl+click to type a value.\nTempo changes inside the song are in the Tempo tab.\nLocked while playing or recording.");

        ImGui::SameLine();
        bool met = g_metronome.load();
        if (ImGui::Checkbox("Metronome", &met)) g_metronome = met;

        // ---- Tabs ----
        ImGui::Spacing();
        if (ImGui::BeginTabBar("##tabs")) {
            if (ImGui::BeginTabItem("Channels")) { draw_channel_list(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Piano Roll")) { draw_piano_roll(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Notes"))    { draw_notes_tab(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Tempo"))    { draw_tempo_tab(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Project"))  { draw_project_tab(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Settings")) { draw_settings_tab(); ImGui::EndTabItem(); }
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
    const float tog_w = std::max(ImGui::CalcTextSize("Hide piano").x, ImGui::CalcTextSize("Show piano").x) + pad;
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - tog_w));
    if (ImGui::Button(s.show_piano ? "Hide piano###pianotoggle" : "Show piano###pianotoggle", ImVec2(tog_w, 0))) {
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
    char dsp[64];
    std::snprintf(dsp, sizeof(dsp), "DSP %.0f%%   peak %.0f%%   late blocks %d",
                  g_dsp_load.load() * 100.0f, g_dsp_peak.load() * 100.0f, g_late_blocks.load());
    ImGui::ProgressBar(g_dsp_load, ImVec2(-FLT_MIN, 0), dsp);
    ImGui::TextDisabled("Held notes: %d |", (int)s.held.size());
    ImGui::SameLine();
    ImGui::TextDisabled("Velocity: %d |", s.last_velocity);
    ImGui::SameLine();
    ImGui::TextDisabled("CPU: %.1f%% |", st.cpu_percent);
    ImGui::SameLine();
    ImGui::TextDisabled("Memory: %.1f MB", st.rss_mb);

    // ---- File Dialog ----
    draw_file_dialogs(s);

    ImGui::End();
}
