#include "ui_internal.h"

// ---- Rack tab ----
// A step grid for all 16 channels, FL Studio style: one row per channel, one button per step of the shown bar. A lit step means this channel has a note
// of the row's pitch that starts inside that step. A drum channel has a fold-out arrow: it opens one row per drum of the kit (the same step buttons, one pitch each). The notes are the real ones (the Piano Roll shows and edits the same), one undo step per channel
// and gesture. A step that holds only notes of other pitches shows a small dot. Editing is for a stopped, not recording, transport.
static void rack_note_name(int n, char* b, size_t sz) {
    n = std::clamp(n, 0, 127);
    std::snprintf(b, sz, "%s", notenames::name(n));
}

void draw_rack_tab(Synth& s) {
    static int      res_idx = 1;                    // 0: 1/8, 1: 1/16, 2: 1/32
    static int      page = 0;                       // the bar shown (0 = first)
    static int      row_pitch[16];                  // the pitch of each row's steps (-1: not chosen yet)
    static bool     inited = false;
    static bool     painting = false;               // a press on the grid is going on
    static bool     paint_add = true;               // ... it adds steps (started on an empty step) or removes them
    static unsigned pushed = 0;                     // channels whose undo step of this gesture is stored
    static int      last_row = -1, last_cell = -1;
    static float    pitch_acc = 0.0f;               // vertical drag on a pitch box
    static bool     expanded[16] = {};              // a drum channel is folded out into one row per drum
    static std::vector<int> shown[16];              // the drum keys that have a row while folded out (sorted)
    static bool     shown_init[16] = {};
    if (!inited) { for (int& p : row_pitch) p = -1; inited = true; }

    const int   res_div[3]  = { 8, 16, 32 };
    const char* res_name[3] = { "1/8", "1/16", "1/32" };
    const int   res   = PPQ * 4 / res_div[res_idx];                    // ticks per step
    const bool  running = g_transport_running.load();
    const bool  can_edit = !running && !s.recording;
    const int64_t cur_tick = running ? frames_to_ticks(g_song_pos.load()) : -1;

    int64_t end_tick = 0;
    for (const Track& t : s.tracks) for (const NoteEvent& n : t.notes) end_tick = std::max(end_tick, n.start);
    const int pages = (int)g_tsmap.pos(end_tick).bar + 2;              // the song's bars plus one empty bar to add to (a page is one bar of the time-signature map)
    if (running && cur_tick >= 0 && !g_follow_paused && g_prefs.follow_mode != 2) page = (int)g_tsmap.pos(cur_tick).bar;   // while playing the grid follows the song (until you scroll)
    page = std::clamp(page, 0, std::max(pages, page + 1) - 1);
    const int64_t page_t0 = g_tsmap.bar_to_tick(page);
    int64_t bar_span_s, bar_span_l;  int beat_len;
    g_tsmap.bar_span(page_t0, bar_span_s, bar_span_l, beat_len);
    const int   bar_t = (int)bar_span_l;                               // this bar's length (shorter than its signature when the next change cuts it)
    const int   steps = std::max(1, bar_t / res);
    const int   group = std::max(1, beat_len / res);                   // steps per beat: the buttons are grouped by it

    auto pitch_of = [&](int c) {                                       // the row's pitch; the first time: the first note of the channel, else C4 / a kick
        if (row_pitch[c] < 0) row_pitch[c] = !s.tracks[c].notes.empty() ? s.tracks[c].notes.front().note : (s.is_drum_channel(c) ? 36 : 60);
        return row_pitch[c];
    };

    // The rows: the 16 channels, and under a folded-out drum channel one row per drum and a last row to add another drum.
    struct RackRow { int c; int pitch; int kind; };            // kind 0: channel, 1: one drum of a channel, 2: the "add a drum" row
    std::vector<RackRow> rows;
    for (int c = 0; c < 16; ++c) {
        rows.push_back({ c, pitch_of(c), 0 });
        if (!(expanded[c] && s.is_drum_channel(c))) continue;
        const Synth::KeyInfo& ki = s.key_info(s.ch[c].preset);
        std::vector<int>& sh = shown[c];
        if (!shown_init[c]) {                                          // first time: the usual General MIDI drums the kit has
            for (int k : { 35, 36, 38, 40, 39, 42, 44, 46, 41, 43, 45, 47, 48, 50, 49, 51 }) if (!ki.any || ki.avail[k]) sh.push_back(k);
            shown_init[c] = true;
        }
        for (const NoteEvent& n : s.tracks[c].notes) if (std::find(sh.begin(), sh.end(), n.note) == sh.end()) sh.push_back(n.note);   // every drum that has notes
        std::sort(sh.begin(), sh.end());
        for (int k : sh) rows.push_back({ c, k, 1 });
        rows.push_back({ c, -1, 2 });
    }
    const int nrows = (int)rows.size();

    // ---- toolbar ----
    {
        const TbWrap tb;
        LabelIcon(IC_RESOLUTION, "Resolution:", "Resolution: how many steps one beat has in the grid (1/16, 1/32 ...).");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("1/32").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFrameHeight());
        if (ImGui::BeginCombo("##rackres", res_name[res_idx])) {
            for (int i = 0; i < 3; ++i) if (ImGui::Selectable(res_name[i], i == res_idx)) { res_idx = i; }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Length of one step: 1/16 = a sixteenth note.\nA step button covers that many ticks, notes start at its left edge.");
        char pg[32];  std::snprintf(pg, sizeof pg, "Bar %d / %d", page + 1, pages);
        const float pg_w = icon_btn_w(IC_PREV, "<") + icon_btn_w(IC_NEXT, ">") + TbWrap::txt("Bar 000 / 000") + 2.0f * ImGui::GetStyle().ItemSpacing.x;
        const float prev = ImGui::GetItemRectMax().x;
        tb.sep(pg_w, prev);
        if (IconButton("rackprev", IC_PREV, "<")) { if (page > 0) --page;  if (running) g_follow_paused = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Previous bar");
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(pg);
        ImGui::SameLine();
        if (IconButton("racknext", IC_NEXT, ">")) { ++page;  if (running) g_follow_paused = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Next bar");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ui_hint("Bar buttons: the grid shows one bar at a time and follows the song while it plays (a click pauses following; Follow resumes)");
        const float cl_w = icon_btn_w(IC_CLEAR, "Clear bar");
        tb.sep(cl_w);
        ImGui::BeginDisabled(!can_edit);
        if (IconButton("clearbar", IC_CLEAR, "Clear bar")) {
            const int c = s.channel;
            Track& t = s.tracks[c];
            const int p = pitch_of(c);
            bool any = false;
            for (const NoteEvent& n : t.notes) if (n.note == p && n.start >= page_t0 && n.start < page_t0 + bar_t) any = true;
            if (any) {
                s.push_undo(c);
                t.notes.erase(std::remove_if(t.notes.begin(), t.notes.end(), [&](const NoteEvent& n) { return n.note == p && n.start >= page_t0 && n.start < page_t0 + bar_t; }), t.notes.end());
            }
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Clear bar: remove the selected channel's steps (notes of its row pitch) in this bar.");

        // second line: Follow, and the view bar of the whole song (the box is the bar on show)
        follow_button("##rackfollow", true);
        ImGui::SameLine();
        ViewBarInfo vb;
        vb.total = g_tsmap.bar_to_tick(pages);  vb.visible = bar_t;  vb.start = page_t0;  vb.vmin = vb.vmax = bar_t;
        vb.cur = frames_to_ticks(g_song_pos.load());                      // also when stopped (grey line)
        if (s.loop_on && s.has_loop()) { vb.loop_s = s.loop_start;  vb.loop_e = s.loop_end; }
        int64_t ns, nv;
        if (view_bar("##rackviewbar", vb, ns, nv)) {
            const tsig::Pos np_pos = g_tsmap.pos(std::max<int64_t>(0, ns));
            const int np = (int)np_pos.bar + (ns - np_pos.bar_start > np_pos.bar_len / 2 ? 1 : 0);      // the nearest bar
            if (np != page) { page = np;  if (running) g_follow_paused = true; }
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The whole song; the box is the bar on show.\nDrag the box or click to jump to a bar. While playing, scrolling pauses following (click Follow to resume).");
    }

    // ---- sizes ----
    const ImGuiStyle& gs = ImGui::GetStyle();
    const float lh = ImGui::GetTextLineHeight();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float rh = std::clamp(std::floor((avail.y - gs.ScrollbarSize - 4.0f) / 16.0f), 22.0f, 32.0f);        // 16 channel rows fit; folded-out drums scroll
    const float name_w = std::clamp(std::floor(avail.x * 0.16f), 58.0f, 120.0f);
    const float ms_w = std::max(ImGui::CalcTextSize("M").x, ImGui::CalcTextSize("S").x) + gs.FramePadding.x * 2.0f + 4.0f;
    const float pitch_w = ImGui::CalcTextSize("C#-1").x + 14.0f;
    const float left_w = 6.0f + 24.0f + 6.0f + name_w + 4.0f + pitch_w + 4.0f + 2.0f * ms_w + 2.0f + 10.0f;
    const float group_gap = 6.0f;
    const float step_w = std::clamp(std::floor((avail.x - left_w - gs.ScrollbarSize - (steps / group) * group_gap) / steps), 14.0f, 48.0f);   // pitch of one step, gap included
    auto cell_x = [&](float gx, int i) { return gx + i * step_w + (i / group) * group_gap; };
    const float grid_w = steps * step_w + ((steps - 1) / group) * group_gap;

    if (!ImGui::BeginChild("##rackrows", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) { ImGui::EndChild(); return; }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 org = ImGui::GetCursorScreenPos();
    const float gx = org.x + left_w;

    // per row: which steps are lit (velocity) / hold other pitches
    const int nsteps = std::min(steps, 64);
    std::vector<int8_t>  lit_buf((size_t)nrows * 64, 0);
    std::vector<uint8_t> oth_buf((size_t)nrows * 64, 0);
    auto lit_vel = [&](int r, int i) -> int8_t& { return lit_buf[(size_t)r * 64 + i]; };
    auto other   = [&](int r, int i) -> uint8_t& { return oth_buf[(size_t)r * 64 + i]; };
    for (int r = 0; r < nrows; ++r) {
        if (rows[r].kind == 2) continue;
        for (const NoteEvent& n : s.tracks[rows[r].c].notes) {
            if (n.start < page_t0 || n.start >= page_t0 + bar_t) continue;
            const int i = (int)((n.start - page_t0) / res);
            if (i >= nsteps) continue;
            if (n.note == rows[r].pitch) lit_vel(r, i) = (int8_t)std::max(1, std::min(127, n.velocity));
            else if (rows[r].kind == 0) other(r, i) = 1;               // (a drum row would show every other drum: no dots there)
        }
    }

    // ---- the grid: one invisible button over all steps; the cell under the mouse is worked out by hand ----
    ImGui::SetCursorScreenPos(ImVec2(gx, org.y));
    ImGui::InvisibleButton("##rackgrid", ImVec2(grid_w, nrows * rh));
    const bool grid_hover = ImGui::IsItemHovered();
    if (grid_hover) ui_hint(can_edit ? "Click: add or remove a step | drag: paint steps across rows | pitch box on the left: the row's note" : "Stop the transport to edit steps");
    const ImVec2 mp = ImGui::GetIO().MousePos;
    int hrow = -1, hcell = -1;
    if (mp.y >= org.y && mp.y < org.y + nrows * rh) hrow = (int)((mp.y - org.y) / rh);
    if (hrow >= 0 && rows[hrow].kind == 2) hrow = -1;
    for (int i = 0; i < nsteps && hrow >= 0; ++i) { const float x = cell_x(gx, i); if (mp.x >= x && mp.x < x + step_w) { hcell = i; break; } }

    auto apply = [&](int r, int i, bool add) {
        if (!can_edit) return;
        const int c = rows[r].c;
        Track& t = s.tracks[c];
        const int p = rows[r].pitch;
        const int64_t t0 = page_t0 + (int64_t)i * res;
        const bool lit = lit_vel(r, i) > 0;
        if (add == lit) return;                                        // nothing to change
        if (!(pushed & (1u << c))) { s.push_undo(c); pushed |= 1u << c; }
        if (add) {
            t.notes.push_back(NoteEvent{ t0, res, p, s.ch[c].velocity, false });
            lit_vel(r, i) = (int8_t)std::clamp(s.ch[c].velocity, 1, 127);
            s.select_channel(c);
            s.audition_on(p, s.ch[c].velocity);
        } else {
            t.notes.erase(std::remove_if(t.notes.begin(), t.notes.end(), [&](const NoteEvent& n) { return n.note == p && n.start >= t0 && n.start < t0 + res; }), t.notes.end());
            lit_vel(r, i) = 0;
            s.select_channel(c);
        }
    };
    if (ImGui::IsItemActivated() && hrow >= 0 && hcell >= 0 && can_edit) {
        painting = true;  pushed = 0;
        paint_add = lit_vel(hrow, hcell) == 0;
        apply(hrow, hcell, paint_add);
        last_row = hrow;  last_cell = hcell;
    } else if (painting && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (hrow >= 0 && hcell >= 0 && (hrow != last_row || hcell != last_cell)) {
            apply(hrow, hcell, paint_add);
            last_row = hrow;  last_cell = hcell;
        }
    }
    if (painting && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) { painting = false;  s.audition_off(); }

    // ---- rows ----
    for (int r = 0; r < nrows; ++r) {
        const int c = rows[r].c, kind = rows[r].kind;
        ImGui::PushID(r);
        const float y = org.y + r * rh;
        const bool sel = c == s.channel;
        const float ty = y + (rh - 2.0f - lh) * 0.5f;                                   // text top, centred in the row
        dl->AddRectFilled(ImVec2(org.x, y), ImVec2(gx + grid_w + 6.0f, y + rh - 2.0f), IM_COL32(255, 255, 255, kind == 0 ? (sel ? 20 : 9) : (sel ? 12 : 5)), 3.0f);
        if (sel) dl->AddRectFilled(ImVec2(org.x, y), ImVec2(org.x + 3.0f, y + rh - 2.0f), IM_COL32(120, 200, 255, kind == 0 ? 255 : 110));

        if (kind == 0) {
            const bool drum_ch = s.is_drum_channel(c);
            // number + name: click selects the channel
            ImGui::SetCursorScreenPos(ImVec2(org.x + 6.0f, y + 2.0f));
            ImGui::SetNextItemAllowOverlap();                                           // the fold arrow sits on top of it
            if (ImGui::InvisibleButton("##sel", ImVec2(44.0f, rh - 6.0f))) s.select_channel(c);
            const bool nh = ImGui::IsItemHovered();
            dl->AddRectFilled(ImVec2(org.x + 6.0f, y + 2.0f), ImVec2(org.x + 30.0f, y + rh - 4.0f), ImColor::HSV(c / 16.0f, 0.75f, nh ? 0.72f : 0.62f), 3.0f);
            { char t[16]; std::snprintf(t, sizeof t, "%d", c + 1); const float tw = ImGui::CalcTextSize(t).x;
              dl->AddText(ImVec2(std::floor(org.x + 18.0f - tw * 0.5f), ty), IM_COL32(255, 255, 255, 255), t); }
            if (drum_ch) {                                                               // fold arrow: open / close the drum rows
                ImGui::SetCursorScreenPos(ImVec2(org.x + 32.0f, y + 2.0f));
                if (ImGui::InvisibleButton("##fold", ImVec2(16.0f, rh - 6.0f))) expanded[c] = !expanded[c];
                const bool fh2 = ImGui::IsItemHovered();
                const float ax = org.x + 40.0f, ay = y + (rh - 2.0f) * 0.5f;
                const ImU32 ac = fh2 ? IM_COL32(255, 255, 255, 255) : IM_COL32(190, 190, 200, 255);
                if (expanded[c]) dl->AddTriangleFilled(ImVec2(ax - 4.0f, ay - 2.5f), ImVec2(ax + 4.0f, ay - 2.5f), ImVec2(ax, ay + 3.0f), ac);
                else             dl->AddTriangleFilled(ImVec2(ax - 2.5f, ay - 4.0f), ImVec2(ax - 2.5f, ay + 4.0f), ImVec2(ax + 3.0f, ay), ac);
                if (fh2) ImGui::SetTooltip(expanded[c] ? "Close the drum rows." : "Open one row per drum of this kit.");
            }
            {
                const int pr = s.ch[c].preset;
                const char* nm = pr < (int)s.preset_names.size() ? s.preset_names[pr].c_str() : "?";
                if (std::isdigit((unsigned char)nm[0])) { while (*nm && *nm != ' ') ++nm; while (*nm == ' ') ++nm; }
                const float nx = org.x + 50.0f;
                ImGui::SetCursorScreenPos(ImVec2(nx - 2.0f, y + 2.0f));
                if (ImGui::InvisibleButton("##inst", ImVec2(name_w - 12.0f, rh - 6.0f))) { s.select_channel(c); ImGui::OpenPopup("##instp"); }
                const bool ih = ImGui::IsItemHovered();
                if (ih) ImGui::SetTooltip("Instrument of channel %d: click to change it.", c + 1);
                dl->PushClipRect(ImVec2(nx, y), ImVec2(nx + name_w - 26.0f, y + rh), true);
                dl->AddText(ImVec2(nx, ty), ih ? IM_COL32(255, 255, 255, 255) : IM_COL32(215, 215, 225, 255), nm);
                dl->PopClipRect();
                const float ax2 = nx + name_w - 18.0f, ay2 = y + (rh - 2.0f) * 0.5f;
                dl->AddTriangleFilled(ImVec2(ax2 - 3.0f, ay2 - 1.5f), ImVec2(ax2 + 3.0f, ay2 - 1.5f), ImVec2(ax2, ay2 + 2.0f), ih ? IM_COL32(255, 255, 255, 255) : IM_COL32(150, 155, 170, 255));
                instrument_popup(s, c);
            }

            // pitch box: drag up / down or wheel to change; click to hear it; double-click resets
            {
                const float px = org.x + 36.0f + name_w + 4.0f;
                ImGui::SetCursorScreenPos(ImVec2(px, y + 2.0f));
                ImGui::InvisibleButton("##pitch", ImVec2(pitch_w, rh - 6.0f));
                ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);                            // the wheel changes the pitch, it must not scroll the rack
                const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
                int p = pitch_of(c);
                const int before = p;
                if (ImGui::IsItemActivated()) { pitch_acc = 0.0f; s.select_channel(c); s.audition_on(p, s.ch[c].velocity); }
                if (act) { pitch_acc -= ImGui::GetIO().MouseDelta.y / 7.0f;  const int d = (int)pitch_acc;  if (d) { p = std::clamp(p + d, 0, 127);  pitch_acc -= d; } }
                if (hov && ImGui::GetIO().MouseWheel != 0.0f) p = std::clamp(p + (ImGui::GetIO().MouseWheel > 0 ? 1 : -1) * (ImGui::GetIO().KeyShift ? 12 : 1), 0, 127);
                if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) p = drum_ch ? 36 : 60;
                if (p != before) { row_pitch[c] = p;  if (act || hov) { s.select_channel(c); s.audition_on(p, s.ch[c].velocity); } }
                if (ImGui::IsItemDeactivated()) s.audition_off();
                dl->AddRectFilled(ImVec2(px, y + 2.0f), ImVec2(px + pitch_w, y + rh - 4.0f), (hov || act) ? IM_COL32(60, 64, 80, 255) : IM_COL32(8, 8, 12, 150), 3.0f);
                char nn[24];  rack_note_name(row_pitch[c], nn, sizeof nn);
                dl->AddText(ImVec2(std::floor(px + (pitch_w - ImGui::CalcTextSize(nn).x) * 0.5f), ty), IM_COL32(230, 230, 240, 255), nn);
                if (hov) {
                    if (drum_ch) ImGui::SetTooltip("Row pitch %s (%s).\nThe steps of this row are notes of this pitch. Drag up / down or use the wheel (Shift = octave),\ndouble-click to reset.", nn, drum_name(row_pitch[c]));
                    else ImGui::SetTooltip("Row pitch %s.\nThe steps of this row are notes of this pitch. Drag up / down or use the wheel (Shift = octave),\ndouble-click to reset to C4.", nn);
                }
            }

            // Mute / Solo
            {
                const float mx0 = org.x + 36.0f + name_w + 4.0f + pitch_w + 4.0f;
                const bool m = s.ch[c].muted, so = s.ch[c].solo;
                ImGui::SetCursorScreenPos(ImVec2(mx0, y + 2.0f));
                const bool ico = icon_available(IC_CH_MUTE) && icon_available(IC_CH_SOLO);
                if (m && !ico) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.78f, 0.22f, 0.22f, 1)); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.32f, 0.30f, 1)); }
                if (ico ? IconSized("##m", IC_CH_MUTE, ImVec2(ms_w, rh - 6.0f), m, IM_COL32(255, 80, 80, 255)) : ImGui::Button("M##m", ImVec2(ms_w, rh - 6.0f))) s.set_muted(c, !m);
                if (m && !ico) ImGui::PopStyleColor(2);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mute channel %d: silent, but it still plays along.", c + 1);
                ImGui::SetCursorScreenPos(ImVec2(mx0 + ms_w + 2.0f, y + 2.0f));
                if (so && !ico) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.80f, 0.64f, 0.10f, 1)); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.90f, 0.74f, 0.20f, 1)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.05f, 0.05f, 0.05f, 1)); }
                if (ico ? IconSized("##s", IC_CH_SOLO, ImVec2(ms_w, rh - 6.0f), so, IM_COL32(255, 210, 50, 255)) : ImGui::Button("S##s", ImVec2(ms_w, rh - 6.0f))) s.set_solo(c, !so);
                if (so && !ico) ImGui::PopStyleColor(3);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Solo channel %d: while any channel is soloed, only the soloed ones are heard.", c + 1);
            }
        } else if (kind == 1) {
            // one drum of the kit: its name, indented; click selects the channel and plays the drum
            const Synth::KeyInfo& ki = s.key_info(s.ch[c].preset);
            const int k = rows[r].pitch;
            const bool missing = ki.any && !ki.avail[k];
            ImGui::SetCursorScreenPos(ImVec2(org.x + 6.0f, y + 2.0f));
            const float lw = left_w - 14.0f;
            ImGui::SetNextItemAllowOverlap();                                  // the remove button sits on top of the name
            ImGui::InvisibleButton("##drum", ImVec2(lw, rh - 6.0f));
            if (ImGui::IsItemActivated()) { s.select_channel(c); s.audition_on(k, s.ch[c].velocity); }   // sounds while the mouse is down, like the pitch box
            if (ImGui::IsItemDeactivated()) s.audition_off();
            const bool hv = ImGui::IsItemHovered();
            if (hv) dl->AddRectFilled(ImVec2(org.x + 6.0f, y + 2.0f), ImVec2(org.x + 6.0f + lw, y + rh - 4.0f), IM_COL32(255, 255, 255, 16), 3.0f);
            const char* nm = notenames::has_custom(k) ? notenames::name(k) : !ki.any ? drum_name(k) : (ki.avail[k] ? ki.label[k].c_str() : "-");
            char lab[96];  std::snprintf(lab, sizeof lab, "%s", nm);
            dl->PushClipRect(ImVec2(org.x + 36.0f, y), ImVec2(org.x + 6.0f + lw, y + rh), true);
            dl->AddText(ImVec2(org.x + 50.0f, ty), missing ? IM_COL32(150, 150, 160, 255) : IM_COL32(200, 200, 212, 255), lab);
            dl->PopClipRect();
            { char nn[24];  rack_note_name(k, nn, sizeof nn);
              dl->AddText(ImVec2(org.x + 6.0f + lw - ImGui::CalcTextSize(nn).x - 4.0f, ty), IM_COL32(130, 130, 145, 255), nn); }
            // remove this row (only an empty one: a drum that has notes keeps its row)
            {
                bool has_notes = false;
                for (const NoteEvent& n : s.tracks[c].notes) if (n.note == k) { has_notes = true; break; }
                const float xs = rh - 6.0f;
                ImGui::SetCursorScreenPos(ImVec2(org.x + 6.0f + lw - 2.0f * xs - 26.0f, y + 2.0f));
                ImGui::BeginDisabled(has_notes);
                const bool rm = ImGui::InvisibleButton("##rmdrum", ImVec2(xs, xs));
                const bool rh_ = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
                ImGui::EndDisabled();
                if (hv || rh_) {
                    const ImVec2 cc(org.x + 6.0f + lw - 2.0f * xs - 26.0f + xs * 0.5f, y + 2.0f + xs * 0.5f);
                    const float q = xs * 0.22f;
                    const ImU32 xc = has_notes ? IM_COL32(110, 110, 120, 255) : rh_ ? IM_COL32(255, 120, 110, 255) : IM_COL32(170, 170, 182, 255);
                    dl->AddLine(ImVec2(cc.x - q, cc.y - q), ImVec2(cc.x + q, cc.y + q), xc, 1.6f);
                    dl->AddLine(ImVec2(cc.x - q, cc.y + q), ImVec2(cc.x + q, cc.y - q), xc, 1.6f);
                }
                if (rm) { shown[c].erase(std::remove(shown[c].begin(), shown[c].end(), k), shown[c].end()); }
                if (rh_) ImGui::SetTooltip(has_notes ? "This drum has notes: clear its steps first, then the row can be removed." : "Remove this row (\"+ Add a drum\" brings it back).");
                else if (hv) ImGui::SetTooltip("%s (key %d): press to hear it.%s", nm, k, missing ? "\nThis kit has no sound on that key." : "");
            }
        } else {
            // the last row of a folded-out kit: pick another drum to give a row
            const Synth::KeyInfo& ki = s.key_info(s.ch[c].preset);
            ImGui::SetCursorScreenPos(ImVec2(org.x + 50.0f, y + 1.0f));
            ImGui::SetNextItemWidth(left_w - 64.0f);
            if (ImGui::BeginCombo("##adddrum", "+ Add a drum", ImGuiComboFlags_HeightLarge)) {
                for (int k = ki.any ? ki.lo : DRUM_LO; k <= (ki.any ? ki.hi : DRUM_HI); ++k) {
                    if (ki.any && !ki.avail[k]) continue;
                    if (std::find(shown[c].begin(), shown[c].end(), k) != shown[c].end()) continue;
                    char it[128];  std::snprintf(it, sizeof it, "%d  %s", k, notenames::has_custom(k) ? notenames::name(k) : ki.any ? ki.label[k].c_str() : drum_name(k));
                    if (ImGui::Selectable(it)) shown[c].push_back(k);
                }
                ImGui::EndCombo();
            }
        }

        // steps
        if (kind != 2) for (int i = 0; i < nsteps; ++i) {
            const float x = cell_x(gx, i);
            const ImVec2 a(x + 1.0f, y + 2.0f), b(x + step_w - 1.0f, y + rh - 4.0f);
            ImU32 col;
            if (lit_vel(r, i) > 0) {
                const float v = 0.55f + 0.45f * lit_vel(r, i) / 127.0f;                  // a louder note is brighter
                col = ImColor::HSV(c / 16.0f, 0.70f, 0.95f * v);
            } else col = ((i / group) & 1) ? IM_COL32(46, 48, 56, 255) : IM_COL32(60, 62, 72, 255);
            const bool hot = grid_hover && hrow == r && hcell == i && can_edit;
            dl->AddRectFilled(a, b, col, 3.0f);
            if (hot) dl->AddRect(a, b, IM_COL32(255, 255, 255, 140), 3.0f);
            if (other(r, i) && lit_vel(r, i) == 0) dl->AddCircleFilled(ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), 2.0f, IM_COL32(190, 190, 200, 150));
        }
        ImGui::PopID();
    }

    // playhead
    if (cur_tick >= 0) {
        const double pos = (double)(cur_tick - page_t0) / res;                           // in steps
        if (pos >= 0.0 && pos < nsteps) {
            const int i = (int)pos;
            const float x = std::floor(cell_x(gx, i) + (float)(pos - i) * step_w);
            dl->AddRectFilled(ImVec2(x, org.y), ImVec2(x + 2.0f, org.y + nrows * rh), IM_COL32(255, 255, 255, 230));
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(org.x, org.y + nrows * rh));
    ImGui::Dummy(ImVec2(left_w + grid_w + 6.0f, 1.0f));
    ImGui::EndChild();
}
