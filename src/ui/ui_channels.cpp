#include "ui_internal.h"
#include "chpreset.h"
#include "preset_ui.h"
#include "audiorec.h"

// One preview of a channel's notes inside a table cell: p0 = top-left, size = w x h.
// pv_start = first tick shown, tick_px = pixels per tick, cur_tick = transport position (< 0: not running).
// The pitch rows a channel's preview shows: its lowest..highest note with a row of margin, and at least one octave.
static void preview_range(const std::vector<NoteEvent>& notes, int& lo, int& hi) {
    lo = 127;  hi = 0;
    for (const NoteEvent& n : notes) { lo = std::min(lo, n.note); hi = std::max(hi, n.note); }
    if (lo > hi) { lo = 60; hi = 72; }
    lo -= 1;  hi += 1;
    if (hi - lo < 12) { const int mid = (lo + hi) / 2; lo = mid - 6; hi = lo + 12; }
}

// The backdrop of a preview row (the notes of a channel, or the waveforms of Rec 1 / Rec 2): colour, beat and bar lines, markers and loop region.
static void draw_preview_backdrop(const Synth& s, ImDrawList* dl, ImVec2 p0, float w, float h, int64_t pv_start, float tick_px) {
    const ImVec2 p1(p0.x + w, p0.y + h);
    dl->AddRectFilled(p0, p1, TC(CH_BG));
    const int64_t t_end = pv_start + (int64_t)std::ceil(w / tick_px);
    g_tsmap.for_each_beat(pv_start, t_end, [&](int64_t k, bool bar) {
        const float x = std::floor(p0.x + (k - pv_start) * tick_px);
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), bar ? TC(CH_GRID_BAR) : TC(CH_GRID_BEAT));
    });
    const float x0 = p0.x - pv_start * tick_px;
    draw_marker_lines(dl, s, x0, tick_px, p0.x, p1.x, p0.y, p1.y);
    draw_loop_band(dl, s, false, x0, tick_px, p0.x, p1.x, p0.y, p1.y);
}

static void draw_channel_preview(const Synth& s, int c, ImVec2 p0, float w, float h,
                                 int64_t pv_start, float tick_px, int64_t cur_tick) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p1(p0.x + w, p0.y + h);
    dl->PushClipRect(p0, p1, true);
    draw_preview_backdrop(s, dl, p0, w, h, pv_start, tick_px);

    // vertical range: this channel's lowest..highest note. The note height is this channel's own: as thick as the range allows (up to 40 px),
    // so only a channel with a wide pitch range gets thin notes.
    const std::vector<NoteEvent>& notes = s.tracks[c].notes;
    int lo, hi;
    preview_range(notes, lo, hi);
    const float rows = (float)(hi - lo + 1);
    const float pitch = std::min(40.0f, (h - 2.0f * 4.0f) / rows);          // pixels per semitone that would just fit
    const bool  tight = pitch < 1.0f;                                      // more semitones than pixels: every note is 1 px, its row rounded
    // Thin notes (under 4 px per semitone) are a whole number of pixels, so every note has the same thickness (no 1 px / 2 px mix). Thicker ones follow
    // the row height smoothly: a note edge sits on the rounded row boundary, so a note differs by at most a pixel while the Height slider moves.
    const bool  smooth = pitch >= 4.0f;
    const float nh = tight ? pitch : smooth ? pitch : std::floor(pitch);
    const float top = smooth ? p0.y + (h - nh * rows) * 0.5f : std::floor(p0.y + (h - nh * rows) * 0.5f);           // centre the notes when they are few

    const int chn = c;                                           // same colour as the piano roll and the cell on the left
    for (const NoteEvent& n : notes) {
        const int64_t len = n.length < 0 ? std::max<int64_t>(1, cur_tick - n.start) : n.length;
        const float x0 = std::floor(p0.x + (n.start - pv_start) * tick_px) + 1.0f;
        const float x1 = std::max(x0 + 2.0f, std::floor(p0.x + (n.start + len - pv_start) * tick_px));
        if (x1 < p0.x || x0 > p1.x) continue;
        const float y0 = std::floor(top + (hi - n.note) * nh + (tight ? 0.5f : 0.0f));
        const float y1 = tight ? y0 + 1.0f : y0 + std::max(1.0f, nh - 1.0f);
        const bool sounding = cur_tick >= 0 && cur_tick >= n.start && (n.length < 0 || cur_tick < n.start + n.length);
        const ImU32 fill = sounding ? theme::chan(chn, 0.3125f, 1.0f)
        : theme::chan(chn, 1.0f, 0.55f + 0.45f * n.velocity / 127.0f);
        if (smooth && !tight) {                                            // thick notes: edges at fractional heights, the edge pixel rows blended by coverage
            const float fy0 = top + (hi - n.note) * nh, fy1 = fy0 + nh - 1.0f;
            const float iy0 = std::floor(fy0), iy1 = std::floor(fy1);
            auto part = [&](float ya, float yb, float cover) {
                if (cover <= 0.0f || yb <= ya) return;
                const ImU32 a = (ImU32)std::lround(255.0f * std::min(cover, 1.0f) * (float)((fill >> 24) & 255) / 255.0f);
                dl->AddRectFilled(ImVec2(x0, ya), ImVec2(x1, yb), (fill & 0x00FFFFFFu) | (a << 24));
            };
            if (iy0 == iy1) part(iy0, iy0 + 1.0f, fy1 - fy0);
            else {
                part(iy0, iy0 + 1.0f, 1.0f - (fy0 - iy0));
                if (iy1 > iy0 + 1.0f) dl->AddRectFilled(ImVec2(x0, iy0 + 1.0f), ImVec2(x1, iy1), fill);
                part(iy1, iy1 + 1.0f, fy1 - iy1);
            }
        } else dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), fill);
    }

    if (cur_tick >= 0) {                                                   // playhead
        const float x = std::floor(p0.x + (cur_tick - pv_start) * tick_px);
        if (x >= p0.x && x <= p1.x) dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), TC(PLAYHEAD), 2.0f);
    }
    if (c == s.channel) dl->AddRect(p0, p1, TC(CH_CURRENT));
    dl->PopClipRect();
}

constexpr float PV_PPB_MIN = 8.0f, PV_PPB_MAX = 160.0f;   // zoom of the channel previews (pixels per beat)

// The popup of an instrument dropdown (Mixer strip, channel preview): a search box and the list of presets. Open it with
// ImGui::OpenPopup("##instp") inside the same PushID; a pick selects channel c (the instrument change works on the selected channel) and changes it.
// "Presets..." in the instrument popup: the settings of this channel as named presets kept in the program's config (chpreset.h). Click = load,
// the name box + Save keeps the channel as it is now. "Apply instrument" off loads everything but the instrument; "Keep effects" on leaves the
// channel's Rev / Cho sends and equalizer as they are. Returns true when a preset was loaded (the caller closes its popup too).
static bool channel_presets_popup(Synth& s, int c) {
    static PresetListState st;
    static char nm[64];
    static bool apply_inst = true, keep_fx = false;
    struct Undo { bool have = false;  int c = 0;  chp::Preset p;  int inst = 0;  Synth::SampleCfg smp; };      // what the channel was before the last load
    static Undo undo;
    bool loaded = false;
    if (ImGui::Button("Presets...##chp")) { st.names = chp::list();  st.del_pending.clear();  st.ren_from.clear();  ImGui::OpenPopup("##chpre"); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Channel presets: save this channel's instrument and settings under a name, or load a saved one.");
    if (!ImGui::BeginPopup("##chpre")) return false;
    const float w = 320.0f;
    ImGui::TextDisabled("Presets for %s", ch_text(s, c).c_str());
    auto do_apply = [&](const chp::Preset& p, const std::string& what) {
        undo.have = true;  undo.c = c;  undo.p = chp::capture(s, c);  undo.inst = s.ch[c].preset;  undo.smp = s.ch[c].smp;
        const std::string note = chp::apply(s, c, p, apply_inst, keep_fx);
        ui_toast("Channel " + std::to_string(c + 1) + ": preset " + what + (note.empty() ? "" : " (" + note + ")"), !note.empty());
        loaded = true;
        ImGui::CloseCurrentPopup();
    };
    CheckBox("Apply instrument", &apply_inst);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("On: the preset's instrument is loaded too. Off: only the settings (volume, pan, sound ...) are loaded.\nThe instrument is looked up by bank and program in the loaded soundfont. A preset made from a channel with its own sounds (Sampler tab)\ncarries them too (their settings and file names: the files stay in the samples folder).");
    ImGui::SameLine();
    CheckBox("Keep effects", &keep_fx);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("On: the channel's Rev / Cho sends and its equalizer stay as they are.\nOff: the preset's sends and equalizer are loaded.");
    if (ImGui::Selectable("Default (all settings reset)")) do_apply(chp::Preset{}, "Default");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Volume, pan, velocity ... back to their starting values; the instrument is not part of it.");
    if (undo.have) {
        if (ImGui::Selectable(("Undo the last load (channel " + std::to_string(undo.c + 1) + ")").c_str())) {
            chp::apply(s, undo.c, undo.p, false, false);                                        // the settings, the sends and the equalizer ...
            if (!(s.ch[undo.c].smp == undo.smp)) { s.ch[undo.c].smp = undo.smp;  s.samp_rt[undo.c].clear();  s.apply_sample(undo.c); }   // ... the sampler sounds
            if (s.ch[undo.c].preset != undo.inst) { const int sel = s.channel;  s.select_channel(undo.c);  s.select_preset(undo.inst);  if (sel != undo.c) s.select_channel(sel); }   // ... and the instrument
            undo.have = false;
            ui_toast("Channel " + std::to_string(c + 1) + ": back as before the preset", false);
            loaded = true;
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Puts the channel back as it was before the last preset was loaded.");
    }
    ImGui::TextDisabled("Saved presets");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Kept as plain text files in\n%s", chp::dir().string().c_str());
    const std::string clicked = preset_list<ChpApi>(st, "##chplist", w, "", "Export channel preset");
    if (!clicked.empty()) {
        chp::Preset p;  std::string m;
        if (fp::chan_load(clicked, p, m)) { std::snprintf(nm, sizeof nm, "%s", fp::shown(clicked).c_str());  do_apply(p, "\"" + fp::shown(clicked) + "\""); }
        else ui_toast(m, true);
    }
    ImGui::Separator();
    ImGui::TextUnformatted("Save this channel as:");
    ImGui::SetNextItemWidth(w - 60.0f);
    bool save = ImGui::InputTextWithHint("##chpname", "name", nm, sizeof nm, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Save##chp")) save = true;
    const std::string clean = chp::clean_name(nm);
    if (!clean.empty() && chp::exists(clean)) ImGui::TextDisabled("A preset with this name is replaced.");
    if (save) {
        std::string m;
        if (clean.empty()) ui_toast("Type a name for the preset", true);
        else if (chp::save(clean, chp::capture(s, c), m)) { st.names = chp::list();  ui_toast("Saved channel preset \"" + clean + "\"", false);  std::snprintf(nm, sizeof nm, "%s", clean.c_str()); }
        else ui_toast(m, true);
    }
    if (ImGui::Button("Import...##chp")) {
        if (g_eq_io_dir.empty()) { const char* h = std::getenv("HOME");  g_eq_io_dir = h && *h ? fs::path(h) : fs::path("."); }
        open_browser(fb_preset_import, "Import a channel or mixer preset", ".*", g_eq_io_dir);
        ImGui::CloseCurrentPopup();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Read a preset file (a channel preset or a mixer preset: the program sees which). A copy is kept in the saved presets.");
    ImGui::EndPopup();
    return loaded;
}

void instrument_popup(Synth& s, int c) {
    if (!ImGui::BeginPopup("##instp")) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    static ImGuiTextFilter filt;
    const int pr = s.ch[c].preset;
    if (ImGui::IsWindowAppearing()) { filt.Clear();  ImGui::SetKeyboardFocusHere(); }
    ImGui::TextDisabled("%s instrument", ch_text(s, c).c_str());
    ImGui::SameLine();
    if (channel_presets_popup(s, c)) { ImGui::CloseCurrentPopup();  ImGui::EndPopup();  return; }
    filt.Draw("##filter", 260.0f);
    if (!s.ch[c].smp.zones.empty()) {                                       // the channel has its own sound (Sampler tab): switch between it and the soundfont
        const bool on = s.ch[c].smp.on;
        const std::string lbl = std::string(on ? "Back to the soundfont" : "Play the sampler sound") + ": " + s.sample_label(c);
        std::string shown = lbl;                                            // a long name must not widen the pop-up: cut it to the list's width, the full name is in the tooltip
        const float maxw = 260.0f - ImGui::GetStyle().FramePadding.x * 2.0f;
        if (ImGui::CalcTextSize(shown.c_str()).x > maxw) {
            while (shown.size() > 1 && ImGui::CalcTextSize((shown + "...").c_str()).x > maxw) shown.pop_back();
            shown += "...";
        }
        if (ImGui::Selectable(shown.c_str(), false, 0, ImVec2(260.0f, 0.0f))) { s.ch[c].smp.on = !on;  s.apply_sample(c);  ImGui::CloseCurrentPopup(); }
        if (shown != lbl && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", lbl.c_str());
    }
    if (ImGui::BeginChild("##instlist", ImVec2(260.0f, 300.0f), ImGuiChildFlags_None)) {
        for (int i = 0; i < (int)s.preset_names.size(); ++i) {
            if (!filt.PassFilter(s.preset_names[i].c_str())) continue;
            if (ImGui::Selectable(s.preset_names[i].c_str(), i == pr)) {
                if (s.channel != c) s.select_channel(c);
                s.select_preset(i);
                if (s.ch[c].smp.on) { s.ch[c].smp.on = false;  s.apply_sample(c); }   // a soundfont instrument was picked: the sampler sound steps aside
                ImGui::CloseCurrentPopup();
            }
            if (i == pr && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY(0.5f);
        }
    }
    ImGui::EndChild();
    ImGui::EndPopup();
}

// One click unmutes every channel (greyed out while nothing is muted).
void mutes_off_button(Synth& s) {
    bool any = false;
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) any = any || s.ch[c].muted;
    ImGui::BeginDisabled(!any);
    if (ImGui::Button("Mutes off")) s.clear_mutes();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip(any ? "Unmute every channel." : "No channel is muted.");
}

// One click turns every solo off (greyed out while nothing is soloed).
void solos_off_button(Synth& s) {
    bool any = false;
    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) any = any || s.ch[c].solo;
    any = any || arec::any_solo();
    ImGui::BeginDisabled(!any);
    if (ImGui::Button("Solos off")) s.clear_solos();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip(any ? "Turn the solo off on every channel." : "No channel is soloed.");
}

void draw_channel_list(Synth& s) {
    static float   pv_ppb   = 24.0f;       // preview zoom: pixels per beat
    static int64_t pv_start = 0;           // first tick shown in every preview
    static bool    was_running = false;
    static bool    pv_dragging = false;    // a drag started on a preview: pan instead of selecting
    static int64_t pv_origin   = 0;        // pv_start when the mouse went down on a preview
    static int     td_ch = -1, td_idx = -1;  // a take of a Rec row is being dragged (instead of the previews: the mouse went down on it)
    static double  td_grab = 0.0;          // ... where in the take (in ticks) the mouse took hold
    static int64_t td_orig = 0;            // ... its start frame before the drag (Del puts it back)
    static bool    td_moved = false;       // ... it has moved
    static int     hit_ch = -1, hit_idx = -1;   // the take under the mouse in the last frame (what a press takes hold of)
    static float   pv_wheel    = 0.0f;     // Shift+wheel seen over a preview in the last frame, applied before the rows are drawn
    static float   pv_w        = 0.0f;     // width of a preview in pixels (last frame): how much of the song is on screen

    const bool running = g_transport_running.load();
    const int64_t cur_tick = running ? frames_to_ticks(g_song_pos.load()) : -1;
    if (was_running && !running) pv_start = 0;                             // stopped: back to the start
    was_running = running;
    const float tick_px = pv_ppb / PPQ;

    // ---- controls: zoom, and where the previews start (while stopped) ----
    int64_t end_tick = 0;
    for (const Track& t : s.tracks) for (const NoteEvent& n : t.notes) end_tick = std::max(end_tick, n.start + std::max<int64_t>(n.length, 0));
    end_tick = std::max(end_tick, frames_to_ticks(arec::end_frame()));
    LabelIcon(IC_ZOOM, "Zoom:", "Zoom: how many pixels one beat takes in the previews.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::SliderFloat("##pvzoom", &pv_ppb, PV_PPB_MIN, PV_PPB_MAX, "%.0f px/beat");
    ImGui::SameLine();
    LabelIcon(IC_HEIGHT, "Height:", "Height: of a channel row.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    ImGui::SliderFloat("##pvrowh", &g_prefs.ch_row_h, 56.0f, 400.0f, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Height of a channel row (the notes in it get thicker too).");
    ImGui::SameLine();
    follow_button("##pvfollow");
    ImGui::SameLine();
    ImGui::Text("View:");
    ImGui::SameLine();
    {
        ViewBarInfo vb;
        vb.total   = g_tsmap.bar_to_tick(g_tsmap.pos(end_tick).bar + 2);
        vb.visible = pv_w > 1.0f ? (int64_t)(pv_w / tick_px) : g_tsmap.bar_to_tick(8);
        vb.start   = pv_start;
        vb.vmin    = (int64_t)(std::max(pv_w, 100.0f) * PPQ / PV_PPB_MAX);   // the zoom limits of the slider
        vb.vmax    = (int64_t)(std::max(pv_w, 100.0f) * PPQ / PV_PPB_MIN);
        vb.cur     = frames_to_ticks(g_song_pos.load());                  // also when stopped (grey line)
        vb.lead    = follow_lead_ticks(pv_w, 0.0f, tick_px);
        if (s.loop_on && s.has_loop()) { vb.loop_s = s.loop_start;  vb.loop_e = s.loop_end; }
        int64_t ns, nv;
        if (view_bar("##pvbar", vb, ns, nv)) {
            if (running) g_follow_paused = true;                           // scrolling by hand while playing: the view stays (Follow button resumes)
            pv_start = std::max<int64_t>(0, ns);
            if (nv != vb.visible && pv_w > 1.0f) pv_ppb = std::clamp(pv_w * PPQ / (float)nv, PV_PPB_MIN, PV_PPB_MAX);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("The whole song; the box is what the previews show.\nDrag the box to scroll, click to jump, drag its edges to zoom.\nOr drag any preview left and right. While playing, scrolling by hand pauses following (click Follow to resume).");
    }

    // Dragging a preview pans all of them. The drag is detected in the loop below (it needs the row that is active),
    // and applied here, before any row is drawn, so every row uses the same start in the same frame.
    // It follows the total mouse movement since the press, so the preview stays under the pointer.
    if (pv_dragging && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        pv_start = std::clamp<int64_t>(pv_origin - (int64_t)std::llround(ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f).x / tick_px), 0, end_tick);
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    }

    if (pv_wheel != 0.0f) {                                                // Shift + wheel: one notch = 60 px, wheel up = earlier
        if (running) g_follow_paused = true;
        pv_start = std::clamp<int64_t>(pv_start - (int64_t)std::llround(pv_wheel * 60.0f / tick_px), 0, end_tick);
        pv_wheel = 0.0f;
    }

    const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;   // no borders at all
    if (!ImGui::BeginTable("##channels", 2, tf, ImVec2(0, 0))) return;
    const float ms_w = ImGui::GetFrameHeight() * 0.8f + std::max(ImGui::CalcTextSize("M").x, ImGui::CalcTextSize("S").x);   // one Mute / Solo switch
    const float ch_w = ImGui::CalcTextSize("Channel 16").x + ms_w + 12.0f + BARS_W + ImGui::GetStyle().CellPadding.x * 2 + 28.0f;
    ImGui::TableSetupColumn("Channel", ImGuiTableColumnFlags_WidthFixed, ch_w);
    ImGui::TableSetupColumn("Notes", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupScrollFreeze(0, 1);                                   // the ruler row stays on top while the channels scroll

    const float row_h = std::clamp(g_prefs.ch_row_h, 56.0f, 400.0f);

    // ---- the ruler: bar numbers, signature and tempo labels, markers, the loop strip (the same as the Piano Roll's and the Control tab's) ----
    {
        static bool seek_drag = false;
        ImGui::TableNextRow(ImGuiTableRowFlags_None, ROLL_RULER_H);
        ImGui::TableNextColumn();
        ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, TC(RULER_BG));
        {                                                                  // above the channel labels: Mutes off, Solos off, Ruler snap
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 2.0f));
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 6.0f);
            mutes_off_button(s);
            ImGui::SameLine();
            solos_off_button(s);
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 6.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Ruler snap");
            ImGui::SameLine();
            static const char* RS_NAMES[] = { "As roll", "1/4", "1/8", "1/16", "1/32", "Off" };
            ImGui::SetNextItemWidth(70.0f);
            ImGui::Combo("##rulersnap", &g_prefs.ruler_snap, RS_NAMES, IM_ARRAYSIZE(RS_NAMES));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Ruler snap: what the rulers (Channels, Piano Roll, Control tab) snap to: a click for the start position, the loop drag, new markers, and the time shown on hover.\nAs roll: the Piano Roll's Snap box. Off: the exact position.");
            ImGui::PopStyleVar(2);
        }
        ImGui::TableNextColumn();
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const float  w  = ImGui::GetContentRegionAvail().x;
        ImGui::InvisibleButton("##pvruler", ImVec2(w, ROLL_RULER_H));
        const bool hovered = ImGui::IsItemHovered();
        const float x_tick0 = p0.x - pv_start * tick_px, x_r = p0.x + w;
        const ImVec2 mp = ImGui::GetMousePos();
        const int64_t m_tick = (int64_t)std::floor((mp.x - x_tick0) / tick_px);
        const bool in_mrow  = in_marker_row(mp, p0.y, p0.x, hovered);
        const bool in_ruler = hovered && !in_mrow;
        if (in_ruler) ui_hint("Ruler: click or drag = start position (jumps while playing) | double-click = time signature from that bar | right-drag = loop region, right-click clears it");
        if (hovered && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) ruler_hover_tip(m_tick, ruler_step(roll_snap_step()));
        if (in_ruler) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (in_ruler && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !s.recording) seek_drag = true;
        if (seek_drag) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !s.recording) {
                const int64_t tk = std::max<int64_t>(0, g_tsmap.snap_round(m_tick, ruler_step(roll_snap_step())));
                if (tk != s.play_from || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { s.seek(tk);  g_follow_paused = false; }
            } else seek_drag = false;
        }
        if (in_ruler && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !s.recording && !running) g_ts_edit_bar = g_tsmap.pos(g_tsmap.bar_start(std::max<int64_t>(0, m_tick))).bar;
        loop_ruler_mouse(s, in_ruler, m_tick);
        marker_ruler_ui(s, in_mrow, mp, x_tick0, tick_px, m_tick);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const int64_t t_first = pv_start, t_last = pv_start + (int64_t)std::ceil(w / tick_px);
        dl->PushClipRect(p0, ImVec2(x_r, p0.y + ROLL_RULER_H), true);
        dl->AddRectFilled(p0, ImVec2(x_r, p0.y + ROLL_RULER_H), TC(RULER_BG));
        draw_loop_band(dl, s, true, x_tick0, tick_px, p0.x, x_r, p0.y, p0.y + ROLL_RULER_H);
        draw_marker_flags(dl, s, x_tick0, tick_px, p0.x, x_r, p0.y, true);     // (a table scrolled down by even one pixel ignores the clip rectangle:
        draw_bar_numbers(dl, t_first, t_last, tick_px, x_tick0, p0.y, p0.x);   //  so nothing that starts left of the ruler is drawn at all)
        for (const TempoPoint& tp : g_tempo) {
            const float x = std::floor(x_tick0 + tp.tick * tick_px);
            if (x < p0.x || x > x_r) continue;                               // (not clipped when the table is scrolled: see below)
            char b[16];  std::snprintf(b, sizeof b, "%.4g", tp.bpm);
            dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p0.y + ROLL_RULER_H), TC(RULER_TEMPO), 2.0f);
            const float lx = x + tempo_label_dx(tp.tick);
            if (lx >= p0.x) dl->AddText(ImVec2(lx, p0.y + 2.0f), TC(RULER_TEMPO), b);
        }
        {                                                                  // start position
            const float x = x_tick0 + s.play_from * tick_px, y = p0.y + ROLL_RULER_H;
            // (the clip rectangle alone is not enough: a table that is scrolled down by even one pixel merges its draw commands and drops it,
            // so what lies left of the ruler would show above the buttons; skip what is outside)
            if (x >= p0.x && x <= x_r) dl->AddTriangleFilled(ImVec2(x - 5.0f, y - 10.0f), ImVec2(x + 5.0f, y - 10.0f), ImVec2(x, y - 1.0f), TC(RULER_START));
        }
        dl->PopClipRect();
    }

    for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
        ImGui::PushID(c);
        ImGui::TableNextRow();

        // Column 1: "Channel N" with the two level bars at the right end of the same cell
        ImGui::TableNextColumn();
        ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, theme::chan(c, 0.9375f, 0.62f));
        char num[24]; std::snprintf(num, sizeof num, "Channel %d", c + 1);
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));       // the blue bar marks the selection
        ImGui::PushStyleColor(ImGuiCol_HeaderActive,  ImVec4(0, 0, 0, 0));
        ImGui::SetNextItemAllowOverlap();                                         // the Mute / Solo switches sit on top of it
        if (ImGui::Selectable("##channel", false, ImGuiSelectableFlags_None, ImVec2(0, row_h)))
            s.select_channel(c);
        ImGui::PopStyleColor(2);
        const bool rename_ask = ImGui::IsItemHovered() && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right));
        const bool label_hov = ImGui::IsItemHovered();
        if (s.ch[c].name.empty()) item_text(num, 14.0f);
        else {                                                                    // the name, with "Channel N" small underneath
            const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float cy = (mn.y + mx.y) * 0.5f, lh = ImGui::GetTextLineHeight();
            dl->PushClipRect(ImVec2(mn.x, mn.y), ImVec2(mx.x - BARS_W - 8.0f - 10.0f - ms_w - 8.0f, mx.y), true);
            dl->AddText(ImVec2(mn.x + 14.0f, cy - lh), ImGui::GetColorU32(ImGuiCol_Text), s.ch[c].name.c_str());
            dl->AddText(ImVec2(mn.x + 14.0f, cy + 1.0f), TC(CH_NUMBER), num);
            dl->PopClipRect();
        }
        if (label_hov) ImGui::SetTooltip("%s\nClick to select, double-click or right-click to rename.", s.ch[c].name.empty() ? num : (std::string(num) + ": " + s.ch[c].name).c_str());
        channel_rename_popup(s, c, rename_ask);
        const ImVec2 rmin = ImGui::GetItemRectMin(), rmax = ImGui::GetItemRectMax();
        if (c == s.channel) {                                              // selected channel: light-blue bar on the left edge
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float bx = std::max(rmin.x, dl->GetClipRectMin().x);     // the item rect starts left of the visible cell
            dl->AddRectFilled(ImVec2(bx, rmin.y), ImVec2(bx + 5.0f, rmax.y), TC(CH_SELECT_BAR));
        }
        draw_level_bars(ImVec2(rmax.x - BARS_W - 8.0f, rmin.y),
                        g_level[c][0].load(), g_level[c][1].load(), rmax.y - rmin.y);

        // Mute and Solo: two switches, one above the other, just left of the level bars
        {
            const float fh = ImGui::GetFrameHeight();
            const float sx = rmax.x - BARS_W - 8.0f - 10.0f - ms_w;
            const float sy = rmin.y + (rmax.y - rmin.y - 2.0f * fh) * 0.5f;
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(sx - 5.0f, sy - 3.0f), ImVec2(sx + ms_w + 5.0f, sy + 2.0f * fh + 3.0f),
                                                        TC(CH_LABEL_BACK));   // dark backing: readable on every row colour
            ImGui::SetCursorScreenPos(ImVec2(sx, sy));
            bool m = s.ch[c].muted;
            if (icon_available(IC_CH_MUTE) ? IconSized("##mute", IC_CH_MUTE, ImVec2(ms_w, fh), m, TC(CH_MUTE)) && (m = !m, true)
                                           : Toggle("##mute", &m, "M", nullptr, TC(CH_MUTE))) s.set_muted(c, m);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mute channel %d: silent, but it still plays along.", c + 1);
            ImGui::SetCursorScreenPos(ImVec2(sx, sy + fh));
            bool so = s.ch[c].solo;
            if (icon_available(IC_CH_SOLO) ? IconSized("##solo", IC_CH_SOLO, ImVec2(ms_w, fh), so, TC(CH_SOLO)) && (so = !so, true)
                                           : Toggle("##solo", &so, "S", nullptr, TC(CH_SOLO))) s.set_solo(c, so);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Solo channel %d: while any channel is soloed, only the soloed ones are heard.", c + 1);
        }

        // Column 2: a preview of this channel's notes; clicking selects the channel, with no hover highlight
        ImGui::TableNextColumn();
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const float  w  = ImGui::GetContentRegionAvail().x;
        pv_w = w;
        if (c == 0 && running) {                                           // same width for every row: update the view once
            pv_start = follow_view_start(pv_start, (int64_t)(w / tick_px), cur_tick, follow_lead_ticks(w, 0.0f, tick_px));
        }
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive,  ImVec4(0, 0, 0, 0));
        ImGui::SetNextItemAllowOverlap();                                  // the instrument name on it is a dropdown
        const bool clicked = ImGui::Selectable("##preview", false, ImGuiSelectableFlags_None, ImVec2(0, row_h));
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemActivated()) pv_origin = pv_start;                // remember where the view was when the mouse went down
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) { pv_dragging = true;  if (running) g_follow_paused = true; }
        if (clicked && !pv_dragging) s.select_channel(c);                  // a drag is a pan, not a click
        if (ImGui::IsItemHovered()) ui_hint("Click: select this channel | drag: scroll the previews | Shift+wheel: scroll sideways");
        if (ImGui::IsItemHovered()) {                                      // Shift + wheel over a preview scrolls them sideways
            const ImGuiIO& io = ImGui::GetIO();
            const float wheel = io.MouseWheelH != 0.0f ? io.MouseWheelH : (io.KeyShift ? io.MouseWheel : 0.0f);
            if (wheel != 0.0f) pv_wheel += wheel;
        }
        draw_channel_preview(s, c, p0, w, row_h, pv_start, tick_px, cur_tick);

        {                                                                  // instrument name in the corner: click it to pick another instrument
            const int p = s.ch[c].preset;
            std::string samp_name;
            if (s.ch[c].smp.on) samp_name = "Sampler: " + s.sample_label(c);
            const char* inm = s.ch[c].smp.on ? samp_name.c_str() : p < (int)s.preset_names.size() ? s.preset_names[p].c_str() : "?";
            const float tw = ImGui::CalcTextSize(inm).x, th = ImGui::GetTextLineHeight();
            ImGui::SetCursorScreenPos(ImVec2(p0.x + 2.0f, p0.y + 1.0f));
            ImGui::SetNextItemAllowOverlap();
            if (ImGui::InvisibleButton("##inst", ImVec2(std::min(tw + 22.0f, std::max(20.0f, w - 6.0f)), th + 4.0f))) ImGui::OpenPopup("##instp");
            const bool ih = ImGui::IsItemHovered();
            if (ih) ImGui::SetTooltip("Instrument of channel %d: click to change it.", c + 1);
            ImDrawList* idl = ImGui::GetWindowDrawList();
            idl->AddText(ImVec2(p0.x + 6.0f, p0.y + 3.0f), ih ? TC(CH_NAME) : TC(CH_NAME_DIM), inm);
            const float ax = p0.x + 6.0f + tw + 9.0f, ay = p0.y + 3.0f + th * 0.5f;      // a small arrow after the name: this is a dropdown
            draw_arrow(idl, ARROW_DOWN, ImVec2(ax, ay), 10.0f, ih ? TC(CH_NAME) : TCA(CH_NAME_DIM, 110));
            instrument_popup(s, c);
        }

        ImGui::PopID();
    }

    // ---- Rec 1 and Rec 2: the waveforms of the audio takes on the same time line, with their own Mute / Solo and level bars
    for (int a = 0; a < arec::CHANNELS; ++a) {
        arec::Chan& ac = arec::g_chan[a];
        ImGui::PushID(1000 + a);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, TCA(REC_ON, 50));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive,  ImVec4(0, 0, 0, 0));
        ImGui::SetNextItemAllowOverlap();
        ImGui::Selectable("##recrow", false, ImGuiSelectableFlags_None, ImVec2(0, row_h));
        ImGui::PopStyleColor(2);
        const ImVec2 rmin = ImGui::GetItemRectMin(), rmax = ImGui::GetItemRectMax();
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float cy = (rmin.y + rmax.y) * 0.5f, lh = ImGui::GetTextLineHeight();
            char nm[16], sub_t[40];
            std::snprintf(nm, sizeof nm, "Rec %d", a + 1);
            const int nt = (int)ac.takes.size();
            if (ac.armed) std::snprintf(sub_t, sizeof sub_t, "armed, %d take%s", nt, nt == 1 ? "" : "s");
            else          std::snprintf(sub_t, sizeof sub_t, "%d take%s", nt, nt == 1 ? "" : "s");
            dl->PushClipRect(ImVec2(rmin.x, rmin.y), ImVec2(rmax.x - BARS_W - 8.0f - 10.0f - ms_w - 8.0f, rmax.y), true);
            dl->AddText(ImVec2(rmin.x + 14.0f, cy - lh), ac.armed ? TC(REC_ON) : ImGui::GetColorU32(ImGuiCol_Text), nm);
            dl->AddText(ImVec2(rmin.x + 14.0f, cy + 1.0f), TC(CH_NUMBER), sub_t);
            dl->PopClipRect();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Audio channel Rec %d: its takes play with the song (record them with its R button and Record; arm and input in the Mixer).", a + 1);
        draw_level_bars(ImVec2(rmax.x - BARS_W - 8.0f, rmin.y), g_audio_level[a][0].load(), g_audio_level[a][1].load(), rmax.y - rmin.y);
        {
            const float fh = ImGui::GetFrameHeight();
            const float sx = rmax.x - BARS_W - 8.0f - 10.0f - ms_w;
            const float sy = rmin.y + (rmax.y - rmin.y - 2.0f * fh) * 0.5f;
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(sx - 5.0f, sy - 3.0f), ImVec2(sx + ms_w + 5.0f, sy + 2.0f * fh + 3.0f), TC(CH_LABEL_BACK));
            ImGui::SetCursorScreenPos(ImVec2(sx, sy));
            bool m = ac.mute;
            if (icon_available(IC_CH_MUTE) ? IconSized("##mute", IC_CH_MUTE, ImVec2(ms_w, fh), m, TC(CH_MUTE)) && (m = !m, true)
                                           : Toggle("##mute", &m, "M", nullptr, TC(CH_MUTE))) { ac.mute = m;  audio_chan_mix(a, ac.level, ac.balance, ac.mute); }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mute the takes of Rec %d: silent, but they still play along.", a + 1);
            ImGui::SetCursorScreenPos(ImVec2(sx, sy + fh));
            bool so = ac.solo;
            if (icon_available(IC_CH_SOLO) ? IconSized("##solo", IC_CH_SOLO, ImVec2(ms_w, fh), so, TC(CH_SOLO)) && (so = !so, true)
                                           : Toggle("##solo", &so, "S", nullptr, TC(CH_SOLO))) arec::set_solo(a, so);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Solo Rec %d: while anything is soloed (a channel or Rec 1 / Rec 2), only the soloed ones are heard.", a + 1);
        }

        ImGui::TableNextColumn();
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const float  w  = ImGui::GetContentRegionAvail().x;
        pv_w = w;
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive,  ImVec4(0, 0, 0, 0));
        const bool clicked = ImGui::Selectable("##audiopv", false, ImGuiSelectableFlags_None, ImVec2(0, row_h));
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemActivated()) {
            pv_origin = pv_start;
            if (hit_ch == a && hit_idx >= 0 && hit_idx < (int)ac.takes.size() && !arec::recording()) {       // the press is on a take: it is the one to drag
                td_ch = a;  td_idx = hit_idx;  td_moved = false;  td_orig = ac.takes[(size_t)td_idx].start;
                g_take_ch = a;  g_take_idx = td_idx;
                td_grab = (double)pv_start + (double)(ImGui::GetMousePos().x - p0.x) / tick_px - tempo_ticks_d((double)td_orig);
            }
        }
        bool td_here = false;                                              // this row is moving a take now
        if (td_ch == a) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || td_idx >= (int)ac.takes.size()) td_ch = -1;
            else if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) { arec::move_take(a, td_idx, td_orig);  if (td_moved) arec::undo_drop_last();  td_ch = -1;  td_moved = false; }
            else if (td_moved || ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
                if (!td_moved) arec::undo_mark();                          // the whole drag is one undo step (Audio tab: Ctrl+Z)
                td_moved = true;  td_here = true;
                double tk = (double)pv_start + (double)(ImGui::GetMousePos().x - p0.x) / tick_px - td_grab;
                const int step = ruler_step(roll_snap_step());
                if (step > 1) tk = (double)snap_round((int64_t)std::llround(tk), step);
                const int64_t f = std::max<int64_t>(0, (int64_t)std::llround(tempo_frames_d(std::max(0.0, tk))));
                if (f != ac.takes[(size_t)td_idx].start) { td_idx = arec::move_take(a, td_idx, f);  g_take_idx = td_idx; }
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                char pb[40];  fmt_pos(pb, sizeof pb, frames_to_ticks(ac.takes[(size_t)td_idx].start));
                ImGui::SetTooltip("Rec %d: starts at %s", a + 1, pb);
            }
        }
        if (!td_here && td_ch != a && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) { pv_dragging = true;  if (running) g_follow_paused = true; }
        const bool pv_hov = ImGui::IsItemHovered();
        if (pv_hov) {
            ui_hint("Click a take: select it | drag a take: move it (snaps to the ruler snap; Del puts it back) | drag empty space: scroll the previews | Shift+wheel: scroll sideways");
            const ImGuiIO& io = ImGui::GetIO();
            const float wheel = io.MouseWheelH != 0.0f ? io.MouseWheelH : (io.KeyShift ? io.MouseWheel : 0.0f);
            if (wheel != 0.0f) pv_wheel += wheel;
        }
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 p1(p0.x + w, p0.y + row_h);
            dl->PushClipRect(p0, p1, true);
            draw_preview_backdrop(s, dl, p0, w, row_h, pv_start, tick_px);
            const arec::Take* hit = draw_take_waves(dl, a, p0.x - pv_start * tick_px, tick_px, p0.x, p1.x, p0.y + 2.0f, row_h - 4.0f, pv_hov ? ImGui::GetMousePos() : ImVec2(-1e9f, -1e9f));
            if (cur_tick >= 0) {
                const float x = std::floor(p0.x + (cur_tick - pv_start) * tick_px);
                if (x >= p0.x && x <= p1.x) dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), TC(PLAYHEAD), 2.0f);
            }
            dl->PopClipRect();
            if (pv_hov) { hit_ch = hit ? a : -1;  hit_idx = hit ? (int)(hit - ac.takes.data()) : -1; }
            if (hit && !td_here) {
                if (clicked && !pv_dragging && !td_moved) { g_take_ch = a;  g_take_idx = (int)(hit - ac.takes.data()); }
                ImGui::SetTooltip(hit->data ? "Rec %d: %s\nClick: select it | drag: move it (Audio tab: undo, rename, cut)" : "Rec %d: %s\nThe sound file is missing (relink it in the Audio tab)", a + 1, hit->file.c_str());
            }
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) pv_dragging = false;
}


void fmt_time(char* buf, size_t n, int64_t ticks) {            // ticks -> m:ss.mmm, following the tempo map
    const double secs = ticks_to_frames(ticks) / (double)g_sample_rate * audio_play_speed();   // song time at the real tempo
    std::snprintf(buf, n, "%d:%06.3f", (int)(secs / 60.0), std::fmod(secs, 60.0));
}

void fmt_pos(char* buf, size_t n, int64_t ticks) {             // bar.beat.tick (bar and beat start at 1)
    const tsig::Pos p = g_tsmap.pos(ticks);
    std::snprintf(buf, n, "%d.%d.%03d", (int)p.bar + 1, p.beat + 1, (int)p.sub);
}

void draw_notes_tab(Synth& s) {
    Track& t = s.tracks[s.channel];

    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s: %d notes", ch_text(s, s.channel).c_str(), (int)t.notes.size());
    ImGui::SameLine();
    const bool can_clear = !s.recording && s.held.empty() && !t.notes.empty();   // open notes point into this vector
    ImGui::BeginDisabled(!can_clear);
    if (IconButton("clearnotes", IC_CLEAR, "Clear")) {
        s.push_undo(s.channel);
        t.notes.clear();
        s.status = "Cleared channel " + std::to_string(s.channel + 1);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Clear: remove every note of this channel (Undo brings them back).\nDisabled while recording or while a key is held.");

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
            ImGui::TableNextColumn(); ImGui::TextUnformatted(notenames::name(n.note));
            ImGui::TableNextColumn();
            if (n.length < 0) ImGui::TextDisabled("held...");
            else ImGui::Text("%.2f", n.length / (double)PPQ);
            ImGui::TableNextColumn(); ImGui::Text("%d", n.velocity);
        }
    }
    clip.End();
    ImGui::EndTable();
}
