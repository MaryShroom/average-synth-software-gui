#include "ui_internal.h"
#include "audiorec.h"

// ---------------------------------------------------------------- piano roll

constexpr float ROLL_ROW_H_DEF = 14.0f;   // (the old fixed value: the drum rows scale from it)
constexpr float ROLL_KEY_W   = 56.0f;     // keyboard column (stays fixed on the left)
// The keyboard column is at least ROLL_KEY_W wide and wide enough for the lane names of the strip under the roll ("Velocity" is the longest).
float roll_key_w() { return std::max(ROLL_KEY_W, ImGui::CalcTextSize("Velocity").x + 18.0f); }

constexpr float DRUM_ROW_H   = 18.0f;     // drum grid: pixels per drum
constexpr float DRUM_KEY_W   = 150.0f;    // drum grid: name column

// General MIDI percussion names for notes 35..81 (short forms, to fit the name column)
const char* drum_name(int n) {
    static const char* NAMES[] = {
        "Kick 2", "Kick", "Side Stick", "Snare", "Clap", "Snare 2", "Floor Tom L", "Hat Closed", "Floor Tom H", "Hat Pedal",
        "Tom Low", "Hat Open", "Tom Low-Mid", "Tom Hi-Mid", "Crash 1", "Tom High", "Ride 1", "China", "Ride Bell", "Tambourine",
        "Splash", "Cowbell", "Crash 2", "Vibraslap", "Ride 2", "Bongo Hi", "Bongo Lo", "Conga Mute", "Conga Hi", "Conga Lo",
        "Timbale Hi", "Timbale Lo", "Agogo Hi", "Agogo Lo", "Cabasa", "Maracas", "Whistle Short", "Whistle Long", "Guiro Short",
        "Guiro Long", "Claves", "Wood Block Hi", "Wood Block Lo", "Cuica Mute", "Cuica Open", "Triangle Mute", "Triangle Open" };
    static char buf[24];
    if (n >= DRUM_LO && n <= DRUM_HI) return NAMES[n - DRUM_LO];
    std::snprintf(buf, sizeof buf, "Note %d", n);
    return buf;
}

// A note as the program writes it ("C4", "Db5", "Do4", "60", or the user's own name): see notenames.h
static const char* note_name(int n) { return notenames::name(n); }   // custom name, else the pitch the setting writes

static bool is_black_key(int n) { const int k = n % 12; return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; }
constexpr float ROLL_MIN_H = 90.0f;        // the roll never gets less than this: the strip gives way in a short window

// One bar per note of the channel at the note's start, as high as its velocity. It scrolls and zooms with the roll above it.
// Drag a bar to set that note's velocity (when it is selected, all selected notes move by the same amount). Drag over empty space
// to draw one velocity across the notes you pass. canvas_w is the roll's canvas width, vbar the width of the roll's vertical scrollbar
// (the lane gets the same room, so both scroll to exactly the same place).
static void draw_velocity_lane(Synth& s, Track& t, bool can_edit, float key_w, float tick_px, float canvas_w, float vbar, int chn) {
    static int              grab = -1;            // the note whose bar the mouse went down on
    static bool             painting = false;     // the mouse went down on empty space
    static bool             pushed = false;       // this drag has saved its undo step
    static std::vector<int> g_idx, g_orig;        // the notes a bar drag changes and their velocities when the mouse went down
    static int              grab_v0 = 0;
    static float            last_mx = 0.0f;
    ImGuiIO& io = ImGui::GetIO();
    if (!can_edit || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) { grab = -1;  painting = false; }
    if (grab >= (int)t.notes.size()) grab = -1;

    ImGui::SetNextWindowScroll(ImVec2(g_roll_scroll_x, -1.0f));            // the same scroll as the roll, this very frame
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool ok = ImGui::BeginChild("##ctlstrip", ImVec2(0, VEL_LANE_H), ImGuiChildFlags_Borders,
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleVar();
    if (!ok) { ImGui::EndChild(); return; }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();                     // canvas top-left (scroll applied)
    const float  lane_h = ImGui::GetContentRegionAvail().y;
    ImGui::InvisibleButton("##velcanvas", ImVec2(canvas_w + vbar, lane_h));
    const bool hovered = ImGui::IsItemHovered();

    const ImVec2 view_min(origin.x + ImGui::GetScrollX(), origin.y);
    const ImVec2 view_max(view_min.x + ImGui::GetWindowWidth(), view_min.y + lane_h);
    const float x_tick0 = origin.x + key_w;
    const float x_l = view_min.x + key_w;
    const float yt = view_min.y + 6.0f, yb = view_max.y - 5.0f;           // value 127 .. 0
    auto val_y = [&](int v) { return yb - (yb - yt) * (float)v / 127.0f; };
    auto y_val = [&](float y) { return std::clamp((int)std::lround((yb - y) / (yb - yt) * 127.0f), 1, 127); };

    const ImVec2 mp = ImGui::GetMousePos();
    const bool in_plot  = hovered && mp.x > x_l;
    const bool in_label = hovered && mp.x <= x_l;

    // The bar under the mouse: the nearest start within a few pixels (ties: the bar whose top is closest to the mouse)
    int hit = -1;
    if (can_edit && in_plot && grab < 0 && !painting) {
        float best = 1.0e9f;
        for (int i = 0; i < (int)t.notes.size(); ++i) {
            const NoteEvent& n = t.notes[i];
            const float dx = std::fabs(std::floor(x_tick0 + n.start * tick_px) + 0.5f - mp.x);
            if (dx > 4.5f) continue;
            const float score = dx * 100.0f + std::fabs(val_y(n.velocity) - mp.y) * 0.1f;
            if (score <= best) { best = score;  hit = i; }
        }
    }
    if (in_plot) {
        ui_hint("Velocity lane: drag a bar to set a note's velocity (selected notes move together) | drag over empty space to draw velocities across the notes");
        ImGui::SetMouseCursor(hit >= 0 || grab >= 0 ? ImGuiMouseCursor_ResizeNS : ImGuiMouseCursor_Arrow);
    }

    if (can_edit && in_plot && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        pushed = false;
        if (hit >= 0) {
            grab = hit;  grab_v0 = t.notes[hit].velocity;
            g_idx.clear();  g_orig.clear();
            if (t.notes[hit].selected) {
                for (int i = 0; i < (int)t.notes.size(); ++i) if (t.notes[i].selected) { g_idx.push_back(i);  g_orig.push_back(t.notes[i].velocity); }
            } else { g_idx.push_back(hit);  g_orig.push_back(t.notes[hit].velocity); }
        } else { painting = true;  last_mx = mp.x; }
    }
    if (grab >= 0 && can_edit) {
        const int v = y_val(mp.y), delta = v - grab_v0;
        bool changed = false;
        for (size_t k = 0; k < g_idx.size(); ++k)
            if (std::clamp(g_orig[k] + delta, 1, 127) != t.notes[g_idx[k]].velocity) { changed = true;  break; }
        if (changed) {
            if (!pushed) { s.push_undo(s.channel);  pushed = true; }
            for (size_t k = 0; k < g_idx.size(); ++k) t.notes[g_idx[k]].velocity = std::clamp(g_orig[k] + delta, 1, 127);
        }
        ImGui::SetTooltip("%d", t.notes[grab].velocity);
    }
    if (painting && can_edit) {
        const int v = y_val(mp.y);
        const float a = std::min(last_mx, mp.x) - 2.0f, b = std::max(last_mx, mp.x) + 2.0f;
        for (NoteEvent& n : t.notes) {
            const float x = std::floor(x_tick0 + n.start * tick_px) + 0.5f;
            if (x < a || x > b || n.velocity == v) continue;
            if (!pushed) { s.push_undo(s.channel);  pushed = true; }
            n.velocity = v;
        }
        last_mx = mp.x;
        ImGui::SetTooltip("%d", v);
    }

    // ---- draw ----
    dl->PushClipRect(view_min, view_max, true);
    dl->AddRectFilled(view_min, view_max, TC(ROLL_LANE_BG));
    const int64_t t_first = std::max<int64_t>(0, (int64_t)std::floor((x_l - x_tick0) / tick_px));
    const int64_t t_last  = (int64_t)std::ceil((view_max.x - x_tick0) / tick_px);
    draw_beat_lines(dl, t_first, t_last, tick_px, x_tick0, view_min.y, view_max.y);
    for (int v : { 32, 64, 96, 127 })
        dl->AddLine(ImVec2(x_l, std::floor(val_y(v))), ImVec2(view_max.x, std::floor(val_y(v))), TCA(LANE_GUIDE, v == 127 ? 34 : 18));

    for (int pass = 0; pass < 2; ++pass)                                  // selected bars on top
        for (int i = 0; i < (int)t.notes.size(); ++i) {
            const NoteEvent& n = t.notes[i];
            if (n.selected != (pass == 1)) continue;
            const float x = std::floor(x_tick0 + n.start * tick_px);
            if (x < x_l - 4.0f || x > view_max.x + 4.0f) continue;
            const float y = std::floor(val_y(n.velocity));
            const bool active = i == hit || (grab >= 0 && std::find(g_idx.begin(), g_idx.end(), i) != g_idx.end());
            ImU32 col = theme::chan(chn, 1.0f, 0.55f + 0.45f * n.velocity / 127.0f);
            if (n.selected) col = n.pasted ? TC(NOTE_PASTE_FILL) : theme::chan(chn, 0.5f, 1.0f);
            if (active) col = TC(NOTE_SEL_OUTLINE);
            dl->AddRectFilled(ImVec2(x - 1.0f, y), ImVec2(x + 2.0f, yb), col & 0xDDFFFFFF);                  // stem
            dl->AddRectFilled(ImVec2(x - 3.0f, y - 1.0f), ImVec2(x + 4.0f, y + 3.0f), col);              // head
        }

    dl->PopClipRect();
    dl->AddText(ImVec2(x_l + 4.0f, yt), TC(LANE_TEXT), "127");                         // the scale, inside the plot
    dl->AddText(ImVec2(x_l + 4.0f, yb - ImGui::GetTextLineHeight()), TC(LANE_TEXT), "0");
    strip_labels(dl, view_min, view_max, x_l, in_label, t);                // the lane names on the left
    (void)io;
    ImGui::EndChild();
}

// The waveforms of the takes of audio channel `ch` in the box x_l..x_r, top..top+h (the caller sets the clip rectangle); x_tick0 is the screen x of tick 0.
// The selected take (the Audio tab) is outlined thicker. Returns the take under `mouse`, if any. A muted channel is dimmed.
const arec::Take* draw_take_waves(ImDrawList* dl, int ch, float x_tick0, float tick_px, float x_l, float x_r, float top, float h, ImVec2 mouse) {
    const arec::Chan& c = arec::g_chan[ch];
    const int x0 = (int)std::floor(x_l), x1 = (int)std::ceil(x_r);
    const float mid = top + h * 0.5f;
    const bool quiet = c.mute || (arec::any_solo() && !c.solo);                // not heard now: dimmed
    const ImU32 col = quiet ? TCA(REC_OFF, 115) : TCA(REC_ON, 217);
    const arec::Take* tip = nullptr;
    dl->AddLine(ImVec2(x_l, mid), ImVec2(x_r, mid), TCA(LANE_TEXT, 46));
    for (const arec::Take& tk : c.takes) {
        if (!tk.peaks || tk.peaks->empty()) {                                   // no sound file: a red flag at its start, so the take is not invisible
            const float xm = x_tick0 + (float)(tempo_ticks_d((double)tk.start) * tick_px);
            if (xm < x0 - 80.0f || xm > x1) continue;
            const ImU32 red = IM_COL32(230, 90, 75, 255);
            dl->AddLine(ImVec2(xm, top + 1.0f), ImVec2(xm, top + h - 1.0f), red, 2.0f);
            dl->AddText(ImVec2(xm + 4.0f, top + 2.0f), red, "file missing");
            if (mouse.x >= xm - 3.0f && mouse.x <= xm + 80.0f && mouse.y >= top && mouse.y < top + h) tip = &tk;
            continue;
        }
        const std::vector<float>& pk = *tk.peaks;
        const double f0 = (double)tk.start, f1 = f0 + (double)tk.frames;
        const float xa = x_tick0 + (float)(tempo_ticks_d(f0) * tick_px), xb = x_tick0 + (float)(tempo_ticks_d(f1) * tick_px);
        if (xb < x0 || xa > x1) continue;
        dl->AddRectFilled(ImVec2(std::max(xa, (float)x0), top + 1.0f), ImVec2(std::min(xb, (float)x1), top + h - 1.0f), TCA(REC_ON, 20));
        if (mouse.x >= xa && mouse.x <= xb && mouse.y >= top && mouse.y < top + h) tip = &tk;
        for (int x = std::max(x0, (int)std::floor(xa)); x <= std::min(x1, (int)std::ceil(xb)); ++x) {
            const double fa = std::max(f0, tempo_frames_d((double)(x - x_tick0) / tick_px)) - f0;
            const double fb = std::min(f1, tempo_frames_d((double)(x + 1 - x_tick0) / tick_px)) - f0;
            if (fb <= fa) continue;
            size_t b0 = (size_t)((fa + (double)tk.offset) / arec::PEAK_BLOCK), b1 = (size_t)((fb + (double)tk.offset) / arec::PEAK_BLOCK);      // (a trimmed take starts inside its file)
            b1 = std::min(b1, pk.size() / 2 - 1);  b0 = std::min(b0, b1);
            float lo = 0.0f, hi = 0.0f;
            for (size_t b = b0; b <= b1; ++b) { lo = std::min(lo, pk[2 * b]);  hi = std::max(hi, pk[2 * b + 1]); }
            const float amp = h * 0.5f - 2.0f;
            const float yl = mid - std::clamp(hi, -1.0f, 1.0f) * amp, yh = mid - std::clamp(lo, -1.0f, 1.0f) * amp;
            dl->AddLine(ImVec2((float)x + 0.5f, yl), ImVec2((float)x + 0.5f, std::max(yh, yl + 1.0f)), col);
        }
        const bool sel = g_take_ch == ch && g_take_idx == (int)(&tk - c.takes.data());
        if (sel) dl->AddRectFilled(ImVec2(std::max(xa, (float)x0), top + 1.0f), ImVec2(std::min(xb, (float)x1), top + h - 1.0f), TCA(REC_ON, 36));
        dl->AddRect(ImVec2(xa, top + 1.0f), ImVec2(xb, top + h - 1.0f), TCA(REC_ON, sel ? 255 : 128), 0.0f, 0, sel ? 2.0f : 1.0f);
    }
    return tip;
}

// The waveforms of the takes of Rec 1 (upper half) and Rec 2 (lower half) in the box x_l..x_r, top..top+h, and what the mouse does there: a click selects
// a take; a drag moves it along the time line, snapping its start to the roll's Snap step (Del puts it back); right-click opens the cut menu.
// Shared by the piano roll's Audio strip and the Audio tab. `hovered`: the mouse is over the box.
float pad_lane_h(const Synth& s) { return s.pad_hits.empty() ? 0.0f : 16.0f; }

// The Pads channel's hits as small blocks along the bottom edge of the box: a block runs from a pad's start to its stop (a Hold pad's release, a Loop pad's
// second press); a once pad has a short block. One colour per pad. With the transport stopped a block can be dragged (moves the note, snapped to the roll's
// Snap), a Hold / Loop block's left or right edge dragged (start / stop), and right-clicked (delete). The whole drag is one undo step.
// Returns true when the mouse is on a block (the take lanes under it must leave the mouse alone); `tip` gets the text for the tooltip.
static bool draw_pad_hits(ImDrawList* dl, Synth& s, float x_tick0, float tick_px, float x_l, float x_r, float top, float h, bool hovered, std::string& tip) {
    const std::vector<Synth::PadHit>& hv = s.pad_hits;
    struct Drag { int mode = 0; int slot = 0; int64_t on = 0, off = -1;  double grab = 0.0;  int64_t len = 0;  bool changed = false;  bool active = false; };
    static Drag dr;                                                            // mode 1 = move, 2 = left edge, 3 = right edge
    static int ctx_slot = -1;  static int64_t ctx_on = 0;
    const bool stopped = !g_transport_running.load();
    if (hv.empty() && !dr.active) return false;
    const float bh = 11.0f, y1 = top + h - 1.0f, y0 = y1 - bh;
    const ImVec2 mp = ImGui::GetMousePos();
    const bool in_row = hovered && mp.x >= x_l && mp.x <= x_r && mp.y >= y0 - 1.0f && mp.y <= y1 + 1.0f;
    dl->AddRectFilled(ImVec2(x_l, y0 - 1.0f), ImVec2(x_r, y1 + 1.0f), IM_COL32(0, 0, 0, 90));
    bool over = false;  int h_slot = 0, h_mode = 0;  int64_t h_on = 0, h_off = -1;  float h_xa = 0, h_xb = 0;  bool h_found = false;
    static const char* MODES[] = { "once", "hold", "loop" };
    for (size_t i = 0; i < hv.size(); ++i) {
        const Synth::PadHit& h0 = hv[i];
        if (!h0.on) continue;
        const int64_t end = h0.mode != PSM_ONE_SHOT ? s.pad_note_end(h0.slot, h0.tick) : -1;
        const float xa = x_tick0 + (float)h0.tick * tick_px;
        float xb = end >= 0 ? x_tick0 + (float)end * tick_px : xa + std::max(4.0f, tick_px * (float)PPQ * 0.125f);
        if (end < 0 && h0.mode != PSM_ONE_SHOT) xb = x_r;                    // never stopped: it plays to the end
        xb = std::max(xb, xa + 3.0f);
        if (xb < x_l || xa > x_r) continue;
        const float hue = std::fmod((float)h0.slot * 0.137f, 1.0f);
        float r, g, b;  ImGui::ColorConvertHSVtoRGB(hue, 0.55f, 0.95f, r, g, b);
        const bool mine = dr.active && dr.slot == h0.slot && dr.on == h0.tick;
        const ImU32 col = IM_COL32((int)(r * 255), (int)(g * 255), (int)(b * 255), mine ? 255 : 220);
        dl->AddRectFilled(ImVec2(std::max(xa, x_l), y0), ImVec2(std::min(xb, x_r), y1), col);
        if (mine) dl->AddRect(ImVec2(std::max(xa, x_l), y0), ImVec2(std::min(xb, x_r), y1), IM_COL32(255, 255, 255, 255));
        if (in_row && !dr.active && mp.x >= xa && mp.x <= xb && !h_found) {
            h_found = true;  h_slot = h0.slot;  h_on = h0.tick;  h_off = end;  h_mode = h0.mode;  h_xa = xa;  h_xb = xb;
        }
    }
    if (h_found) {
        over = true;
        const bool can_resize = h_mode != PSM_ONE_SHOT && stopped;
        const float edge = std::min(5.0f, (h_xb - h_xa) * 0.3f);
        const int zone = !stopped ? 0 : (can_resize && mp.x <= h_xa + edge) ? 2 : (can_resize && mp.x >= h_xb - edge) ? 3 : 1;
        dl->AddRect(ImVec2(std::max(h_xa, x_l), y0), ImVec2(std::min(h_xb, x_r), y1), IM_COL32(255, 255, 255, 200));
        char t[160];
        std::snprintf(t, sizeof t, "Pad %d.%d (%s)", h_slot / PAD_COUNT + 1, h_slot % PAD_COUNT + 1, MODES[std::clamp(h_mode, 0, 2)]);
        tip = t;
        if (stopped) {
            ImGui::SetMouseCursor(zone == 1 ? ImGuiMouseCursor_Hand : ImGuiMouseCursor_ResizeEW);
            tip += can_resize ? "\nDrag: move | drag an edge: start / stop | right-click: delete" : "\nDrag: move | right-click: delete";
        }
        if (stopped && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            dr = Drag();  dr.active = true;  dr.mode = zone;  dr.slot = h_slot;  dr.on = h_on;  dr.off = h_off;
            dr.grab = (double)(mp.x - x_tick0) / tick_px - (double)h_on;  dr.len = h_off >= 0 ? h_off - h_on : -1;
        }
        if (stopped && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) { ctx_slot = h_slot;  ctx_on = h_on;  ImGui::OpenPopup("##padctx"); }
    }
    if (dr.active) {
        over = true;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || g_transport_running.load() || s.pad_hit_index(dr.slot, true, dr.on) < 0) dr = Drag();
        else {
            ImGui::SetMouseCursor(dr.mode == 1 ? ImGuiMouseCursor_Hand : ImGuiMouseCursor_ResizeEW);
            const int step = roll_snap_step();
            double tk = (double)(mp.x - x_tick0) / tick_px;
            int64_t n_on = dr.on, n_off = dr.off;
            if (dr.mode == 1) {                                                // move: the start follows the mouse, the length stays
                int64_t t0 = std::max<int64_t>(0, (int64_t)std::llround(tk - dr.grab));
                if (step > 1) t0 = snap_round(t0, step);
                n_on = t0;  n_off = dr.len >= 0 ? t0 + dr.len : -1;
            } else {
                int64_t t0 = std::max<int64_t>(0, (int64_t)std::llround(tk));
                if (step > 1) t0 = snap_round(t0, step);
                if (dr.mode == 2) n_on = dr.off >= 0 ? std::min<int64_t>(t0, dr.off - std::max(1, step)) : t0;
                else n_off = std::max<int64_t>(t0, dr.on + std::max(1, step));
                n_on = std::max<int64_t>(0, n_on);
            }
            if (n_on != dr.on || n_off != dr.off) {
                if (!dr.changed) { s.pad_hits_checkpoint();  dr.changed = true; }
                s.pad_note_set(dr.slot, dr.on, dr.off, n_on, n_off);
                dr.on = n_on;  dr.off = n_off;
            }
            char pb[40];  fmt_pos(pb, sizeof pb, dr.on);
            char t[120];
            if (dr.off >= 0) { char pe[40];  fmt_pos(pe, sizeof pe, dr.off);  std::snprintf(t, sizeof t, "Pad %d.%d: %s to %s", dr.slot / PAD_COUNT + 1, dr.slot % PAD_COUNT + 1, pb, pe); }
            else std::snprintf(t, sizeof t, "Pad %d.%d: starts at %s", dr.slot / PAD_COUNT + 1, dr.slot % PAD_COUNT + 1, pb);
            tip = t;
        }
    }
    if (ImGui::BeginPopup("##padctx")) {
        if (ImGui::MenuItem("Delete this pad hit")) s.delete_pad_note(ctx_slot, ctx_on);
        ImGui::TextDisabled("(one undo step: Undo in the Pads strip)");
        ImGui::EndPopup();
    }
    return over;
}

void take_lanes_ui(ImDrawList* dl, Synth& syn, float x_tick0, float tick_px, float x_l, float x_r, float top, float h, bool hovered) {
    const ImVec2 mp = ImGui::GetMousePos();
    dl->PushClipRect(ImVec2(x_l, top), ImVec2(x_r, top + h), true);
    const float half = (h - 4.0f - pad_lane_h(syn)) * 0.5f;                       // Rec 1 and Rec 2 share the height; the Pads blocks have a row of their own under them
    const arec::Take* tip = nullptr;  int tip_ch = 0;
    for (int ch = 0; ch < arec::CHANNELS; ++ch) {
        const arec::Take* hit = draw_take_waves(dl, ch, x_tick0, tick_px, x_l, x_r, top + 2.0f + half * ch, half, hovered ? mp : ImVec2(-1e9f, -1e9f));
        if (hit) { tip = hit;  tip_ch = ch; }
    }
    std::string pad_tip;
    const bool pad_hot = draw_pad_hits(dl, syn, x_tick0, tick_px, x_l, x_r, top, h, hovered, pad_tip);
    dl->PopClipRect();
    if (pad_hot) tip = nullptr;                                                   // (the mouse is the blocks')
    if (!pad_tip.empty()) ImGui::SetTooltip("%s", pad_tip.c_str());
    static int d_ch = -1, d_idx = -1;  static double d_grab = 0.0;  static int64_t d_orig = 0;  static bool d_moved = false;
    if (tip && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        g_take_ch = tip_ch;  g_take_idx = (int)(tip - arec::g_chan[tip_ch].takes.data());
        if (!arec::recording()) {
            d_ch = g_take_ch;  d_idx = g_take_idx;  d_orig = tip->start;  d_moved = false;
            d_grab = (double)(mp.x - x_tick0) / tick_px - tempo_ticks_d((double)tip->start);       // where in the take the mouse took hold
        }
    }
    bool moving = false;
    if (d_ch >= 0) {
        g_take_drag_frame = ImGui::GetFrameCount();                                          // (Del puts the take back: it must not delete notes too)
        const std::vector<arec::Take>& tv = arec::g_chan[d_ch].takes;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || d_idx >= (int)tv.size()) d_ch = -1;
        else if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) { arec::move_take(d_ch, d_idx, d_orig);  if (d_moved) arec::undo_drop_last();  d_ch = -1; }
        else if (d_moved || ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
            if (!d_moved) arec::undo_mark();                                                     // the whole drag is one undo step (Audio tab: Ctrl+Z)
            d_moved = true;  moving = true;
            double tk = (double)(mp.x - x_tick0) / tick_px - d_grab;
            const int step = roll_snap_step();
            if (step > 1) tk = (double)snap_round((int64_t)std::llround(tk), step);
            const int64_t f = std::max<int64_t>(0, (int64_t)std::llround(tempo_frames_d(std::max(0.0, tk))));
            if (f != tv[d_idx].start) { d_idx = arec::move_take(d_ch, d_idx, f);  g_take_ch = d_ch;  g_take_idx = d_idx; }
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            const arec::Take& mt = arec::g_chan[d_ch].takes[d_idx];
            char pb[40];  fmt_pos(pb, sizeof pb, frames_to_ticks(mt.start));
            ImGui::SetTooltip("Rec %d: starts at %s", d_ch + 1, pb);
        }
    }
    if (tip && !moving && !tip->data) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::SetTooltip("Rec %d: %s\nThe sound file is missing: put it back in the samples folder, or relink it in the Audio tab.", tip_ch + 1, tip->file.c_str());
    } else if (tip && !moving) {
        const double sec = (double)tip->frames / std::max(1, g_sample_rate);
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::SetTooltip("Rec %d: %s\n%.1f s\nClick: select it | drag: move it (snaps to the roll's Snap) | Del while dragging: put it back | right-click: split, trim, delete", tip_ch + 1, tip->file.c_str(), sec);
    }
    {   // right-click on a take: the cut menu, at the mouse position (snapped to the roll's Snap)
        static int cm_ch = -1, cm_idx = -1;  static int64_t cm_at = 0;
        if (tip && !moving && !arec::recording() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            cm_ch = tip_ch;  cm_idx = (int)(tip - arec::g_chan[tip_ch].takes.data());
            g_take_ch = cm_ch;  g_take_idx = cm_idx;
            double tk = (double)(mp.x - x_tick0) / tick_px;
            const int step = roll_snap_step();
            if (step > 1) tk = (double)snap_round((int64_t)std::llround(tk), step);
            cm_at = std::max<int64_t>(0, (int64_t)std::llround(tempo_frames_d(std::max(0.0, tk))));
            ImGui::OpenPopup("##takectx");
        }
        if (ImGui::BeginPopup("##takectx")) {
            take_cut_menu(cm_ch, cm_idx, cm_at, "here", nullptr);
            ImGui::EndPopup();
        }
    }
}

// The waveforms of the recorded audio takes, Rec 1 on top and Rec 2 below, on the same time line as the roll (view only: the takes are
// moved in the file list, not here). Each pixel column draws the min..max of the peak blocks it covers, so zooming never costs more
// than one pass over the visible part of a take.
static void draw_audio_strip(Synth& syn, float key_w, float tick_px, float canvas_w, float vbar, Track& t) {
    ImGui::SetNextWindowScroll(ImVec2(g_roll_scroll_x, -1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool ok = ImGui::BeginChild("##ctlstrip", ImVec2(0, VEL_LANE_H), ImGuiChildFlags_Borders,
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleVar();
    if (!ok) { ImGui::EndChild(); return; }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float  lane_h = ImGui::GetContentRegionAvail().y;
    ImGui::InvisibleButton("##audiocanvas", ImVec2(canvas_w + vbar, lane_h));
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 view_min(origin.x + ImGui::GetScrollX(), origin.y);
    const ImVec2 view_max(view_min.x + ImGui::GetWindowWidth(), view_min.y + lane_h);
    const float x_tick0 = origin.x + key_w, x_l = view_min.x + key_w;
    const ImVec2 mp = ImGui::GetMousePos();
    take_lanes_ui(dl, syn, x_tick0, tick_px, x_l, view_max.x - vbar, view_min.y, lane_h, hovered);
    strip_labels(dl, view_min, view_max, x_l, hovered && mp.x <= x_l, t);
    ImGui::EndChild();
}

// The grid controller points are drawn on: the snap (never finer than 1/32), and with Snap Off one point per pixel at the current zoom
// (about 12 ticks at 80 px/beat, 3 at 300 px/beat; never below one tick), so zooming in draws finer without a point per tick.
int ctl_draw_step(int snap_ticks, float tick_px) {
    if (snap_ticks > 1) return std::max(snap_ticks, PPQ / 8);
    return std::max(1, (int)std::lround(1.0f / std::max(tick_px, 1.0e-4f)));
}

void draw_piano_roll(Synth& s) {
    static const char* SNAP_NAMES[] = { "1/4", "1/8", "1/16", "1/32", "Off" };
    static const int   SNAP_TICKS[] = { PPQ, PPQ / 2, PPQ / 4, PPQ / 8, 1 };
    int&           snap_idx    = g_prefs.snap_idx;   // 1/16 by default; these four live in g_prefs so they are saved
    float&         ppb         = g_prefs.zoom;       // pixels per beat (zoom)
    static int     drag_note   = -1;          // the note the mouse went down on (-1 = no drag)
    static int     drag_mode   = 0;           // 1 = move, 2 = resize
    static bool    drag_new    = false;       // the note was just created by this click
    static bool    drag_pushed = false;       // this drag has already saved its undo step
    static int64_t drag_dt     = 0;           // move: ticks between the mouse and the note start
    static std::vector<int>       drag_idx;   // the notes this drag changes: the selection
    static std::vector<NoteEvent> drag_orig;  // ... as they were when the mouse went down
    static NoteEvent drag_anchor{};           // the note under the mouse
    static int     aud_pitch   = -1;          // pitch being auditioned
    static bool    marquee     = false;       // Shift+drag on empty space: rubber-band selection
    static bool    marq_add    = false;       // Ctrl held: add to the selection instead of replacing it
    static float   marq_t0 = 0, marq_p0 = 0;  // marquee start: ticks, pitch (note n spans n .. n+1)
    static bool    seek_drag   = false;       // the mouse went down on the ruler
    static bool    ctl_strip   = true;        // the strip under the roll: Velocity, or one controller lane of the Control tab
    static bool    drum_grid   = true;        // drum kit selected: show the drum grid (button to turn it off)
    static bool    last_drum   = false;       // was the drum grid showing last frame (to reset the scroll when it changes)
    static bool    paint       = false;       // drum grid: the mouse went down on an empty cell and paints hits along the row
    static int     paint_note  = 0;           // ... on this row
    static int64_t paint_tick  = 0;           // ... the last cell it filled
    bool&          ghost       = g_prefs.ghost;      // faint notes of the other channels
    static int     pending     = 0;           // 1 = undo, 2 = redo (from the buttons, done at the start of the next frame)
    static int64_t view_l = 0, view_r = 0;    // the ticks in view (from the previous frame): where Ctrl+V pastes
    static int     view_lo = 0, view_hi = 127;   // the pitches in view (same idea)
    bool&          pencil      = g_prefs.pencil;     // true: click on empty space adds a note; false: cursor mode (select)

    const ImGuiIO& io = ImGui::GetIO();
    const bool running  = g_transport_running.load();
    const bool can_edit = !running;

    auto do_paste = [&]() {                   // where the copied notes came from if that is in view, else into the view
        const bool origin_in_view = s.clip_origin + s.clip_span >= view_l && s.clip_origin <= view_r;
        int shift = 0;
        if (s.clip_hi < view_lo || s.clip_lo > view_hi)
            shift = (view_lo + view_hi) / 2 - (s.clip_lo + s.clip_hi) / 2;
        shift = std::clamp(shift, -s.clip_lo, 127 - s.clip_hi);
        s.paste(origin_in_view ? s.clip_origin : (view_l + PPQ - 1) / PPQ * PPQ, shift);
    };

    // ---- shortcuts (before anything holds a reference to a track: undo can change the selected channel) ----
    const bool strip_focus = g_strip_hover && ctl_strip, strip_busy = g_strip_drag && ctl_strip;     // from the last frame
    g_strip_hover = g_strip_drag = false;
    if (can_edit && drag_note < 0 && !marquee && !strip_busy && !io.WantTextInput) {
        int cmd = pending;
        if (io.KeyCtrl) {
            if (ImGui::IsKeyPressed(ImGuiKey_Z)) cmd = io.KeyShift ? 2 : 1;
            if (ImGui::IsKeyPressed(ImGuiKey_Y)) cmd = 2;
            if (ImGui::IsKeyPressed(ImGuiKey_C, false)) s.copy_selection(false);
            if (ImGui::IsKeyPressed(ImGuiKey_X, false)) s.copy_selection(true);
            if (ImGui::IsKeyPressed(ImGuiKey_V, false)) do_paste();
            if (ImGui::IsKeyPressed(ImGuiKey_A, false)) s.select_all();
            if (ImGui::IsKeyPressed(ImGuiKey_D, false)) s.select_none();
        }
        if ((ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace)) && g_take_drag_frame != ImGui::GetFrameCount()) s.delete_selected();
        if (strip_focus && g_strip_lane == CTL_COUNT) { if (cmd == 1) s.tempo_undo(); else if (cmd == 2) s.tempo_redo(); }   // the Tempo lane
        else if (strip_focus) { if (cmd == 1) s.ctl_undo(); else if (cmd == 2) s.ctl_redo(); }                 // the mouse is over the Control strip
        else             { if (cmd == 1) s.undo();     else if (cmd == 2) s.redo(); }
    }
    pending = 0;

    Track& t = s.tracks[s.channel];
    const int  step     = SNAP_TICKS[snap_idx];
    if (!can_edit) { drag_note = -1; marquee = false; paint = false; }

    // ---- drum grid: when the channel plays a drum kit, the roll becomes one named row per drum, with one-step hits ----
    const bool is_kit = s.is_drum_channel(s.channel);
    const bool drum   = is_kit && drum_grid;
    int top_note = 127, bot_note = 0;                                     // the rows shown (the piano roll shows all 128)
    static const Synth::KeyInfo no_keys;
    const Synth::KeyInfo& ki = drum ? s.key_info(s.cur().preset) : no_keys;   // the keys this kit provides, with their names
    if (drum) {
        top_note = ki.any ? ki.hi : DRUM_HI;  bot_note = ki.any ? ki.lo : DRUM_LO;   // the kit's own keys (GM map if unknown); widened for notes outside
        for (const NoteEvent& n : t.notes) { top_note = std::max(top_note, n.note);  bot_note = std::min(bot_note, n.note); }
    }
    const int   nrows = top_note - bot_note + 1;
    const float RH = g_prefs.roll_row_h;                                  // pixels per semitone (Height slider)
    const float row_h = drum ? std::floor(RH * DRUM_ROW_H / ROLL_ROW_H_DEF) : RH;
    const float key_w = drum ? DRUM_KEY_W : roll_key_w();
    const int   cell  = step >= PPQ / 8 ? step : PPQ / 4;                 // a hit is one cell wide (snap size; 1/16 if snap is off)
    const int   gstep = drum ? cell : step;                               // the grid that clicks and drags snap to
    if (drag_note >= (int)t.notes.size()) drag_note = -1;

    // ---- controls ----
    bool any_sel = false;
    const bool cursor_mode = (!pencil) != io.KeyShift;    // the mode in effect: the chosen one, swapped while Shift is held
    for (const NoteEvent& n : t.notes) if (n.selected) { any_sel = true; break; }

    const TbWrap tbw;                                                      // the toolbar wraps (see TbWrap)
    auto tb_next = [&](float w, float prev = -1.0f) { tbw.next(w, prev); };
    auto tb_sep  = [&](float w) { tbw.sep(w); };
    auto tb_chk  = &TbWrap::chk;
    auto tb_txt  = &TbWrap::txt;

    LabelIcon(IC_SNAP, "Snap:", "Snap: the grid that notes snap to (Off = no grid).");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    ImGui::Combo("##snap", &snap_idx, SNAP_NAMES, IM_ARRAYSIZE(SNAP_NAMES));
    {   // the song's key: shades the notes of the scale in the roll, and is written to a .mid as its key signature
        const float kw = ImGui::CalcTextSize("Key:").x + ImGui::GetStyle().ItemSpacing.x * 3.0f + 54.0f + 84.0f;
        tb_sep(kw);
        ImGui::TextUnformatted("Key:");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The song's key. It never changes a note: the notes of its scale are tinted in the roll,\nand it is saved in the project and in an exported .mid (key signature).");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(54.0f);
        if (ImGui::BeginCombo("##keyroot", s.key_root < 0 ? "None" : key_root_name(s.key_root))) {
            if (ImGui::Selectable("None", s.key_root < 0)) s.key_root = -1;
            for (int k = 0; k < 12; ++k) if (ImGui::Selectable(key_root_name(k), s.key_root == k)) s.key_root = k;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(84.0f);
        ImGui::BeginDisabled(s.key_root < 0);
        if (ImGui::BeginCombo("##keymode", s.key_minor ? "minor" : "major")) {
            if (ImGui::Selectable("major", !s.key_minor)) s.key_minor = false;
            if (ImGui::Selectable("minor", s.key_minor)) s.key_minor = true;
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
    }
    tb_sep(label_icon_w(IC_ZOOM, "Zoom:") + ImGui::GetStyle().ItemSpacing.x + 120.0f);
    LabelIcon(IC_ZOOM, "Zoom:", "Zoom: pixels per beat (Ctrl+wheel over the roll does the same).");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::SliderFloat("##zoom", &ppb, 20.0f, 300.0f, "%.0f px/beat");
    tb_sep(label_icon_w(IC_HEIGHT, "Height:") + ImGui::GetStyle().ItemSpacing.x + 90.0f);
    LabelIcon(IC_HEIGHT, "Height:", "Height: of a key row (vertical zoom).");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    ImGui::SliderFloat("##rowh", &g_prefs.roll_row_h, 10.0f, 80.0f, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Height of a key row (vertical zoom). The drum grid follows it.");
    tb_next(icon_btn_w(IC_QUANTIZE, "Quantize"));
    ImGui::BeginDisabled(!can_edit || t.notes.empty() || step <= 1);
    if (IconButton("quantize", IC_QUANTIZE, "Quantize")) {
        s.push_undo(s.channel);
        quantize_track(t, step);
        s.status = "Quantized channel " + std::to_string(s.channel + 1) + " to " + SNAP_NAMES[snap_idx];
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Quantize: move every note's start and length to the nearest snap step.");
    tb_next(icon_available(IC_GHOST) ? icon_btn_w(IC_GHOST, "") : tb_chk("Ghost notes"));
    ImGui::BeginDisabled(drum);                                           // other channels' notes don't fit the drum rows
    if (icon_available(IC_GHOST)) { if (IconButton("ghost", IC_GHOST, "Ghost notes", ghost)) ghost = !ghost; }
    else CheckBox("Ghost notes", &ghost);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Ghost notes: show the other channels' notes faintly, in their channel colour.\nThey can't be edited from here.");
    tb_next(icon_available(IC_CONTROL) ? icon_btn_w(IC_CONTROL, "") : tb_chk("Control"));
    if (icon_available(IC_CONTROL)) { if (IconButton("ctlstrip", IC_CONTROL, "Control", ctl_strip)) ctl_strip = !ctl_strip; }
    else CheckBox("Control", &ctl_strip);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Control: show the strip under the roll. Click a lane name on its left:\n"
                          "Velocity: one bar per note, drag a bar to change its velocity (selected notes move together)\n"
                          "Bend, Mod, Sustain, Volume, Pan: draw with the pencil, right-drag erases; the same data as the Control tab\n"
                          "Ctrl+Z over a controller lane undoes controller edits.\n"
                          "The strip hides while the window is too short to leave room for the roll.");

    // second row: edit buttons and the mode
    auto tip = [](const char* text) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", text);
    };
    ImGui::BeginDisabled(!can_edit || s.undo_stack.empty());
    if (IconButton("undo", IC_UNDO, "Undo")) pending = 1;
    ImGui::EndDisabled();
    tip("Undo (Ctrl+Z)");
    tb_next(icon_btn_w(IC_REDO, "Redo"));
    ImGui::BeginDisabled(!can_edit || s.redo_stack.empty());
    if (IconButton("redo", IC_REDO, "Redo")) pending = 2;
    ImGui::EndDisabled();
    tip("Redo (Ctrl+Y or Ctrl+Shift+Z)");

    tb_sep(icon_btn_w(IC_CUT, "Cut"));
    ImGui::BeginDisabled(!can_edit || !any_sel);
    if (IconButton("cut", IC_CUT, "Cut")) s.copy_selection(true);
    ImGui::EndDisabled();
    tip("Cut: copy the selected notes and remove them (Ctrl+X).");
    tb_next(icon_btn_w(IC_COPY, "Copy"));
    ImGui::BeginDisabled(!can_edit || !any_sel);
    if (IconButton("copy", IC_COPY, "Copy")) s.copy_selection(false);
    ImGui::EndDisabled();
    tip("Copy the selected notes (Ctrl+C).");
    tb_next(icon_btn_w(IC_PASTE, "Paste"));
    ImGui::BeginDisabled(!can_edit || s.clipboard.empty());
    if (IconButton("paste", IC_PASTE, "Paste")) do_paste();
    ImGui::EndDisabled();
    tip("Paste: where they came from, or into the current view if that is scrolled out of sight (Ctrl+V).");
    tb_next(icon_btn_w(IC_DELETE, "Delete"));
    ImGui::BeginDisabled(!can_edit || !any_sel);
    if (IconButton("delete", IC_DELETE, "Delete")) s.delete_selected();
    ImGui::EndDisabled();
    tip("Delete the selected notes (Delete or Backspace).");
    tb_next(icon_btn_w(IC_REPEAT, "Repeat..."));
    ImGui::BeginDisabled(!can_edit || !any_sel);
    if (IconButton("repeat", IC_REPEAT, "Repeat...")) ImGui::OpenPopup("##repeat");
    ImGui::EndDisabled();
    tip("Repeat...: repeat the selected notes N times, one copy after another (real notes, one undo step).");
    const float repeat_right = ImGui::GetItemRectMax().x;                  // (the popup below changes "the last item")
    if (ImGui::BeginPopup("##repeat")) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();   // Esc closes it (the program takes the key from ImGui otherwise)
        static int times = 3;
        static int unit  = 0;
        ImGui::TextDisabled("Repeat the selection");
        ImGui::SetNextItemWidth(110.0f);
        ImGui::InputInt("times", &times, 1, 4);
        times = std::clamp(times, 1, 64);
        ImGui::SetNextItemWidth(150.0f);
        ImGui::Combo("spacing", &unit, "Whole bars\0Beats\0Exact length\0");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("How far apart the copies are, from the first selected note to the end of the last one:\n"
                              "Whole bars: rounded up to a bar, so a phrase stays on the bar lines\n"
                              "Beats: rounded up to a beat\n"
                              "Exact length: no rounding");
        if (ImGui::Button("Repeat", ImVec2(110.0f, 0))) { s.repeat_selection(times, unit); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
    tb_next(icon_btn_w(IC_LOOP_IT, "Loop it"), repeat_right);
    ImGui::BeginDisabled(!any_sel);
    if (IconButton("loopit", IC_LOOP_IT, "Loop it")) {
        int64_t first = INT64_MAX, last = 0;
        for (const NoteEvent& n : t.notes) if (n.selected && n.length > 0) { first = std::min(first, n.start);  last = std::max(last, n.start + n.length); }
        if (first != INT64_MAX) {                                          // whole bars around the selection
            s.set_loop(g_tsmap.bar_start(first), g_tsmap.ceil_bar(last), true);
        }
    }
    ImGui::EndDisabled();
    tip("Loop it: loop the bars the selected notes are in (turns the loop on). Works while playing, too.");

    tb_sep(icon_btn_w(IC_SELECT_ALL, "All"));
    ImGui::BeginDisabled(!can_edit || t.notes.empty());
    if (IconButton("selall", IC_SELECT_ALL, "All")) s.select_all();
    ImGui::EndDisabled();
    tip("Select all: every note in this channel (Ctrl+A).");
    tb_next(icon_btn_w(IC_DESELECT, "Deselect"));
    ImGui::BeginDisabled(!can_edit || !any_sel);
    if (IconButton("deselect", IC_DESELECT, "Deselect")) s.select_none();
    ImGui::EndDisabled();
    tip("Deselect: clear the selection (Ctrl+D).");

    tb_sep(icon_btn_w(IC_PENCIL, "Pencil"));
    auto mode_button = [&](const char* id, Icon ic, const char* label, bool active, const char* text) {
        const bool clicked = IconButton(id, ic, label, active);
        tip(text);
        return clicked;
    };
    if (mode_button("pencil", IC_PENCIL, "Pencil", !cursor_mode, "Pencil mode: click on empty space to write a note (drag right to lengthen).\nHold Shift to use the other mode.")) pencil = true;
    tb_next(icon_btn_w(IC_CURSOR, "Cursor"));
    if (mode_button("cursor", IC_CURSOR, "Cursor", cursor_mode, "Cursor mode: click on empty space to deselect, drag to select a box.\nNotes can still be moved, resized and right-click deleted.\nHold Shift to use the other mode.")) pencil = false;
    if (is_kit) {                                                         // only when a drum kit is selected
        tb_next(icon_btn_w(IC_DRUM_GRID, "Drum grid"));
        if (mode_button("drumgrid", IC_DRUM_GRID, "Drum grid", drum_grid, "Drum kit: one row per drum, one-step hits. Click a cell to add or remove a hit,\ndrag along a row to paint. Turn off to see the normal piano roll.")) drum_grid = !drum_grid;
        const Synth::KeyInfo& kk = s.key_info(s.cur().preset);
        if (kk.any) { char kb[48];  std::snprintf(kb, sizeof kb, "%d sounds, keys %d-%d", kk.count, kk.lo, kk.hi);  tb_next(tb_txt(kb));  ImGui::TextDisabled("%s", kb); }
    }

    tb_next(icon_btn_w(IC_HELP, "(?)"));
    IconButton("##tbhelp", IC_HELP, "(?)");
    if (ImGui::IsItemHovered())
        WrappedTooltip("Drum kit selected: the drum grid. Pencil: click a cell to add a hit, click it again to remove it,\n"
                          "drag along a row to paint hits. Cursor: select and move hits. (Button 'Drum grid' switches it off.)\n"
                          "Pencil mode: click empty space to add a note (drag right to lengthen)\n"
                          "Cursor mode: click empty space to deselect, drag to select a box (Ctrl: add to the selection)\n"
                          "Drag a note: move it (all selected notes move together)\n"
                          "Drag its right edge: resize\n"
                          "Click a note: select it. Ctrl+click: add to / remove from the selection\n"
                          "Hold Shift: use the other mode while it is held (Pencil <-> Cursor)\n"
                          "Right-click a note: delete it\n"
                          "Ctrl+A select all, Ctrl+D select none, Delete delete selected\n"
                          "Ctrl+C copy, Ctrl+X cut, Ctrl+V paste\n"
                          "Ctrl+Z undo, Ctrl+Y or Ctrl+Shift+Z redo\n"
                          "Click or drag on the ruler: set the start position (Play and Rec begin there; works while playing)\n"
                          "Right-drag on the ruler: mark the loop region; right-click on the ruler clears it\n"
                          "Ctrl+wheel: zoom");
    if (!can_edit) { tb_next(tb_txt("locked while playing"));  ImGui::TextDisabled("locked while playing"); }

    // ---- canvas size ----
    const int64_t cur_tick = frames_to_ticks(g_song_pos.load());
    const int64_t total_ticks = canvas_ticks(t, running, cur_tick, ppb / PPQ);
    roll_view_bar(s, ppb, total_ticks, cur_tick, key_w);                   // before tick_px: a zoom from the bar counts this frame
    const float tick_px  = ppb / PPQ;
    const float canvas_w = key_w + total_ticks * tick_px;
    const float canvas_h = ROLL_RULER_H + nrows * row_h;

    static float last_row_h = 0.0f, last_sy = 0.0f;                         // a new row height: keep the same keys in the middle of the view
    float req_y = -1.0f;
    if (last_row_h > 0.0f && std::fabs(row_h - last_row_h) > 0.01f && drum == last_drum) {
        const float half = ImGui::GetContentRegionAvail().y * 0.5f;
        req_y = std::max(0.0f, (last_sy + half - ROLL_RULER_H) * row_h / last_row_h + ROLL_RULER_H - half);
    }
    last_row_h = row_h;
    if (g_view_req_x >= 0.0f || req_y >= 0.0f) ImGui::SetNextWindowScroll(ImVec2(g_view_req_x, req_y));   // the view bar's scroll / the height change, this very frame
    g_view_req_x = -1.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const float lane_cost = VEL_LANE_H + ImGui::GetStyle().ItemSpacing.y;
    const float roll_room = ImGui::GetContentRegionAvail().y;
    const bool show_strip = ctl_strip && roll_room - lane_cost >= ROLL_MIN_H;   // in a short window the strip gives way: the roll keeps its room
    const int  strips = show_strip ? 1 : 0;
    const bool child_ok = ImGui::BeginChild("##roll", ImVec2(0, strips ? -(float)strips * lane_cost : 0.0f),
                                            ImGuiChildFlags_Borders);                       // no horizontal scroll bar: the view bar scrolls (the wheel and Follow still do)
    ImGui::PopStyleVar();
    if (!child_ok) { ImGui::EndChild(); return; }
    g_roll_view_w = ImGui::GetContentRegionAvail().x - key_w;

    if (ImGui::IsWindowAppearing() || drum != last_drum)                  // first time, or the view changed kind
        ImGui::SetScrollY(drum ? canvas_h : (127 - 84) * RH);       // drums: the bottom (kick, snare, hats); piano: around C4..C6
    if (ImGui::IsWindowAppearing()) { ImGui::SetScrollX(g_roll_scroll_x);  g_follow_expect = -1.0f; }   // where the Control tab left it
    last_drum = drum;

    const ImVec2 origin = ImGui::GetCursorScreenPos();                    // canvas top-left (scroll applied)
    ImGui::InvisibleButton("##canvas", ImVec2(canvas_w, canvas_h));
    const bool hovered = ImGui::IsItemHovered();

    const ImVec2 view_min(origin.x + ImGui::GetScrollX(), origin.y + ImGui::GetScrollY());   // visible area
    const ImVec2 view_max(view_min.x + ImGui::GetWindowWidth(), view_min.y + ImGui::GetWindowHeight());
    const float x_tick0 = origin.x + key_w;                          // x of tick 0
    const float row0_y  = origin.y + ROLL_RULER_H;                        // y of the top row (note top_note)
    const float x_l = view_min.x + key_w;
    const float x_r = std::min(view_max.x, origin.x + canvas_w);

    // ---- mouse -> tick / note ----
    const ImVec2 mp = ImGui::GetMousePos();
    const float  mx = mp.x - x_tick0;
    const int64_t m_tick = (int64_t)std::floor(mx / tick_px);
    const int m_note = std::clamp(top_note - (int)std::floor((mp.y - row0_y) / row_h), bot_note, top_note);
    const float m_pitch = (top_note + 1.0f) - (mp.y - row0_y) / row_h;    // note n spans n .. n+1
    const bool in_area  = hovered && mp.x > x_l && mp.y > view_min.y + ROLL_RULER_H;
    const bool in_mrow  = in_marker_row(mp, view_min.y, x_l, hovered);
    const bool in_ruler = hovered && mp.x > x_l && mp.y >= view_min.y && mp.y < view_min.y + ROLL_RULER_H && !in_mrow;
    if (in_ruler) ui_hint("Ruler: click or drag = start position (jumps while playing) | double-click = time signature from that bar | right-drag = loop region, right-click clears it | Ctrl+wheel zooms");
    else if (in_area) ui_hint(drum && !cursor_mode ? "Drum grid: click to add or remove a hit, drag to paint | Shift = cursor mode | Ctrl+wheel zooms"
                            : !cursor_mode ? "Pencil: click to add a note (drag = length) | drag a note to move it, its end to resize | right-click deletes | Ctrl+click selects | Shift = cursor"
                                           : "Cursor: drag a box to select (Ctrl adds) | drag a note to move it | right-click deletes | Shift = pencil | Ctrl+wheel zooms");

    if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f)
        ppb = std::clamp(ppb * (io.MouseWheel > 0 ? 1.15f : 1.0f / 1.15f), 20.0f, 300.0f);
    else if (hovered && (io.MouseWheelH != 0.0f || (io.KeyShift && io.MouseWheel != 0.0f))) follow_user_scrolled();   // sideways wheel: by hand

    auto note_len = [&](const NoteEvent& n) { return n.length < 0 ? std::max<int64_t>(1, cur_tick - n.start) : n.length; };

    int hit = -1;  bool edge = false;                                     // note under the mouse
    if (in_area) {
        for (int i = (int)t.notes.size() - 1; i >= 0; --i) {
            const NoteEvent& n = t.notes[i];
            if (n.note != m_note) continue;
            const float a = n.start * tick_px, b = (n.start + (drum ? cell : note_len(n))) * tick_px;   // px from tick 0
            if (mx >= a && mx <= b) { hit = i; edge = !drum && (b - a) > 14.0f && (b - mx) < 6.0f && n.length >= 0; break; }
        }
    }

    // ---- autoscroll: while dragging near (or past) the edge of the view, the view follows the mouse ----
    if ((drag_note >= 0 || marquee || seek_drag || paint) && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
        const float zone = 28.0f, max_speed = 900.0f;                     // edge band in pixels; pixels per second at full tilt
        auto tilt = [&](float pos, float lo, float hi) {                  // -1 .. +1: how far into the band, towards lo or hi
            if (pos < lo + zone) return -std::min(1.0f, (lo + zone - pos) / zone);
            if (pos > hi - zone) return  std::min(1.0f, (pos - (hi - zone)) / zone);
            return 0.0f;
        };
        const float tx = tilt(mp.x, x_l, view_max.x);
        const float ty = tilt(mp.y, view_min.y + ROLL_RULER_H, view_max.y);
        if (tx != 0.0f) { follow_user_scrolled();  ImGui::SetScrollX(std::max(0.0f, ImGui::GetScrollX() + tx * max_speed * io.DeltaTime)); }
        if (ty != 0.0f && !seek_drag) ImGui::SetScrollY(std::max(0.0f, ImGui::GetScrollY() + ty * max_speed * io.DeltaTime));
    }

    // ---- seeking: click or drag on the ruler sets the start position (and jumps, while playing) ----
    if (hovered && mp.x > x_l && mp.y >= view_min.y && mp.y < view_min.y + ROLL_RULER_H && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) ruler_hover_tip(m_tick, ruler_step(step));
    if (in_ruler) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (in_ruler && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !s.recording) seek_drag = true;
    if (seek_drag) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !s.recording) {
            const int64_t tk = snap_round(m_tick, ruler_step(step));
            if (tk != s.play_from || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { s.seek(tk);  g_follow_paused = false; }
        } else seek_drag = false;
    }
    if (in_ruler && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !s.recording && !g_transport_running.load()) g_ts_edit_bar = g_tsmap.pos(g_tsmap.bar_start(std::max<int64_t>(0, m_tick))).bar;   // double-click: time signature from this bar
    loop_ruler_mouse(s, in_ruler, m_tick);
    marker_ruler_ui(s, in_mrow, mp, x_tick0, tick_px, m_tick);

    // ---- editing ----
    if (can_edit && in_area) {
        if (hit >= 0) ImGui::SetMouseCursor(edge ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (hit >= 0 && io.KeyCtrl) {
                t.notes[hit].selected = !t.notes[hit].selected;           // Ctrl+click: toggle, no drag
                t.notes[hit].pasted   = false;
            } else if (hit >= 0 && drum && !cursor_mode) {                // drum grid, pencil: clicking a hit removes it
                s.push_undo(s.channel);
                t.notes.erase(t.notes.begin() + hit);
                hit = -1;
            } else if (hit >= 0) {
                if (!t.notes[hit].selected) { s.select_none(); t.notes[hit].selected = true; }
                drag_note = hit;  drag_mode = edge ? 2 : 1;  drag_new = false;  drag_pushed = false;
                drag_dt = m_tick - t.notes[hit].start;
                drag_idx.clear();  drag_orig.clear();                     // the whole selection moves with it
                for (int i = 0; i < (int)t.notes.size(); ++i)
                    if (t.notes[i].selected) { drag_idx.push_back(i); drag_orig.push_back(t.notes[i]); }
                drag_anchor = t.notes[hit];
                s.audition_on(drag_anchor.note, drag_anchor.velocity);  aud_pitch = drag_anchor.note;
            } else if (cursor_mode) {
                marquee = true;  marq_add = io.KeyCtrl;
                marq_t0 = mx / tick_px;  marq_p0 = m_pitch;
            } else if (drum && ki.any && !ki.avail[m_note]) {             // a key this kit has no sound for
                s.status = "This kit has no sound on that key";
            } else if (drum) {                                            // drum grid, pencil: a one-step hit; drag to paint more
                s.push_undo(s.channel);
                s.select_none();
                paint_tick = snap_floor(m_tick, cell);
                t.notes.push_back(NoteEvent{ paint_tick, cell, m_note, s.cur().velocity, true });
                paint = true;  paint_note = m_note;
                s.audition_on(m_note, s.cur().velocity);  aud_pitch = m_note;
            } else {
                s.push_undo(s.channel);
                s.select_none();
                t.notes.push_back(NoteEvent{ snap_floor(m_tick, step), step, m_note, s.cur().velocity, true });
                drag_note = (int)t.notes.size() - 1;  drag_mode = 2;  drag_new = true;  drag_pushed = true;
                drag_idx.assign(1, drag_note);  drag_orig.assign(1, t.notes.back());
                drag_anchor = t.notes.back();
                s.audition_on(m_note, s.cur().velocity);  aud_pitch = m_note;
            }
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hit >= 0) {
            s.push_undo(s.channel);
            t.notes.erase(t.notes.begin() + hit);
            drag_note = -1;
            hit = -1;
        }
    }
    if (drag_note >= 0) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (drag_new || ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {   // existing notes wait for a real drag
                if (!drag_pushed) { s.push_undo(s.channel); drag_pushed = true; }    // saved just before the first change
                if (drag_mode == 1) {                                                // move the whole selection
                    int64_t dt = snap_round(m_tick - drag_dt, gstep) - drag_anchor.start;
                    int dn = m_note - drag_anchor.note;
                    int64_t first = INT64_MAX;  int lo = 127, hi = 0;
                    for (const NoteEvent& o : drag_orig) { first = std::min(first, o.start);  lo = std::min(lo, o.note);  hi = std::max(hi, o.note); }
                    dt = std::max(dt, -first);                                       // nothing before tick 0
                    dn = std::clamp(dn, -lo, 127 - hi);                              // nothing outside 0..127
                    for (size_t k = 0; k < drag_idx.size(); ++k) {
                        t.notes[drag_idx[k]].start = drag_orig[k].start + dt;
                        t.notes[drag_idx[k]].note  = drag_orig[k].note + dn;
                    }
                    if (drag_anchor.note + dn != aud_pitch) { aud_pitch = drag_anchor.note + dn; s.audition_on(aud_pitch, drag_anchor.velocity); }
                } else {                                                             // resize the whole selection
                    const int64_t dl_ = std::max<int64_t>(step, snap_round(m_tick, step) - drag_anchor.start) - drag_anchor.length;
                    for (size_t k = 0; k < drag_idx.size(); ++k)
                        t.notes[drag_idx[k]].length = std::max<int64_t>(step, drag_orig[k].length + dl_);
                }
            }
        } else {
            s.audition_off();  aud_pitch = -1;
            if (!drag_pushed && !drag_new && !io.KeyCtrl && drag_idx.size() > 1) {   // plain click on one of several: keep only it
                s.select_none();
                t.notes[drag_note].selected = true;
            }
            drag_note = -1;
            sort_track(t);                                                // keep the Notes tab in time order (selection travels along)
        }
    }
    if (paint) {                                                          // drum grid: fill the cells the mouse passes along the row
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const int64_t to = snap_floor(m_tick, cell);
            const int64_t dir = to > paint_tick ? cell : -cell;
            while (to != paint_tick && paint_tick + dir >= 0) {
                paint_tick += dir;
                bool there = false;
                for (const NoteEvent& n : t.notes) if (n.note == paint_note && n.start == paint_tick) { there = true; break; }
                if (!there) t.notes.push_back(NoteEvent{ paint_tick, cell, paint_note, s.cur().velocity, true });
                if (paint_tick == to) break;
            }
        } else {
            paint = false;
            s.audition_off();  aud_pitch = -1;
            sort_track(t);
        }
    }
    if (marquee && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {          // finish the box: select what it touches
        const float t1 = mx / tick_px;
        const float ta = std::min(marq_t0, t1), tb = std::max(marq_t0, t1);
        const float pa = std::min(marq_p0, m_pitch), pb = std::max(marq_p0, m_pitch);
        if (!marq_add) s.select_none();
        for (NoteEvent& n : t.notes) {
            const float ns = (float)n.start, ne = (float)(n.start + std::max<int64_t>(n.length, 1));
            if (ne >= ta && ns <= tb && n.note + 1 > pa && n.note < pb) n.selected = true;
        }
        marquee = false;
    }

    // ---- draw: rows ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int n = bot_note; n <= top_note; ++n) {
        const float y = row0_y + (top_note - n) * row_h;
        if (y + row_h < view_min.y || y > view_max.y) continue;
        const bool dark = drum ? (n & 1) != 0 : is_black_key(n);              // drum rows simply alternate
        const bool missing = drum && ki.any && !ki.avail[n];                  // no sound on this key: a flat, darker row
        dl->AddRectFilled(ImVec2(x_l, y), ImVec2(x_r, y + row_h), missing ? TC(ROLL_ROW_MISSING) : dark ? TC(ROLL_ROW_BLACK) : TC(ROLL_ROW_WHITE));
        if (!drum && s.key_root >= 0 && key_scale_has(s.key_root, s.key_minor, n % 12))      // the song's key: the notes of its scale are tinted, the tonic more
            dl->AddRectFilled(ImVec2(x_l, y), ImVec2(x_r, y + row_h), n % 12 == s.key_root ? TC(ROLL_TONIC) : TC(ROLL_SCALE));
        if (drum || n % 12 == 0) dl->AddLine(ImVec2(x_l, y + row_h), ImVec2(x_r, y + row_h), TC(ROLL_OCTAVE_LINE));
    }

    // ---- draw: vertical grid ----
    int grid = step;
    const int64_t t_first = std::max<int64_t>(0, (int64_t)std::floor((x_l - x_tick0) / tick_px));
    const int64_t t_last  = std::min<int64_t>(total_ticks, (int64_t)std::ceil((x_r - x_tick0) / tick_px));
    view_l = t_first;  view_r = t_last;
    view_hi = std::clamp(top_note - (int)std::floor((view_min.y + ROLL_RULER_H - row0_y) / row_h), bot_note, top_note);
    view_lo = std::clamp(top_note - (int)std::floor((view_max.y - row0_y) / row_h), bot_note, top_note);
    draw_grid_lines(dl, t_first, t_last, grid, tick_px, x_tick0, row0_y, row0_y + nrows * row_h);          // too dense: beats only

    // ---- draw: ghost notes (other channels, behind the selected one) ----
    // Kept cheap on purpose, since it can be hundreds of thousands of notes: tracks are sorted by start, so a binary search
    // finds the first note that can reach the view (notes longer than 32 bars that start before it are not shown); rows
    // outside the view are skipped; notes that touch on the same pitch are drawn as one bar; no rounded corners; and
    // there is a limit on the number of bars per frame.
    if (ghost && !drum) {
        const int64_t left_tick  = (int64_t)std::floor((x_l - x_tick0) / tick_px) - 32 * g_tsmap.bar_ticks_at(t_first);
        const int64_t right_tick = (int64_t)std::ceil((x_r - x_tick0) / tick_px);
        int budget = 6000;
        for (int c = 0; c < Synth::NUM_CHANNELS && budget > 0; ++c) {
            if (c == s.channel) continue;
            const std::vector<NoteEvent>& v = s.tracks[c].notes;
            if (v.empty()) continue;
            const ImU32 gfill = theme::chan(c, 0.625f, 0.85f, 0.32f);
            float run0[128], run1[128];                                   // the bar being built on each pitch
            for (int k = 0; k < 128; ++k) run1[k] = -1.0e9f;
            auto flush = [&](int p) {
                if (run1[p] < -1.0e8f) return;
                const float y0 = row0_y + (127 - p) * RH;
                dl->AddRectFilled(ImVec2(run0[p], y0 + 1), ImVec2(run1[p], y0 + RH - 1), gfill);
                run1[p] = -1.0e9f;
                --budget;
            };
            size_t i = 0;
            if (!s.recording)                                             // while recording, a track may be out of order
                i = std::lower_bound(v.begin(), v.end(), left_tick,
                                     [](const NoteEvent& n, int64_t tk) { return n.start < tk; }) - v.begin();
            for (; i < v.size() && budget > 0; ++i) {
                const NoteEvent& n = v[i];
                if (n.start > right_tick && !s.recording) break;
                const float y0 = row0_y + (127 - n.note) * RH;
                if (y0 + RH < view_min.y || y0 > view_max.y) continue;
                const float x0 = x_tick0 + n.start * tick_px;
                const float x1 = x0 + std::max(2.0f, note_len(n) * tick_px);
                if (x1 < x_l || x0 > x_r) continue;
                if (run1[n.note] > -1.0e8f && x0 <= run1[n.note] + 1.0f) { run1[n.note] = std::max(run1[n.note], x1); continue; }
                flush(n.note);
                run0[n.note] = x0;  run1[n.note] = x1;
            }
            for (int p = 0; p < 128; ++p) flush(p);
        }
    }

    // ---- draw: notes (selected ones are brighter, with a white outline) ----
    const int chn = s.channel;                                  // same colour as the channel list
    ImFont* const name_font = ImGui::GetFont();
    const float   name_fs   = std::min(ImGui::GetFontSize(), RH - 3.0f);   // note names are a little smaller than the row
    float name_w[128];                                                    // width of each name, measured the first time it is needed
    for (float& w : name_w) w = -1.0f;
    for (int i = 0; i < (int)t.notes.size(); ++i) {
        const NoteEvent& n = t.notes[i];
        const float drum_shift = 0.2f;                       // pixels: positive = right, negative = left
        const float x0 = std::floor(x_tick0 + n.start * tick_px) + (drum ? 1.0f + drum_shift : 1.0f);
        if (x0 > x_r && !s.recording && drag_note < 0) break;             // sorted by start (not while recording or dragging)
        const float x1 = drum ? x0 + std::max(3.0f, cell * tick_px - 1.0f)
                      : std::max(x0 + 3.0f, std::floor(x_tick0 + (n.start + note_len(n)) * tick_px) + 1.0f);
        if (x1 < x_l || x0 > x_r) continue;
        const float y0 = row0_y + (top_note - n.note) * row_h;
        if (y0 + row_h < view_min.y || y0 > view_max.y) continue;
        ImU32 fill = theme::chan(chn, 1.0f, 0.55f + 0.45f * n.velocity / 127.0f);
        ImU32 line = TC(NOTE_OUTLINE);
        if (n.selected) {                                                 // selected: nearly white; just pasted: green
            fill = n.pasted ? TC(NOTE_PASTE_FILL) : theme::chan(chn, 0.5f, 1.0f);
            line = n.pasted ? TC(NOTE_PASTE_OUTLINE)     : TC(NOTE_SEL_OUTLINE);
        }
        // Plain rectangles: a 1 px border (a filled rectangle, so no anti-aliased outline) and the fill inside it
        const float ya = y0 + 1.0f, yb = y0 + row_h - 1.0f;
        dl->AddRectFilled(ImVec2(x0, ya), ImVec2(x1, yb), line);
        dl->AddRectFilled(ImVec2(x0 + 1.0f, ya + 1.0f), ImVec2(x1 - 1.0f, yb - 1.0f), fill);
        const bool light = 0.299f * (float)(fill & 255) + 0.587f * (float)((fill >> 8) & 255) + 0.114f * (float)((fill >> 16) & 255) > 150.0f;   // dark marks on light fills, white on dark

        // Velocity: a 2 px line along the bottom inside the note; as long as the velocity is loud (127 = the whole width).
        // Notes too narrow for a line that means anything have none.
        const float inner_w = (x1 - 1.0f) - (x0 + 1.0f);
        if (inner_w >= 6.0f)
            dl->AddRectFilled(ImVec2(x0 + 1.0f, yb - 3.0f), ImVec2(x0 + 1.0f + inner_w * (float)n.velocity / 127.0f, yb - 1.0f),
                              light ? TCA(NOTE_TEXT_DARK, 210) : TCA(NOTE_TEXT_LIGHT, 210));

        // The note's name at the left edge, when it fits (and only on the piano roll: drum rows are named on the left).
        // A note that starts left of the view keeps its name at the left edge of what is visible.
        if (!drum) {
            const float tx = std::max(x0, x_l) + 3.0f;                 // the name sits at the note's top-left
            const char* nm = note_name(n.note);
            float& w = name_w[n.note];
            if (w < 0.0f) w = name_font->CalcTextSizeA(name_fs, FLT_MAX, 0.0f, nm).x;
            if (x1 - tx >= w + 4.0f) {
                dl->AddText(name_font, name_fs, ImVec2(tx, y0 + 2.0f),                   // top-left corner of the note (inside its border), whatever the row height
                            light ? TCA(NOTE_TEXT_DARK, 235) : TCA(NOTE_TEXT_LIGHT, 235), nm);
            }
        }
    }

    // ---- draw: the selection box ----
    if (marquee) {
        const float xa = x_tick0 + marq_t0 * tick_px, ya = row0_y + (top_note + 1.0f - marq_p0) * row_h;
        dl->AddRectFilled(ImVec2(xa, ya), mp, TC(ROLL_SELECT_FILL));
        dl->AddRect(ImVec2(xa, ya), mp, TC(ROLL_SELECT_LINE));
    }

    draw_marker_lines(dl, s, x_tick0, tick_px, x_l, x_r, row0_y, row0_y + nrows * row_h);
    draw_loop_band(dl, s, false, x_tick0, tick_px, x_l, x_r, row0_y, row0_y + nrows * row_h);

    // ---- draw: start position (blue) and playhead (red, and keep it in view) ----
    if (s.play_from > 0) {
        const float x = x_tick0 + s.play_from * tick_px;
        dl->AddLine(ImVec2(x, row0_y), ImVec2(x, row0_y + nrows * row_h), TCA(RULER_START, 200), 1.0f);
    }
    if (running) {
        const float x = playhead_x(x_tick0, x_l, tick_px, cur_tick, ImGui::GetScrollX(), view_lane_w(key_w), key_w);
        dl->AddLine(ImVec2(x, view_min.y), ImVec2(x, view_max.y), TC(PLAYHEAD), 2.0f);
        follow_scroll(tick_px, key_w, cur_tick);
    }

    // ---- draw: fixed ruler on top ----
    dl->PushClipRect(ImVec2(x_l, view_min.y), ImVec2(view_max.x, view_min.y + ROLL_RULER_H), true);
    dl->AddRectFilled(ImVec2(x_l, view_min.y), ImVec2(view_max.x, view_min.y + ROLL_RULER_H), TC(RULER_BG));
    draw_loop_band(dl, s, true, x_tick0, tick_px, x_l, x_r, view_min.y, view_min.y + ROLL_RULER_H);
    draw_marker_flags(dl, s, x_tick0, tick_px, x_l, x_r, view_min.y);
    draw_bar_numbers(dl, t_first, t_last, tick_px, x_tick0, view_min.y);
    for (const TempoPoint& tp : g_tempo) {                                // tempo changes: orange tick and the new BPM
        const float x = std::floor(x_tick0 + tp.tick * tick_px);
        if (x < x_l - 60.0f || x > x_r) continue;
        char b[16];  std::snprintf(b, sizeof b, "%.4g", tp.bpm);
        dl->AddLine(ImVec2(x, view_min.y), ImVec2(x, view_min.y + ROLL_RULER_H), TC(RULER_TEMPO), 2.0f);
        dl->AddText(ImVec2(x + tempo_label_dx(tp.tick), view_min.y + 2.0f), TC(RULER_TEMPO), b);
    }
    {                                                                     // start position marker
        const float x = x_tick0 + s.play_from * tick_px, y = view_min.y + ROLL_RULER_H;
        dl->AddTriangleFilled(ImVec2(x - 5.0f, y - 10.0f), ImVec2(x + 5.0f, y - 10.0f), ImVec2(x, y - 1.0f), TC(RULER_START));
    }
    dl->PopClipRect();

    // ---- draw: fixed keyboard on the left ----
    dl->PushClipRect(view_min, ImVec2(x_l, view_max.y), true);
    dl->AddRectFilled(view_min, ImVec2(x_l, view_max.y), TC(RULER_BG));

    // Which keys of THIS channel sound right now: notes the song plays and notes you hold. They light up in the channel's colour,
    // the same colour the piano at the bottom uses.
    bool lit[128] = {};
    for (int n = 0; n < 128; ++n) lit[n] = (g_playing[n].load(std::memory_order_relaxed) & (1u << s.channel)) != 0;
    for (const auto& kv : s.held)
        if (kv.second.channel == s.channel && kv.second.note >= 0 && kv.second.note < 128) lit[kv.second.note] = true;
    const int key_chn = s.channel;

    for (int n = bot_note; n <= top_note; ++n) {
        const float y = row0_y + (top_note - n) * row_h;
        if (y + row_h < view_min.y || y > view_max.y) continue;
        if (drum) {                                                       // drum names, with the note number on the right
            dl->AddRectFilled(ImVec2(view_min.x, y), ImVec2(x_l, y + row_h),
                              lit[n] ? (ImU32)theme::chan(key_chn, 0.75f, 0.95f) : (n & 1) ? TC(ROLL_KEY_DRUM_A) : TC(ROLL_KEY_DRUM_B));
            dl->AddLine(ImVec2(view_min.x, y + row_h), ImVec2(x_l, y + row_h), TC(ROLL_KEY_LINE));
            const float ty = y + (row_h - ImGui::GetTextLineHeight()) * 0.5f;
            const bool none = ki.any && !ki.avail[n];
            const char* lab = notenames::has_custom(n) ? notenames::name(n) : !ki.any ? drum_name(n) : none ? "-" : ki.label[n].c_str();
            char b[16];  std::snprintf(b, sizeof b, "%d", n);
            const float num_w = ImGui::CalcTextSize("127").x;                 // the note number has a column of its own: a long name is cut before it
            dl->PushClipRect(ImVec2(view_min.x, y), ImVec2(x_l - num_w - 12.0f, y + row_h), true);
            dl->AddText(ImVec2(view_min.x + 5.0f, ty), lit[n] ? TC(ROLL_KEY_ON_LIT) : none ? TC(ROLL_KEY_LABEL_DIM) : TC(ROLL_KEY_LABEL), lab);
            dl->PopClipRect();
            dl->AddText(ImVec2(x_l - 6.0f - ImGui::CalcTextSize(b).x, ty), lit[n] ? TC(ROLL_KEY_ON_LIT) : TC(ROLL_KEY_OCTAVE), b);
            continue;
        }
        dl->AddRectFilled(ImVec2(view_min.x, y), ImVec2(x_l, y + row_h), lit[n] ? (ImU32)theme::chan(key_chn, 0.75f, 0.95f) : TC(ROLL_KEY_WHITE));
        if (is_black_key(n))
            dl->AddRectFilled(ImVec2(view_min.x, y), ImVec2(x_l - 16.0f, y + row_h), lit[n] ? (ImU32)theme::chan(key_chn, 0.75f, 0.80f) : TC(ROLL_KEY_BLACK));
        dl->AddLine(ImVec2(view_min.x, y + row_h), ImVec2(x_l, y + row_h), TC(ROLL_KEY_LINE));
        const int lm = g_prefs.roll_labels;                                  // 0 = only C, 1 = every note, 2 = white keys, 3 = black keys
        const bool blk = is_black_key(n);
        const bool want = lm == 0 ? n % 12 == 0 : lm == 1 ? true : lm == 2 ? !blk : blk;
        if (notenames::has_custom(n) || (want && (n % 12 == 0 || row_h >= ImGui::GetTextLineHeight() - 1.0f))) {   // rows too thin for text keep only the C
            const char* b = notenames::name(n);
            dl->AddText(ImVec2(view_min.x + 4.0f, y + (row_h - ImGui::GetTextLineHeight()) * 0.5f),
                        lit[n] || !blk ? TC(ROLL_KEY_ON_LIT) : TC(ROLL_KEY_LABEL), b);
        }
    }

    // right-click a key: give that note its own name (it shows everywhere the note is written)
    {
        static int  rn_note = -1;
        static char rn_buf[notenames::MAX_CUSTOM_LEN + 1] = "";
        static bool rn_open = false, rn_focus = false;
        if (hovered && mp.x < x_l && mp.y > view_min.y + ROLL_RULER_H) {
            const int kn = top_note - (int)std::floor((mp.y - row0_y) / row_h);
            if (kn >= bot_note && kn <= top_note) {
                ui_hint("Key: right-click = rename this note (your own name, shown everywhere the note is written)");
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                    rn_note = kn;
                    std::snprintf(rn_buf, sizeof rn_buf, "%s", notenames::has_custom(kn) ? notenames::name(kn) : "");
                    rn_open = true;  rn_focus = true;
                }
            }
        }
        if (rn_open) { ImGui::OpenPopup("##keyrename");  rn_open = false; }
        if (ImGui::BeginPopup("##keyrename")) {
            ImGui::Text("Note %d (%s)", rn_note, notenames::pitch(rn_note).c_str());
            if (rn_focus) { ImGui::SetKeyboardFocusHere();  rn_focus = false; }
            const bool enter = ImGui::InputTextWithHint("##rnname", notenames::pitch(rn_note).c_str(), rn_buf, sizeof rn_buf, ImGuiInputTextFlags_EnterReturnsTrue);
            const bool ok = ImGui::Button("Rename");
            bool reset = false;
            if (notenames::has_custom(rn_note)) { ImGui::SameLine();  reset = ImGui::Button("Reset"); }
            if (enter || ok || reset) {
                if (notenames::g_proj.empty() && !notenames::g_app.empty()) notenames::g_proj = notenames::g_app;   // the project starts from the default names
                notenames::set_custom(notenames::g_proj, rn_note, reset ? std::string() : std::string(rn_buf));
                ImGui::CloseCurrentPopup();
            }
            ImGui::TextDisabled("Saved in the project. Empty = the pitch.");
            ImGui::EndPopup();
        }
    }
    dl->PopClipRect();
    dl->AddRectFilled(view_min, ImVec2(x_l, view_min.y + ROLL_RULER_H), TC(RULER_BG));   // corner

    g_roll_scroll_x = ImGui::GetScrollX();
    last_sy = ImGui::GetScrollY();
    const float roll_vbar = ImGui::GetScrollMaxY() > 0.0f ? ImGui::GetStyle().ScrollbarSize : 0.0f;   // the lane keeps the same room
    ImGui::EndChild();
    if (show_strip) {
        if (g_strip_lane == STRIP_VEL) draw_velocity_lane(s, t, can_edit, key_w, tick_px, canvas_w, roll_vbar, chn);
        else if (g_strip_lane == STRIP_AUDIO) draw_audio_strip(s, key_w, tick_px, canvas_w, roll_vbar, t);
        else                           draw_control_strip(s, t, can_edit && !s.recording, key_w, tick_px, canvas_w, roll_vbar, ctl_draw_step(step, tick_px));
    }
}
