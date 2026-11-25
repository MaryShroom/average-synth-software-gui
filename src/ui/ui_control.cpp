#include "ui_internal.h"
#include "audiorec.h"

// ---------------------------------------------------------------- control tab

// The ten lanes, in CtlType order: how each is drawn and what its numbers mean.
struct CtlLaneInfo { const char* name; int vmax; int center; int color_id; };   // color_id: a theme colour (theme::Id)    // center: the value with a guide line and the fill baseline (-1 = none)
static const CtlLaneInfo CTL_LANES[CTL_COUNT] = {
    { "Bend",    BEND_MAX, BEND_CENTER, theme::CTL_BEND },
    { "Mod",     127,      -1,          theme::CTL_MOD },
    { "Sustain", 127,      -1,          theme::CTL_SUSTAIN },
    { "Volume",  127,      -1,          theme::CTL_VOLUME },
    { "Pan",     127,      64,          theme::CTL_PAN },
    { "Bright",  127,      64,          theme::CTL_BRIGHT },        // the sound controllers of WASTE (live sliders in the Mixer, CC 74 / 71 / 72 / 73 and pressure)
    { "Resonance", 127,    64,          theme::CTL_RESONANCE },
    { "Release", 127,      64,          theme::CTL_RELEASE },
    { "Attack",  127,      64,          theme::CTL_ATTACK },
    { "Pressure", 127,     -1,          theme::CTL_PRESSURE },
    { "Expression", 127,   -1,          theme::CTL_EXPRESSION },    // CC 11, a second volume: the Expression knob is what it holds before its first event
    { "Breath",  127,      -1,          theme::CTL_BREATH },        // CC 2: multiplies the volume (127 = open)
    { "Portamento", 127,   -1,          theme::CTL_PORTA },         // CC 65: glide on (64..127) / off
    { "Glide time", 127,   -1,          theme::CTL_PORTATIME },     // CC 5: how long the glide takes
    { "Legato",  127,      -1,          theme::CTL_LEGATO },        // CC 68: portamento only between overlapping keys, On / Off
    { "Custom 1", 127,     -1,          theme::CTL_CUSTOM },        // free lanes: each has a CC number and a target (the lane settings row)
    { "Custom 2", 127,     -1,          theme::CTL_CUSTOM },
    { "Custom 3", 127,     -1,          theme::CTL_CUSTOM },
    { "Custom 4", 127,     -1,          theme::CTL_CUSTOM },
    { "Custom 5", 127,     -1,          theme::CTL_CUSTOM },
    { "Custom 6", 127,     -1,          theme::CTL_CUSTOM },
    { "Custom 7", 127,     -1,          theme::CTL_CUSTOM },
    { "Custom 8", 127,     -1,          theme::CTL_CUSTOM },
};
static_assert(sizeof(CTL_LANES) / sizeof(CTL_LANES[0]) == CTL_COUNT, "a lane entry is missing");
static bool onoff_lane(int l) { return l == CTL_SUSTAIN || l == CTL_LEGATO; }    // lanes drawn as On bars

// The Tempo lane: the song's tempo as a sixth lane of the Control tab (one for the whole song, not per channel). A lane value is
// (BPM - BPM_MIN) * 2, so 0..780 covers 10..400 BPM in half-BPM steps; the exact numbers are in the "Tempo points" list under the graph.
constexpr int LANE_TEMPO = CTL_COUNT;
constexpr int TEMPO_VMAX = (int)((BPM_MAX - BPM_MIN) * 2.0);
static const CtlLaneInfo TEMPO_LANE = { "Tempo", TEMPO_VMAX, -1, theme::CTL_TEMPO };
// The Velocity lane: not controller data but the velocity of every note of the channel (one bar per note, like the strip under the roll).
constexpr int LANE_VEL = CTL_COUNT + 1;
static const CtlLaneInfo VEL_LANE = { "Velocity", 127, -1, theme::CTL_VELOCITY };
static const CtlLaneInfo& lane_info(int l) { return l == LANE_TEMPO ? TEMPO_LANE : l == LANE_VEL ? VEL_LANE : CTL_LANES[l]; }
// the lane as the selected channel has it: a 14 bit custom lane goes up to 16383
static CtlLaneInfo lane_info_s(const Synth& s, int l) { CtlLaneInfo i = lane_info(l);  if (l >= CTL_CUSTOM0 && l < CTL_CUSTOM0 + NUM_CUSTOM && s.ch[s.channel].custom_wide[l - CTL_CUSTOM0]) i.vmax = CUSTOM_WIDE_MAX;  return i; }
static ImU32 lane_col(const CtlLaneInfo& i) { return theme::col((theme::Id)i.color_id); }
static int tempo_to_val(double bpm) { return std::clamp((int)std::lround((bpm - BPM_MIN) * 2.0), 0, TEMPO_VMAX); }
static std::vector<CtlEvent> tempo_to_lane(const std::vector<TempoPoint>& pts) {
    std::vector<CtlEvent> l;
    l.reserve(pts.size());
    for (const TempoPoint& p : pts) l.push_back(CtlEvent{ p.tick, tempo_to_val(p.bpm) });
    return l;
}
// A lane back to a tempo map: a point at tick 0 always exists (the start tempo of `old` when the lane has none), neighbours with the same
// value merge, and a point that did not change keeps its exact BPM (a tempo imported as 144.7 is not rounded by editing elsewhere).
static std::vector<TempoPoint> lane_to_tempo(const std::vector<CtlEvent>& lane, const std::vector<TempoPoint>& old) {
    std::vector<CtlEvent> l = lane;
    if (l.empty() || l.front().tick > 0) l.insert(l.begin(), CtlEvent{ 0, old.empty() ? tempo_to_val(120.0) : tempo_to_val(old[0].bpm) });
    std::vector<TempoPoint> out;
    int prev = -1;
    for (const CtlEvent& e : l) {
        if (!out.empty() && e.value == prev) continue;
        double bpm = BPM_MIN + e.value * 0.5;
        for (const TempoPoint& o : old) if (o.tick == e.tick && tempo_to_val(o.bpm) == e.value) { bpm = o.bpm; break; }
        out.push_back(TempoPoint{ std::max<int64_t>(0, e.tick), bpm });
        prev = e.value;
    }
    out[0].tick = 0;
    return out;
}

// A lane value in the units the player knows: bend in semitones of the channel's range, the rest in percent.
// A channel volume (0..1, the knob position; the sound follows its square) as dB: 0 = full, "-inf" = silent.
void vol_db_text(float vol01, char* b, size_t n, int decimals) {
    if (vol01 <= 0.0005f) { std::snprintf(b, n, "-inf"); return; }
    float db = 40.0f * std::log10(vol01);
    if (std::fabs(db) < (decimals ? 0.05f : 0.5f)) db = 0.0f;                  // no "-0"
    std::snprintf(b, n, "%.*f", decimals, db);
}

static int lane_tg(const Synth& s, int lane) { return lane >= CTL_CUSTOM0 && lane < CTL_CUSTOM0 + NUM_CUSTOM ? (s.ch[s.channel].custom_target[lane - CTL_CUSTOM0] | (s.ch[s.channel].custom_wide[lane - CTL_CUSTOM0] ? 0x100 : 0)) : 0; }   // (+ 0x100 when the lane is 14 bit)
static CtlLaneInfo lane_info_s(const Synth& s, int l);   // the target of a custom lane
static void ctl_format(int type, int v, int bend_range, char* b, size_t n, bool axis = false, int tg = 0) {   // axis: shorter, for the scale on the left; tg: the target of a custom lane
    const bool wide = (tg & 0x100) != 0;  tg &= 0xFF;
    if (wide && type >= CTL_CUSTOM0 && type < CTL_CUSTOM0 + NUM_CUSTOM) {                // a 14 bit lane: the same units with the finer steps
        const float v7 = custom_norm(v, true);
        if (tg == CT_NONE) { std::snprintf(b, n, "%d", v);  return; }
        if (custom_is_send(tg) || custom_is_lvl(tg) || custom_is_glob(tg)) { std::snprintf(b, n, axis ? "%.0f" : "%.2f%%", v7 * 100.0f / 127.0f);  return; }
        if (tg == CT_GAIN) { std::snprintf(b, n, axis ? "%+.0f" : "%+.2f dB", custom_gain_db(v7));  return; }
        if (tg == CT_TUNE) { std::snprintf(b, n, axis ? "%+.0f" : "%+.1f ct", custom_tune_centsf(v7));  return; }
        const float x = (tg == CT_SFSEND ? snd_from_value(SND_BRIGHT, v7) : snd_from_value(tg - CT_SND0, v7)) * 100.0f;
        std::snprintf(b, n, axis ? "%+.0f" : "%+.1f%%", x);  return;
    }
    if (type >= CTL_CUSTOM0 && type < CTL_CUSTOM0 + NUM_CUSTOM && (custom_is_lvl(tg) || custom_is_glob(tg))) { std::snprintf(b, n, axis ? "%d" : "%d%%", (int)std::lround(std::clamp(v, 0, 127) * 100.0f / 127.0f));  return; }   // a send level: 0 .. 100%
    if (type >= CTL_CUSTOM0 && type < CTL_CUSTOM0 + NUM_CUSTOM && tg >= CT_SND0) {      // a custom lane that moves a knob: shown like that knob
        if (tg == CT_GAIN) { const float db = custom_gain_db(v);  std::snprintf(b, n, axis ? "%+.0f" : "%+.1f dB", db);  return; }
        if (tg == CT_TUNE) { const int ct = custom_tune_cents(v);  if (ct == 0) std::snprintf(b, n, "0"); else std::snprintf(b, n, axis ? "%+d" : "%+d ct", ct);  return; }
        const int pc = (int)std::lround((tg == CT_SFSEND ? snd_from_value(SND_BRIGHT, v) : snd_from_value(tg - CT_SND0, v)) * 100.0f);   // -100% .. +100%
        if (pc == 0) std::snprintf(b, n, "0"); else std::snprintf(b, n, "%+d%%", pc);
        return;
    }
    switch (type) {
        case CTL_BEND: {
            const float f = v >= BEND_CENTER ? (float)(v - BEND_CENTER) / (float)(BEND_MAX - BEND_CENTER) : (float)(v - BEND_CENTER) / (float)BEND_CENTER;
            if (axis) { const float st = f * (float)bend_range; if (std::fabs(st) < 0.005f) std::snprintf(b, n, "0"); else std::snprintf(b, n, "%+g st", std::round(st * 100.0f) / 100.0f); }
            else std::snprintf(b, n, "%+.2f st", f * (float)bend_range);
            break;
        }
        case CTL_SUSTAIN: case CTL_LEGATO: std::snprintf(b, n, "%s", v >= 64 ? "On" : "Off"); break;
        case LANE_VEL: std::snprintf(b, n, "%d", v); break;
        case LANE_TEMPO:
            if (axis) std::snprintf(b, n, "%.0f", BPM_MIN + v * 0.5);
            else      std::snprintf(b, n, "%.1f BPM", BPM_MIN + v * 0.5);
            break;
        case CTL_PAN:
            if (v == 64) std::snprintf(b, n, "C");
            else std::snprintf(b, n, "%c%d", v < 64 ? 'L' : 'R', v < 64 ? (64 - v) * 100 / 64 : (v - 64) * 100 / 63);
            break;
        case CTL_VOLUME: vol_db_text((float)std::clamp(v, 0, 127) / 127.0f, b, n, axis ? 0 : 1); break;      // dB, like the knob and the master
        case CTL_PORTA:  std::snprintf(b, n, "%s", v >= 64 ? "On" : "Off"); break;
        case CTL_PORTATIME: { const float sec = porta_seconds(v);  if (sec < 1.0f) std::snprintf(b, n, "%.0f ms", sec * 1000.0f); else std::snprintf(b, n, "%.1f s", sec); break; }
        case CTL_BRIGHT: case CTL_RESONANCE: case CTL_RELEASE: case CTL_ATTACK: {        // -100% .. +100% around the middle (64)
            const int p = (int)std::lround(snd_from_value(type - CTL_BRIGHT, v) * 100.0f);
            if (p == 0) std::snprintf(b, n, "0"); else std::snprintf(b, n, "%+d%%", p);
            break;
        }
        default: std::snprintf(b, n, "%d%%", (int)std::lround(v * 100.0f / 127.0f)); break;
    }
}

// What a lane holds before its first event: the channel's own setting.
static int ctl_initial(const Synth& s, int c, int type) {
    const Synth::ChannelCfg& k = s.ch[c];
    switch (type) {
        case CTL_BEND:    return BEND_CENTER;
        case LANE_TEMPO:  return tempo_to_val(g_tempo[0].bpm);
        case LANE_VEL:    return 0;
        case CTL_MOD:     return (int)std::lround(k.mod * 127.0f);
        case CTL_SUSTAIN: return k.sustain ? 127 : 0;
        case CTL_VOLUME:  return vol_to_value(k.volume);
        case CTL_BRIGHT: case CTL_RESONANCE: case CTL_RELEASE: case CTL_ATTACK: return snd_to_value(type - CTL_BRIGHT, k.snd[type - CTL_BRIGHT]);
        case CTL_PRESSURE: return 0;
        case CTL_EXPRESSION: return vol_to_value(k.expression);
        case CTL_BREATH:     return vol_to_value(k.breath);
        case CTL_PORTA:      return k.porta ? 127 : 0;
        case CTL_PORTATIME:  return k.portatime;
        case CTL_LEGATO:     return k.portalegato ? 127 : 0;
        case CTL_CUSTOM0: case CTL_CUSTOM1: case CTL_CUSTOM2: case CTL_CUSTOM3: case CTL_CUSTOM4: case CTL_CUSTOM5: case CTL_CUSTOM6: case CTL_CUSTOM7: {
            const bool wide = k.custom_wide[type - CTL_CUSTOM0];
            const auto W = [&](int v7) { return wide ? custom_to_wide(v7) : v7; };   // (a 14 bit lane's scale)
            const int tg = k.custom_target[type - CTL_CUSTOM0];
            if (tg >= CT_SND0 && tg < CT_SFSEND) return W(snd_to_value(tg - CT_SND0, k.snd[tg - CT_SND0]));     // a knob as the channel has it
            if (tg == CT_SFSEND) return W(snd_to_value(SND_BRIGHT, k.sfsend));
            if (tg == CT_GAIN)   return W(custom_gain_value(k.gain_db));
            if (tg == CT_TUNE)   return W(custom_tune_value(k.tune));
            if (custom_is_lvl(tg)) return W((int)std::lround(std::clamp(g_ch_send[c][tg - CT_LVL1].load(), 0.0f, 1.0f) * 127.0f));   // the send knob as it is
            if (custom_is_glob(tg)) return W(127);                                                            // a Return / Pads / Master lane starts at 100% (the knob as it is)
            return W(custom_initial(tg)); }
        default:          return pan_to_value(k.pan);
    }
}

// The fixed column on the left of the strip: one row per lane (Velocity, Bend, Mod, Sustain, Volume, Pan), the lane on show lit, a dot on the
// controller lanes that have data on this channel. A click on a name picks the lane (it shows from the next frame).
void strip_labels(ImDrawList* dl, ImVec2 view_min, ImVec2 view_max, float x_l, bool in_label, const Track& t) {
    const float row_h = (view_max.y - view_min.y - 4.0f) / (float)STRIP_ROWS;
    const ImVec2 mp = ImGui::GetMousePos();
    const int row = in_label ? (int)std::floor((mp.y - view_min.y - 2.0f) / row_h) : -1;
    if (row >= 0 && row < STRIP_ROWS) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ui_hint("Strip under the roll: click a name to pick the lane (Velocity, a controller lane: the same data as the Control tab, or Audio: the waveforms of the recorded takes)");
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            const int pick = strip_row_lane(row);
            if (pick == STRIP_MORE) ImGui::OpenPopup("##stripmore");
            else g_strip_lane = pick;
        }
    }
    if (ImGui::BeginPopup("##stripmore")) {                                       // the controller lanes that have no row of their own
        for (int l = CTL_STRIP_N; l < CTL_COUNT; ++l) {
            const bool has = !t.ctl[l].empty();
            char nm[40];  std::snprintf(nm, sizeof nm, "%s%s", lane_info(l).name, has ? "  \xe2\x80\xa2" : "");
            ImGui::PushStyleColor(ImGuiCol_Text, lane_col(lane_info(l)));
            if (ImGui::Selectable(nm, g_strip_lane == l)) g_strip_lane = l;
            ImGui::PopStyleColor();
        }
        ImGui::EndPopup();
    }
    dl->PushClipRect(view_min, ImVec2(x_l, view_max.y), true);
    dl->AddRectFilled(view_min, ImVec2(x_l, view_max.y), TC(RULER_BG));
    for (int r = 0; r < STRIP_ROWS; ++r) {
        const int ln = strip_row_lane(r);
        const bool more = ln == STRIP_MORE;
        const bool far_lane = g_strip_lane >= CTL_STRIP_N && g_strip_lane < CTL_COUNT;      // a lane picked from the More list: shown on that row
        const int  shown = more && far_lane ? g_strip_lane : ln;
        const char* name = more && !far_lane ? "More..." : shown == STRIP_VEL ? "Velocity" : shown == STRIP_AUDIO ? "Audio" : lane_info(shown).name;
        const ImU32 col  = more && !far_lane ? TC(CTL_NAME_DIM) : shown == STRIP_VEL ? TC(CTL_VEL_NAME) : shown == STRIP_AUDIO ? TC(REC_ON) : lane_col(lane_info(shown));
        const float y0 = view_min.y + 2.0f + r * row_h;
        const bool on = more ? far_lane : ln == g_strip_lane, hot = r == row;
        if (on) dl->AddRectFilled(ImVec2(view_min.x + 1.0f, y0), ImVec2(x_l - 1.0f, y0 + row_h), (col & 0x00FFFFFF) | (50u << 24));
        else if (hot) dl->AddRectFilled(ImVec2(view_min.x + 1.0f, y0), ImVec2(x_l - 1.0f, y0 + row_h), TCA(LANE_GUIDE, 18));
        dl->AddText(ImVec2(view_min.x + 5.0f, y0 + (row_h - ImGui::GetTextLineHeight()) * 0.5f), on ? col : TC(CTL_NAME_DIM), name);
        if (more && !far_lane) {                                                       // a dot when any of the lanes in the list has data
            bool any = false;
            for (int l = CTL_STRIP_N; l < CTL_COUNT; ++l) any = any || !t.ctl[l].empty();
            if (any) dl->AddCircleFilled(ImVec2(x_l - 6.0f, y0 + row_h * 0.5f), 2.0f, col);
        } else if (shown == STRIP_AUDIO ? (!arec::g_chan[0].takes.empty() || !arec::g_chan[1].takes.empty())
            : shown != STRIP_VEL && (shown == CTL_COUNT ? g_tempo.size() > 1 : !t.ctl[shown].empty()))
            dl->AddCircleFilled(ImVec2(x_l - 6.0f, y0 + row_h * 0.5f), 2.0f, col);
    }
    dl->PopClipRect();
}

// ---------------------------------------------------------------- control lanes of the strip (under the piano roll)
// A mini Control tab under the roll, in the strip next to Velocity: one lane of the selected channel (the same data as the Control tab), pencil only.
// The lane names in the left column pick the lane. Left-drag draws (it replaces what the mouse passes over; on Sustain it draws an On bar),
// right-drag erases. It scrolls and zooms with the roll, and its edits go to the Control tab's undo (Ctrl+Z while the mouse is over the strip).
// canvas_w, vbar and key_w are the roll's, as for the velocity lane; cstep is the grid the drawn points sit on.
void draw_control_strip(Synth& s, Track& t, bool can_edit, float key_w, float tick_px, float canvas_w, float vbar, int cstep) {
    const int   lane = g_strip_lane;                        // the lane on show (a controller lane here); a click on a name changes it for the next frame
    static int  drag = 0;                                   // 0 = none, 1 = draw, 2 = erase
    static int  drag_lane = 0, drag_ch = 0;                 // ... on this lane of this channel
    static std::vector<CtlEvent> orig;                      // the lane when the drag began (each frame is built from it)
    static std::map<int64_t, int> drawn;                    // draw: what the mouse has written so far
    static int64_t anchor = 0, last_t = 0, sweep_lo = 0, sweep_hi = 0;
    static int  last_v = 0;
    static bool pushed = false;                             // this drag has already saved its undo step
    const ImGuiIO& io = ImGui::GetIO();
    if (!can_edit || !(ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Right)) ||
        drag_lane != lane || drag_ch != s.channel) drag = 0;

    ImGui::SetNextWindowScroll(ImVec2(g_roll_scroll_x, -1.0f));            // the same scroll as the roll, this very frame
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool ok = ImGui::BeginChild("##ctlstrip", ImVec2(0, VEL_LANE_H), ImGuiChildFlags_Borders,
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleVar();
    if (!ok) { ImGui::EndChild();  g_strip_hover = false;  g_strip_drag = false;  return; }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float  lane_h = ImGui::GetContentRegionAvail().y;
    ImGui::InvisibleButton("##ctlstripcanvas", ImVec2(canvas_w + vbar, lane_h));
    const bool hovered = ImGui::IsItemHovered();

    const ImVec2 view_min(origin.x + ImGui::GetScrollX(), origin.y);
    const ImVec2 view_max(view_min.x + ImGui::GetWindowWidth(), view_min.y + lane_h);
    const float x_tick0 = origin.x + key_w;
    const float x_l = view_min.x + key_w;
    const float yt = view_min.y + 6.0f, yb = view_max.y - 5.0f;           // top (max) and bottom (0) of the graph
    const ImVec2 mp = ImGui::GetMousePos();
    const int64_t m_tick = (int64_t)std::floor((mp.x - x_tick0) / tick_px);
    const bool in_plot  = hovered && mp.x > x_l;
    const bool in_label = hovered && mp.x <= x_l;
    const bool is_tempo = lane == CTL_COUNT;                              // the tempo map, shown as a lane (same as the Control tab's Tempo lane)
    const CtlLaneInfo info = lane_info_s(s, lane);
    static std::vector<CtlEvent> tempo_L;
    if (is_tempo) tempo_L = tempo_to_lane(g_tempo);
    std::vector<CtlEvent>& lane_data = is_tempo ? tempo_L : t.ctl[lane];
    auto val_y = [&](int v) { return yb - (yb - yt) * (float)v / (float)info.vmax; };
    int m_val = std::clamp((int)std::lround((yb - mp.y) / (yb - yt) * (float)info.vmax), 0, info.vmax);   // what drawing here would write
    if (info.center >= 0 && !io.KeyAlt && std::abs(m_val - info.center) <= info.vmax / 50) m_val = info.center;
    if (in_plot) ui_hint(onoff_lane(lane)
        ? "Control strip, On/Off lane: drag to draw an On bar | right-drag removes it | click a lane name on the left to switch"
        : "Control strip: drag to draw | right-drag erases | Alt = no snap to centre | click a lane name on the left to switch | Ctrl+Z undoes it while the mouse is here");

    // ---- editing ----
    auto commit = [&](std::vector<CtlEvent>&& nl) {                       // store a new lane; the first real change saves the undo step
        std::vector<CtlEvent>& L = lane_data;
        if (nl.size() == L.size() && std::equal(nl.begin(), nl.end(), L.begin(), [](const CtlEvent& a, const CtlEvent& b) { return a.tick == b.tick && a.value == b.value; })) return;
        if (!pushed) { if (is_tempo) s.push_tempo_undo(); else s.push_ctl_undo(s.channel);  pushed = true; }
        L = std::move(nl);
        if (is_tempo) { s.tempo_apply(lane_to_tempo(L, g_tempo));  L = tempo_to_lane(g_tempo); }   // the lane is the tempo map: write it back
    };
    const int64_t tol = (int64_t)std::ceil(6.0f / tick_px);               // erasing reaches a few pixels either side of the mouse
    if (can_edit) {
        if (in_plot && drag == 0) {
            const bool lc = ImGui::IsMouseClicked(ImGuiMouseButton_Left), rc = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
            if (lc || rc) {
                drag_lane = lane;  drag_ch = s.channel;  pushed = false;  orig = lane_data;
                const int64_t tk = std::max<int64_t>(0, snap_round(m_tick, cstep));
                if (rc) { drag = 2;  anchor = last_t = std::max<int64_t>(0, m_tick);  sweep_lo = sweep_hi = anchor; }
                else if (onoff_lane(lane)) { drag = 1;  anchor = last_t = tk; }
                else { drag = 1;  anchor = last_t = tk;  drawn.clear();  drawn[tk] = m_val;  last_v = m_val;  sweep_lo = sweep_hi = tk; }
            }
        }
        if (drag == 1) {
            const int64_t tk = std::max<int64_t>(0, snap_round(m_tick, cstep));
            if (onoff_lane(lane)) {
                std::vector<CtlEvent> nl = orig;
                const int64_t a = std::min(anchor, tk), b = std::max(anchor, tk);
                ctl_set_state(nl, a, b > a ? b : a + cstep, 127, 0);
                commit(std::move(nl));
            } else {
                if (tk != last_t) {                                        // fill the ticks the mouse skipped, on a straight line
                    const int dir = tk > last_t ? 1 : -1;
                    const int64_t n = std::llabs(tk - last_t) / cstep;
                    for (int64_t i = 1; i <= n; ++i)
                        drawn[last_t + dir * i * cstep] = (int)std::lround(last_v + (double)(m_val - last_v) * (double)i / (double)n);
                    last_t = tk;
                }
                drawn[tk] = m_val;
                last_v = m_val;
                sweep_lo = std::min(sweep_lo, drawn.begin()->first);
                sweep_hi = std::max(sweep_hi, drawn.rbegin()->first);
                commit(ctl_replace_range(orig, sweep_lo, sweep_hi, drawn));
            }
        } else if (drag == 2) {
            const int64_t mt = std::max<int64_t>(0, m_tick);
            sweep_lo = std::min(sweep_lo, mt);  sweep_hi = std::max(sweep_hi, mt);
            std::vector<CtlEvent> nl = orig;
            if (onoff_lane(lane)) ctl_set_state(nl, sweep_lo, sweep_hi > sweep_lo ? sweep_hi : sweep_lo + cstep, 0, 0);
            else ctl_erase_range(nl, sweep_lo - tol, sweep_hi + tol);
            commit(std::move(nl));
        }
    } else drag = 0;
    g_strip_hover = hovered;
    g_strip_drag  = drag != 0;

    // ---- draw: background, grid ----
    const std::vector<CtlEvent>& L = lane_data;
    dl->PushClipRect(view_min, view_max, true);
    dl->AddRectFilled(view_min, view_max, TC(ROLL_LANE_BG));
    const int64_t t_first = std::max<int64_t>(0, (int64_t)std::floor((x_l - x_tick0) / tick_px));
    const int64_t t_last  = (int64_t)std::ceil((view_max.x - x_tick0) / tick_px);
    draw_beat_lines(dl, t_first, t_last, tick_px, x_tick0, view_min.y, view_max.y);
    for (int q = 0; q <= 4; ++q) {
        const float y = std::floor(val_y(info.vmax * q / 4));
        dl->AddLine(ImVec2(x_l, y), ImVec2(view_max.x, y), TCA(LANE_GUIDE, q == 0 || q == 4 ? 34 : 18));
    }
    if (info.center >= 0) { const float y = std::floor(val_y(info.center)); dl->AddLine(ImVec2(x_l, y), ImVec2(view_max.x, y), TC(CTL_CENTER)); }

    // ---- draw: the lane ----
    dl->PushClipRect(ImVec2(x_l, view_min.y), view_max, true);
    const ImU32 col = lane_col(info);
    const ImU32 col_fill = (col & 0x00FFFFFF) | (60u << 24);
    const ImU32 col_dim  = (col & 0x00FFFFFF) | (110u << 24);
    const int   init = ctl_initial(s, s.channel, lane);
    size_t i = (size_t)(std::upper_bound(L.begin(), L.end(), t_first, [](int64_t tk, const CtlEvent& e) { return tk < e.tick; }) - L.begin());   // first event after the left edge
    const int at_left = ctl_value_at(L, t_first, init);
    if (onoff_lane(lane)) {
        bool on = at_left >= 64;
        float x_on = x_l;
        for (; i < L.size(); ++i) {
            const float x = x_tick0 + L[i].tick * tick_px;
            if (x > view_max.x) break;
            const bool v = L[i].value >= 64;
            if (!on && v) { x_on = x;  on = true; }
            else if (on && !v) {
                dl->AddRectFilled(ImVec2(x_on, yt), ImVec2(x, yb), col_fill);
                dl->AddRect(ImVec2(x_on, yt), ImVec2(x, yb), col);
                on = false;
            }
        }
        if (on) { dl->AddRectFilled(ImVec2(x_on, yt), ImVec2(view_max.x, yb), col_fill);  dl->AddRect(ImVec2(x_on, yt), ImVec2(view_max.x + 4.0f, yb), col); }
    } else {
        const float base = val_y(info.center >= 0 ? info.center : 0);
        float px = x_l, py = val_y(at_left);
        bool open = L.empty() || L.front().tick > t_first;                 // before the first point the channel's own setting holds
        auto seg = [&](float x1) {                                         // a horizontal piece from px to x1 at py, with its fill
            const float a = std::max(px, x_l), b = std::min(x1, view_max.x);
            if (b > a) {
                dl->AddRectFilled(ImVec2(a, std::min(py, base)), ImVec2(b, std::max(py, base)), col_fill);
                dl->AddLine(ImVec2(a, py), ImVec2(b, py), open ? col_dim : col, 2.0f);
            }
        };
        for (size_t k = i; k < L.size(); ++k) {
            const float x = x_tick0 + L[k].tick * tick_px, y = val_y(L[k].value);
            if (x > view_max.x + 40.0f) break;
            seg(x);
            dl->AddLine(ImVec2(x, py), ImVec2(x, y), col, 2.0f);
            px = x;  py = y;  open = false;
        }
        seg(view_max.x);
        for (size_t k = i; k < L.size(); ++k) {                            // the points
            const float x = x_tick0 + L[k].tick * tick_px;
            if (x > view_max.x + 6.0f) break;
            dl->AddCircleFilled(ImVec2(x, val_y(L[k].value)), 2.5f, col);
        }
        if (can_edit && in_plot && drag == 0) {                            // a ghost of what a click would write
            const float gx = x_tick0 + std::max<int64_t>(0, snap_round(m_tick, cstep)) * tick_px;
            dl->AddCircle(ImVec2(gx, val_y(m_val)), 4.0f, TCA(NOTE_SEL_OUTLINE, 150), 0, 1.5f);
        }
    }
    dl->PopClipRect();
    dl->PopClipRect();

    strip_labels(dl, view_min, view_max, x_l, in_label, t);                // the lane names on the left

    if (can_edit && in_plot && drag == 0) {                                // tooltip: where, and what is there
        char vb[24], bb[64];
        const int shown = onoff_lane(lane) ? ctl_value_at(L, m_tick, init) : m_val;
        ctl_format(lane, shown, s.cur().bend_range, vb, sizeof vb, false, lane_tg(s, lane));
        const int64_t tk = std::max<int64_t>(0, m_tick);
        std::snprintf(bb, sizeof bb, "%s  bar %s", vb, ts_pos_name(tk).c_str());
        ImGui::SetTooltip("%s", bb);
    } else if (drag == 1 && !onoff_lane(lane)) {
        char vb[24];
        ctl_format(lane, m_val, s.cur().bend_range, vb, sizeof vb, false, lane_tg(s, lane));
        ImGui::SetTooltip("%s", vb);
    }
    ImGui::EndChild();
}

// The Control tab: one lane of the selected channel as a graph. It shares zoom, scroll and playhead with the piano roll,
// and has its own undo (Ctrl+Z here undoes controller edits only; in the piano roll it undoes notes only).
// Containers that never scroll sideways (the tab bodies, the main area, the master box ...). ImGui scrolls any hovered window that is even a pixel
// wider than itself when Shift+wheel is used, which slid the whole interface (the custom title bar's buttons reach the window edge). Setting the
// scroll before the window begins keeps it at 0 in the same frame; the roll and the Control canvas have their own horizontal scrolling.
bool begin_fixed_child(const char* id, const ImVec2& size, ImGuiChildFlags cflags, ImGuiWindowFlags wflags) {
    ImGui::SetNextWindowScroll(ImVec2(0.0f, -1.0f));
    return ImGui::BeginChild(id, size, cflags, wflags);
}

static void draw_tempo_panel(Synth& s, float h);                // the list of tempo points, under the Tempo lane

void draw_control_tab(Synth& s) {
    static const char* SNAP_NAMES[] = { "1/4", "1/8", "1/16", "1/32", "Off" };
    static const int   SNAP_TICKS[] = { PPQ, PPQ / 2, PPQ / 4, PPQ / 8, 1 };
    static int   lane = CTL_BEND;                          // the lane on show
    static int   drag = 0;                                 // 0 = none, 1 = draw, 2 = erase, 3 = move a point
    static int   drag_lane = 0, drag_ch = 0;               // ... on this lane of this channel
    static std::vector<CtlEvent> orig;                     // the lane when the drag began (each frame is built from it)
    static std::map<int64_t, int> drawn;                   // draw: what the mouse has written so far
    static int64_t anchor = 0, last_t = 0, sweep_lo = 0, sweep_hi = 0;   // draw / erase: where it began, the last tick, the range touched
    static int   last_v = 0;
    static size_t move_i = 0;                              // move: the point being dragged
    static bool  pushed = false;                           // this drag has already saved its undo step
    static bool  seek_drag = false;
    static int   pending = 0;                              // 1 = undo, 2 = redo (from the buttons)
    static int   tool = SHAPE_PENCIL;                      // the drawing tool (CtlShape)
    static int   rate_idx = 2;                             // wave tools: how long one cycle lasts (RATE_TICKS)
    static float depth = 0.5f;                             // wave tools: how far they swing, as a fraction of half the lane
    static int64_t shape_a = 0;                            // shape drag: where it began ...
    static int   shape_v0 = 0;                             // ... and the value under the mouse there
    static unsigned shape_seed = 1;                        // random tool: changes with every drag
    // Velocity lane (drag == 5): the note whose bar the mouse went down on / painting over empty space / stamping a shape
    static int   vgrab = -1, vgrab_v0 = 0;
    static bool  vpaint = false, vshape = false;
    static float vlast_x = 0.0f;
    static std::vector<int> vidx, vorig;                   // grab: the notes that move together and their velocities at the start
    static std::vector<int> vall;                          // shape: every note's velocity when the drag began

    static const char* TOOL_NAMES[SHAPE_COUNT] = { "Pencil", "Line", "Sine", "Triangle", "Saw", "Ramp", "Square", "Random" };
    static const char* TOOL_HELP[SHAPE_COUNT] = {
        "Pencil: draw freehand. A click adds a point; drag a point to move it.",
        "Line: drag from the first value to the last, straight (fades, sweeps). Drag right-to-left works too.",
        "Sine: drag along the time axis. It swings around the height you pressed at (Rate = one cycle, Depth = how far).\nA click without dragging stamps one cycle.",
        "Triangle: like Sine, with straight slopes.",
        "Saw: rises over each cycle, then drops back to the bottom.",
        "Ramp: falls over each cycle, then jumps back to the top.",
        "Square: jumps between the top and the bottom (on a Sustain lane: pedal up and down, pumping).",
        "Random: a new random value every quarter of a cycle. Every drag makes a new pattern.",
    };
    static const char* RATE_NAMES[] = { "1/16", "1/8", "1/4", "1/2", "1 bar", "2 bars", "4 bars", "Fit" };
    const int64_t RATE_TICKS[] = { PPQ / 4, PPQ / 2, PPQ, PPQ * 2, (int64_t)ts_bar_ticks(), (int64_t)ts_bar_ticks() * 2, (int64_t)ts_bar_ticks() * 4, 0 };

    const ImGuiIO& io = ImGui::GetIO();
    const bool running  = g_transport_running.load();
    const bool can_edit = !running && !s.recording;

    // ---- shortcuts (before a reference into a track is taken: undo can change the selected channel) ----
    if (can_edit && drag == 0 && !io.WantTextInput) {
        int cmd = pending;
        if (io.KeyCtrl) {
            if (ImGui::IsKeyPressed(ImGuiKey_Z)) cmd = io.KeyShift ? 2 : 1;
            if (ImGui::IsKeyPressed(ImGuiKey_Y)) cmd = 2;
        }
        if (lane == LANE_TEMPO)    { if (cmd == 1) s.tempo_undo(); else if (cmd == 2) s.tempo_redo(); }
        else if (lane == LANE_VEL) { if (cmd == 1) s.undo();       else if (cmd == 2) s.redo(); }       // velocities are notes: the notes' own undo
        else                       { if (cmd == 1) s.ctl_undo();   else if (cmd == 2) s.ctl_redo(); }
    }
    pending = 0;
    if (drag != 0 && (!can_edit || drag_lane != lane || drag_ch != s.channel)) drag = 0;

    Track& t = s.tracks[s.channel];
    static std::vector<CtlEvent> tempo_L;                  // the tempo map as a lane (rebuilt every frame: the map is the truth)
    static std::vector<CtlEvent> no_L;                     // the Velocity lane has no controller points
    const bool is_tempo = (lane == LANE_TEMPO);
    const bool is_vel   = (lane == LANE_VEL);
    if (is_tempo) tempo_L = tempo_to_lane(g_tempo);
    no_L.clear();
    std::vector<CtlEvent>& L = is_tempo ? tempo_L : is_vel ? no_L : t.ctl[lane];
    const CtlLaneInfo info = lane_info_s(s, lane);
    int& snap_idx = g_prefs.snap_idx;
    float& ppb = g_prefs.zoom;
    const int cstep = ctl_draw_step(SNAP_TICKS[snap_idx], ppb / PPQ);       // drawn points sit on this grid (1/32 at the finest; Snap Off: a point per pixel)

    // ---- toolbar ----
    auto tip = [](const char* text) { if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", text); };
    const TbWrap tb;                                       // the toolbar wraps (see TbWrap)
    static const int ORDER[] = { LANE_VEL, CTL_BEND, CTL_MOD, CTL_SUSTAIN, CTL_VOLUME, CTL_EXPRESSION, CTL_BREATH, CTL_PAN, CTL_PORTA, CTL_PORTATIME, CTL_LEGATO, CTL_CUSTOM0, CTL_CUSTOM1, CTL_CUSTOM2, CTL_CUSTOM3, CTL_CUSTOM4, CTL_CUSTOM5, CTL_CUSTOM6, CTL_CUSTOM7, CTL_BRIGHT, CTL_RESONANCE, CTL_RELEASE, CTL_ATTACK, CTL_PRESSURE, LANE_TEMPO };
    for (int k = 0; k < (int)(sizeof ORDER / sizeof ORDER[0]); ++k) {            // Velocity first, then the controller lanes (Expression next to Volume) and Tempo
        const int i = ORDER[k];
        if (k) tb.next(TbWrap::btn(lane_info(i).name));
        const bool on = (i == lane);
        if (TextButton(lane_info(i).name, on)) lane = i;
        if (i == LANE_VEL) tip("The velocity of every note of this channel: one bar per note, as high as it is loud.\nThe same data as the notes in the piano roll (and its strip), so Undo here is the notes' undo.");
        if (i == CTL_EXPRESSION) tip("Expression (MIDI CC 11): a second volume that multiplies the channel volume. Before its first point the Expression knob of the Mixer strip rules.\nRecorded when you turn the knob during a recording, saved in the project and written to .mid and .wav.");
        if (i == CTL_BREATH) tip("Breath (MIDI CC 2): a breath controller or wind sensor. It multiplies the channel volume: 127 = open (the default), lower = softer, 0 = silent. Before its first point it is open.\nRecorded when a MIDI controller sends CC 2 during a recording, saved in the project and written to .mid and .wav.");
        if (i == CTL_PORTA) tip("Portamento (MIDI CC 65): while it is on, a new note does not jump: its pitch slides from the last note of the channel (a trombone, a synth lead, a bass slide). The slide time is the Glide time lane (CC 5).\nWorks with the WASTE and TinySoundFont soundfont engines and the Sampler. Before its first point it is off.");
        if (i == CTL_PORTATIME) tip("Glide time (MIDI CC 5): how long the slide takes when Portamento is on, from 10 ms to 3 s (the same time for a small or a big step).");
        if (i == LANE_TEMPO) tip("The tempo of the whole song (the same for every channel), as a graph. Editable while stopped.\nExact numbers: the Tempo points list under the graph.");
        // a dot in the lane's colour when this channel has data in it (Tempo: when the song has tempo changes)
        if (i == LANE_VEL ? false : i == LANE_TEMPO ? g_tempo.size() > 1 : !t.ctl[i].empty()) {
            const ImVec2 a = ImGui::GetItemRectMax();
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(a.x - 3.0f, ImGui::GetItemRectMin().y + 6.0f), 2.5f, lane_col(lane_info(i)));
        }
    }
    // (the tools start a row of their own below the lane names, however wide the window is: Undo ... Zoom ... points)
    ImGui::BeginDisabled(!can_edit || (is_tempo ? s.tempo_undo_stack.empty() : is_vel ? s.undo_stack.empty() : s.ctl_undo_stack.empty()));
    if (IconButton("undo", IC_UNDO, "Undo")) pending = 1;
    ImGui::EndDisabled();
    tip(is_tempo ? "Undo (Ctrl+Z). Tempo edits only (this lane, the Tempo points list and the BPM box)."
                 : is_vel ? "Undo (Ctrl+Z). The notes' undo (the same as in the piano roll): it also undoes note edits made there."
                          : "Undo (Ctrl+Z). Controller edits only: notes have their own undo in the piano roll.");
    tb.next(icon_btn_w(IC_REDO, "Redo"));
    ImGui::BeginDisabled(!can_edit || (is_tempo ? s.tempo_redo_stack.empty() : is_vel ? s.redo_stack.empty() : s.ctl_redo_stack.empty()));
    if (IconButton("redo", IC_REDO, "Redo")) pending = 2;
    ImGui::EndDisabled();
    tip("Redo (Ctrl+Y or Ctrl+Shift+Z)");
    tb.next(icon_btn_w(IC_CLEAR, "Clear lane"));
    ImGui::BeginDisabled(!can_edit || is_vel || L.empty() || (is_tempo && L.size() <= 1));
    if (IconButton("clearlane", IC_CLEAR, "Clear lane")) {
        if (is_tempo) { s.push_tempo_undo();  s.tempo_apply(std::vector<TempoPoint>{ g_tempo[0] }); }   // every tempo change goes, the start tempo stays
        else          { s.push_ctl_undo(s.channel);  L.clear(); }
        drag = 0;
    }
    ImGui::EndDisabled();
    tip(is_tempo ? "Clear lane: remove every tempo change (the starting tempo stays). Undo brings them back."
                 : is_vel ? "Clear lane: not for velocity, every note needs one. Draw or stamp a level over the notes instead."
                          : "Clear lane: remove every point of this lane on this channel (Undo brings them back).");
    tb.sep(label_icon_w(IC_SNAP, "Snap:") + ImGui::GetStyle().ItemSpacing.x + 70.0f);
    LabelIcon(IC_SNAP, "Snap:", "Snap: the grid that drawn points snap to (shared with the piano roll).");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    ImGui::Combo("##ctlsnap", &snap_idx, SNAP_NAMES, IM_ARRAYSIZE(SNAP_NAMES));
    tip("Grid for the points you draw (shared with the piano roll; 1/32 is the finest, Off = one point per pixel, so zooming in draws finer). On the Velocity lane it sets how finely a shape steps.");
    tb.next(label_icon_w(IC_ZOOM, "Zoom:") + ImGui::GetStyle().ItemSpacing.x + 120.0f);
    LabelIcon(IC_ZOOM, "Zoom:", "Zoom: pixels per beat (shared with the piano roll).");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::SliderFloat("##ctlzoom", &ppb, 20.0f, 300.0f, "%.0f px/beat");
    {
        char note[40];
        if (!can_edit) std::snprintf(note, sizeof note, "%s", s.recording ? "locked while recording" : "locked while playing");
        else if (is_vel) std::snprintf(note, sizeof note, "%zu notes", t.notes.size());
        else           std::snprintf(note, sizeof note, "%zu points", L.size());
        tb.next(TbWrap::txt(note));
        ImGui::TextDisabled("%s", note);
    }
    if (lane >= CTL_CUSTOM0 && lane < CTL_CUSTOM0 + NUM_CUSTOM) {      // a custom lane: its CC number and what it moves (settings of the channel)
        const int ci = lane - CTL_CUSTOM0;
        const Synth::ChannelCfg& k = s.ch[s.channel];
        int cc = k.custom_cc[ci], tg = k.custom_target[ci];
        tb.next(ImGui::CalcTextSize("CC:").x + ImGui::GetStyle().ItemSpacing.x + 64.0f);
        ImGui::TextUnformatted("CC:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(64.0f);
        ImGui::BeginDisabled(!can_edit);
        bool chg = false;
        if (ImGui::InputInt("##custcc", &cc, 0, 0)) {                   // -1 / empty = free; reserved numbers are refused by the synth
            cc = std::clamp(cc, -1, 127);
            bool bad = cc >= 0 && custom_cc_reserved(cc);
            for (int i = 0; i < NUM_CUSTOM; ++i) if (i != ci && cc >= 0 && k.custom_cc[i] == cc) bad = true;
            if (cc >= 0 && k.custom_wide[ci] && !L.empty() && !custom_wide_ok(cc)) bad = true;      // (a 14 bit lane with data keeps a CC that has an LSB)
            if (bad) cc = k.custom_cc[ci];                              // refused: it stays as it was
            chg = cc != k.custom_cc[ci];
        }
        tip("The MIDI CC number of this lane (0..127, -1 = free). A MIDI controller sending it moves the lane live (and records), and an imported or exported MIDI file uses it.\nNumbers the synth already uses (0, 1, 7, 10, 11, 64...) are refused.");
        tb.next(ImGui::CalcTextSize("Target:").x + ImGui::GetStyle().ItemSpacing.x + 130.0f);
        ImGui::TextUnformatted("Target:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(130.0f);
        if (ImGui::BeginCombo("##custtg", custom_target_name(tg))) {
            for (int i = 0; i < CT_COUNT; ++i)
                if (ImGui::Selectable(custom_target_name(i), i == tg)) { tg = i; chg = true; }
            ImGui::EndCombo();
        }
        tip("What the lane moves. Aux n send: how much of the channel's send to aux n goes through (127 = the send knob as set, 0 = none; it can only turn the send down).\nAux n level: the send to aux n as a level (0..100%), whatever the send knob says, so it can also bring an effect in from nothing.\nAux n return: the return of aux bus n, 0..100% of its MIX knob (a fade out of the effect's sound). Pads level: the Pads strip level, 0..100%. Master level: the master volume, 0..100%. These three move the whole mix, not the channel (use one lane for each of them).\nBright (filter), Resonance, Release, Attack: the Sound sliders of the channel (64 = the middle), so any CC number can move them.\nSF send: the soundfont's own reverb / chorus trim (-100..+100%). Gain: the GAIN knob (-12..+24 dB). Tune: the TUNE knob (-100..+100 cents, 64 = in tune).\nWhen the song stops or jumps, the knob is as the channel has it again.\nNothing: the lane only keeps the data.");
        ImGui::EndDisabled();
        if (chg) s.set_custom_assign(s.channel, ci, cc, tg);
        {   // 14 bit: the lane takes the MSB (its CC, 0..31) and the LSB (CC + 32) of a controller: 16384 steps
            const bool wide = k.custom_wide[ci];
            const bool can = custom_wide_ok(k.custom_cc[ci]);
            const bool empty = L.empty();
            tb.next(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize("14 bit").x + ImGui::GetStyle().ItemSpacing.x);
            ImGui::BeginDisabled(!can_edit || (!wide && !can) || !empty);
            bool w = wide;
            if (ImGui::Checkbox("14 bit", &w)) s.set_custom_wide(s.channel, ci, w);
            ImGui::EndDisabled();
            tip(!can && !wide ? "14 bit needs a CC number from 0 to 31 that the synth does not use itself (the finer half comes on CC + 32)."
              : !empty ? "A 14 bit lane has values from 0 to 16383 instead of 0 to 127, so this can only change while the lane is empty (clear it first)."
              : "14 bit: the lane takes the CC (the coarse half, MSB) and the CC + 32 (the fine half, LSB) a controller sends, for 16384 steps instead of 128: no stepping in slow sweeps of a gain, a tune or a send.\nThe MIDI file export writes the pair too. Needs a CC number 0..31.");
        }
    }

    // second row: the drawing tools
    static const Icon TOOL_ICONS[SHAPE_COUNT] = { IC_PENCIL, IC_LINE, IC_SINE, IC_TRIANGLE, IC_SAW, IC_RAMP, IC_SQUARE, IC_RANDOM };
    for (int i = 0; i < SHAPE_COUNT; ++i) {
        if (i) tb.next(icon_btn_w(TOOL_ICONS[i], TOOL_NAMES[i]));
        const bool on = (i == tool);
        char tid[16];  std::snprintf(tid, sizeof tid, "tool%d", i);
        if (IconButton(tid, TOOL_ICONS[i], TOOL_NAMES[i], on)) tool = i;
        tip(TOOL_HELP[i]);
    }
    const bool wave = tool >= SHAPE_SINE;
    tb.sep(TbWrap::txt("Rate:") + ImGui::GetStyle().ItemSpacing.x + 70.0f);
    ImGui::BeginDisabled(!wave);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Rate:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    ImGui::Combo("##ctlrate", &rate_idx, RATE_NAMES, IM_ARRAYSIZE(RATE_NAMES));
    ImGui::EndDisabled();
    tip("How long one cycle lasts (1/4 = one beat). Fit: one cycle over the whole drag.");
    tb.next(TbWrap::txt("Depth:") + ImGui::GetStyle().ItemSpacing.x + 90.0f);
    ImGui::BeginDisabled(!wave || onoff_lane(lane));
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Depth:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    float depth_pct = depth * 100.0f;
    if (ImGui::SliderFloat("##ctldepth", &depth_pct, 1.0f, 100.0f, "%.0f%%")) depth = depth_pct / 100.0f;
    ImGui::EndDisabled();
    tip("How far the wave swings around the height you press at (100% = half the lane each way).");
    tb.next(icon_btn_w(IC_HELP, "(?)"));
    IconButton("##tbhelp", IC_HELP, "(?)");
    if (ImGui::IsItemHovered())
        WrappedTooltip("%s lane %s. Zoom and scroll are shared with the piano roll.\n"
                          "Left-drag on empty space: draw with the chosen tool (replaces what it covers)\n"
                          "Pencil: a click adds one point; drag a point to move it\n"
                          "Shapes: press where the wave should be centred, drag right for its length\n"
                          "Right-click or right-drag: erase points\n"
                          "Sustain is drawn as bars: drag to add a bar, right-drag to cut one\n"
                          "Bend and Pan snap to the centre (hold Alt for free values)\n"
                          "Click or drag on the ruler: set the start position\n"
                          "Right-drag on the ruler: mark the loop region; right-click on the ruler clears it\n"
                          "Velocity lane: one bar per note. Drag a bar to set it (selected notes move together), Pencil: drag over empty space\n"
                          "to set the notes you pass; a shape stamps its curve over the notes it covers. Ctrl+Z is the notes' undo\n"
                          "Wheel: scroll sideways. Ctrl+wheel: zoom\n"
                          "Ctrl+Z / Ctrl+Y: undo / redo controller edits\n"
                          "Recording writes into these lanes when you stop (pad, pedal, volume and pan knobs).\n"
                          "Tempo: one lane for the whole song, 10-400 BPM in half steps; the point at the start can only move up and down.",
                          is_tempo ? "Whole song," : (ch_text(s, s.channel) + ",").c_str(), info.name);

    // ---- canvas ----
    const int64_t cur_tick = frames_to_ticks(g_song_pos.load());
    const int64_t total_ticks = canvas_ticks(t, running, cur_tick, ppb / PPQ);
    const float key_w = roll_key_w();
    roll_view_bar(s, ppb, total_ticks, cur_tick, key_w);
    const float tick_px = ppb / PPQ;
    const float canvas_w = key_w + total_ticks * tick_px;

    static bool tp_open = true;                            // Tempo lane: the list of tempo points under the graph
    float tp_h = 0.0f, bottom_h = 0.0f;
    if (is_tempo) {
        tp_h = ImGui::GetFrameHeightWithSpacing() * 7.0f;
        bottom_h = ImGui::GetFrameHeightWithSpacing() + (tp_open ? tp_h + ImGui::GetStyle().ItemSpacing.y : 0.0f);
    }
    if (g_view_req_x >= 0.0f) { ImGui::SetNextWindowScroll(ImVec2(g_view_req_x, -1.0f));  g_view_req_x = -1.0f; }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool child_ok = ImGui::BeginChild("##ctl", ImVec2(0, -bottom_h), ImGuiChildFlags_Borders,
                                            ImGuiWindowFlags_NoScrollWithMouse);                // no horizontal scroll bar: the view bar scrolls
    ImGui::PopStyleVar();
    if (!child_ok) { ImGui::EndChild(); return; }
    g_roll_view_w = ImGui::GetContentRegionAvail().x - key_w;
    if (ImGui::IsWindowAppearing()) { ImGui::SetScrollX(g_roll_scroll_x);  g_follow_expect = -1.0f; }

    const float canvas_h = std::max(120.0f, ImGui::GetWindowHeight() - 2.0f);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##ctlcanvas", ImVec2(canvas_w, canvas_h), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();

    const ImVec2 view_min(origin.x + ImGui::GetScrollX(), origin.y);
    const ImVec2 view_max(view_min.x + ImGui::GetWindowWidth(), origin.y + canvas_h);
    const float x_tick0 = origin.x + key_w;
    const float x_l = view_min.x + key_w;
    const float x_r = std::min(view_max.x, origin.x + canvas_w);
    const float gy0 = origin.y + ROLL_RULER_H + 8.0f, gy1 = origin.y + canvas_h - 8.0f;       // graph top (max) and bottom (0)
    auto y_of = [&](int v) { return gy1 - (float)v / (float)info.vmax * (gy1 - gy0); };
    auto v_of = [&](float y) { return std::clamp((int)std::lround((gy1 - y) / (gy1 - gy0) * (float)info.vmax), 0, info.vmax); };

    const ImVec2 mp = ImGui::GetMousePos();
    const int64_t m_tick = (int64_t)std::floor((mp.x - x_tick0) / tick_px);
    const bool in_area  = hovered && mp.x > x_l && mp.y > origin.y + ROLL_RULER_H;
    const bool in_mrow  = in_marker_row(mp, origin.y, x_l, hovered);
    const bool in_ruler = hovered && mp.x > x_l && mp.y >= origin.y && mp.y < origin.y + ROLL_RULER_H && !in_mrow;
    if (in_ruler) ui_hint("Ruler: click or drag = start position (jumps while playing) | double-click = time signature from that bar | right-drag = loop region, right-click clears it | Ctrl+wheel zooms");
    else if (in_area && is_vel) ui_hint("Velocity: drag a bar to set that note (selected notes move together) | Pencil: drag over empty space to set the notes you pass | a shape stamps its curve over the notes it covers");
    else if (in_area) ui_hint(onoff_lane(lane) ? "On/Off lane: drag to draw an On bar | right-drag removes it | Ctrl+wheel zooms"
                                                  : "Drag to draw (or stamp the shape) | drag a point to move it | right-drag erases | Alt = no snap to centre | Ctrl+wheel zooms");
    int m_val = v_of(mp.y);                                                // what drawing here would write
    if (info.center >= 0 && !io.KeyAlt && std::abs(m_val - info.center) <= info.vmax / 50) m_val = info.center;

    if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f)
        ppb = std::clamp(ppb * (io.MouseWheel > 0 ? 1.15f : 1.0f / 1.15f), 20.0f, 300.0f);
    else if (hovered && io.MouseWheel != 0.0f) {
        follow_user_scrolled();
        ImGui::SetScrollX(std::max(0.0f, ImGui::GetScrollX() - io.MouseWheel * 3.0f * ppb));
    }

    // a point under the mouse (value lanes only)
    int hit = -1;
    if (in_area && !onoff_lane(lane) && drag == 0 && tool == SHAPE_PENCIL) {
        float best = 1.0e9f;
        for (int i = 0; i < (int)L.size(); ++i) {
            const float ex = x_tick0 + L[i].tick * tick_px, ey = y_of(L[i].value);
            if (ex < mp.x - 8.0f) continue;
            if (ex > mp.x + 8.0f) break;
            const float d = std::fabs(ex - mp.x) + std::fabs(ey - mp.y);
            if (std::fabs(ey - mp.y) <= 8.0f && d < best) { best = d; hit = i; }
        }
    }

    // ---- autoscroll while dragging near the left / right edge ----
    if ((drag != 0 || seek_drag) && (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f) || ImGui::IsMouseDragging(ImGuiMouseButton_Right, 3.0f))) {
        const float zone = 28.0f, max_speed = 900.0f;
        float tx = 0.0f;
        if (mp.x < x_l + zone) tx = -std::min(1.0f, (x_l + zone - mp.x) / zone);
        else if (mp.x > view_max.x - zone) tx = std::min(1.0f, (mp.x - (view_max.x - zone)) / zone);
        if (tx != 0.0f) { follow_user_scrolled();  ImGui::SetScrollX(std::max(0.0f, ImGui::GetScrollX() + tx * max_speed * io.DeltaTime)); }
    }

    // ---- seeking on the ruler ----
    if (hovered && mp.x > x_l && mp.y >= origin.y && mp.y < origin.y + ROLL_RULER_H && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) ruler_hover_tip(m_tick, ruler_step(SNAP_TICKS[snap_idx]));
    if (in_ruler) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (in_ruler && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !s.recording) seek_drag = true;
    if (seek_drag) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !s.recording) {
            const int64_t tk = snap_round(m_tick, ruler_step(SNAP_TICKS[snap_idx]));
            if (tk != s.play_from || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { s.seek(tk);  g_follow_paused = false; }
        } else seek_drag = false;
    }
    if (in_ruler && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !s.recording && !g_transport_running.load()) g_ts_edit_bar = g_tsmap.pos(g_tsmap.bar_start(std::max<int64_t>(0, m_tick))).bar;   // double-click: time signature from this bar
    loop_ruler_mouse(s, in_ruler, m_tick);
    marker_ruler_ui(s, in_mrow, mp, x_tick0, tick_px, m_tick);

    // ---- editing ----
    auto commit = [&](std::vector<CtlEvent>&& nl) {                        // store a new lane; the first real change saves the undo step
        if (nl.size() == L.size() && std::equal(nl.begin(), nl.end(), L.begin(), [](const CtlEvent& a, const CtlEvent& b) { return a.tick == b.tick && a.value == b.value; })) return;
        if (!pushed) { if (is_tempo) s.push_tempo_undo(); else s.push_ctl_undo(s.channel);  pushed = true; }
        L = std::move(nl);
        if (is_tempo) {                                                    // the lane is the tempo map: write it back
            s.tempo_apply(lane_to_tempo(L, g_tempo));
            L = tempo_to_lane(g_tempo);
        }
    };
    const int64_t tol = (int64_t)std::ceil(6.0f / tick_px);                // erasing reaches a few pixels either side of the mouse
    int vhit = -1;                                                         // Velocity lane: the bar under the mouse (nearest start within a few pixels)
    static int64_t v_sa = 0, v_sb = 0;                                     // Velocity lane: the range a shape drag covers (drawn as a band)
    if (is_vel) {
        if (drag != 5 || !can_edit || !ImGui::IsMouseDown(ImGuiMouseButton_Left) || vgrab >= (int)t.notes.size() || (vshape && vall.size() != t.notes.size())) {
            vgrab = -1;  vpaint = false;  vshape = false;
            if (drag == 5) drag = 0;
        }
        if (can_edit && in_area && drag == 0 && tool == SHAPE_PENCIL) {
            float best = 1.0e9f;
            for (int i = 0; i < (int)t.notes.size(); ++i) {
                const NoteEvent& n = t.notes[i];
                const float dx = std::fabs(std::floor(x_tick0 + n.start * tick_px) + 0.5f - mp.x);
                if (dx > 4.5f) continue;
                const float score = dx * 100.0f + std::fabs(y_of(n.velocity) - mp.y) * 0.1f;
                if (score <= best) { best = score;  vhit = i; }
            }
        }
        if (can_edit && in_area && (vhit >= 0 || vgrab >= 0)) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if (can_edit && in_area && drag == 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            drag = 5;  drag_lane = lane;  drag_ch = s.channel;  pushed = false;
            if (tool != SHAPE_PENCIL) {
                vshape = true;  shape_a = std::max<int64_t>(0, snap_round(m_tick, cstep));  shape_v0 = std::max(1, m_val);
                shape_seed = (unsigned)(ImGui::GetTime() * 1000.0) | 1u;
                vall.clear();
                for (const NoteEvent& n : t.notes) vall.push_back(n.velocity);
                v_sa = v_sb = shape_a;
            } else if (vhit >= 0) {
                vgrab = vhit;  vgrab_v0 = t.notes[vhit].velocity;
                vidx.clear();  vorig.clear();
                if (t.notes[vhit].selected) {
                    for (int i = 0; i < (int)t.notes.size(); ++i) if (t.notes[i].selected) { vidx.push_back(i);  vorig.push_back(t.notes[i].velocity); }
                } else { vidx.push_back(vhit);  vorig.push_back(t.notes[vhit].velocity); }
            } else { vpaint = true;  vlast_x = mp.x; }
        }
        if (vgrab >= 0) {
            const int v = std::max(1, v_of(mp.y)), delta = v - vgrab_v0;
            bool changed = false;
            for (size_t k = 0; k < vidx.size(); ++k)
                if (std::clamp(vorig[k] + delta, 1, 127) != t.notes[vidx[k]].velocity) { changed = true;  break; }
            if (changed) {
                if (!pushed) { s.push_undo(s.channel);  pushed = true; }
                for (size_t k = 0; k < vidx.size(); ++k) t.notes[vidx[k]].velocity = std::clamp(vorig[k] + delta, 1, 127);
            }
            ImGui::SetTooltip("%d", t.notes[vgrab].velocity);
        } else if (vpaint) {
            const int v = std::max(1, v_of(mp.y));
            const float a = std::min(vlast_x, mp.x) - 2.0f, b = std::max(vlast_x, mp.x) + 2.0f;
            for (NoteEvent& n : t.notes) {
                const float x = std::floor(x_tick0 + n.start * tick_px) + 0.5f;
                if (x < a || x > b || n.velocity == v) continue;
                if (!pushed) { s.push_undo(s.channel);  pushed = true; }
                n.velocity = v;
            }
            vlast_x = mp.x;
            ImGui::SetTooltip("%d", v);
        } else if (vshape) {
            const int64_t tk = std::max<int64_t>(0, snap_round(m_tick, cstep));
            ShapeParams sp;
            sp.shape = tool;  sp.vmax = 127;  sp.depth = depth;  sp.step = cstep;  sp.seed = shape_seed;
            sp.cycle = RATE_TICKS[rate_idx];
            const int64_t lo = std::min(shape_a, tk), hi = std::max(shape_a, tk);
            sp.a = lo;  sp.b = hi;
            if (tool == SHAPE_LINE) {
                sp.v0 = tk >= shape_a ? shape_v0 : std::max(1, m_val);
                sp.v1 = tk >= shape_a ? std::max(1, m_val) : shape_v0;
            } else {
                sp.v0 = shape_v0;
                if (hi - lo < cstep) sp.b = sp.a + (sp.cycle > 0 ? sp.cycle : PPQ);      // a click stamps one cycle
            }
            v_sa = sp.a;  v_sb = sp.b;
            const std::map<int64_t, int> pts = ctl_shape_points(sp);
            std::vector<int> nv = vall;                                    // every note back to what it was, then the shape over the notes it covers
            if (!pts.empty() && vall.size() == t.notes.size()) {
                for (size_t i = 0; i < t.notes.size(); ++i) {
                    const int64_t st = t.notes[i].start;
                    if (st < sp.a || st > sp.b || (tool != SHAPE_LINE && st == sp.b)) continue;
                    auto it = pts.upper_bound(st);
                    if (it != pts.begin()) --it;                           // the last point at or before the note (the first one, if none)
                    nv[i] = std::clamp(it->second, 1, 127);
                }
            }
            bool changed = false;
            for (size_t i = 0; i < nv.size() && i < t.notes.size(); ++i) if (t.notes[i].velocity != nv[i]) { changed = true;  break; }
            if (changed) {
                if (!pushed) { s.push_undo(s.channel);  pushed = true; }
                for (size_t i = 0; i < nv.size() && i < t.notes.size(); ++i) t.notes[i].velocity = nv[i];
            }
        }
    } else if (can_edit) {
        if (in_area && drag == 0) {
            if (hit >= 0) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            const bool lc = ImGui::IsMouseClicked(ImGuiMouseButton_Left), rc = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
            if (lc || rc) {
                drag_lane = lane;  drag_ch = s.channel;  pushed = false;  orig = L;
                const int64_t tk = std::max<int64_t>(0, snap_round(m_tick, cstep));
                if (rc) {
                    drag = 2;  anchor = last_t = std::max<int64_t>(0, m_tick);  sweep_lo = sweep_hi = anchor;
                } else if (hit >= 0) {
                    drag = 3;  move_i = (size_t)hit;
                } else if (tool != SHAPE_PENCIL && (!onoff_lane(lane) || tool == SHAPE_SQUARE)) {
                    drag = 4;  shape_a = tk;  shape_v0 = m_val;  shape_seed = (unsigned)(ImGui::GetTime() * 1000.0) | 1u;
                } else if (onoff_lane(lane)) {
                    drag = 1;  anchor = last_t = tk;
                } else {
                    drag = 1;  anchor = last_t = tk;  drawn.clear();  drawn[tk] = m_val;  last_v = m_val;  sweep_lo = sweep_hi = tk;
                }
            }
        }
        if (drag == 1) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) drag = 0;
            else {
                const int64_t tk = std::max<int64_t>(0, snap_round(m_tick, cstep));
                if (onoff_lane(lane)) {
                    std::vector<CtlEvent> nl = orig;
                    const int64_t a = std::min(anchor, tk), b = std::max(anchor, tk);
                    ctl_set_state(nl, a, b > a ? b : a + cstep, 127, 0);
                    commit(std::move(nl));
                } else {
                    if (tk != last_t) {                                    // fill the ticks the mouse skipped, on a straight line
                        const int dir = tk > last_t ? 1 : -1;
                        const int64_t n = std::llabs(tk - last_t) / cstep;
                        for (int64_t i = 1; i <= n; ++i) {
                            const int64_t k = last_t + dir * i * cstep;
                            drawn[k] = (int)std::lround(last_v + (double)(m_val - last_v) * (double)i / (double)n);
                        }
                        last_t = tk;
                    }
                    drawn[tk] = m_val;
                    last_v = m_val;
                    sweep_lo = std::min(sweep_lo, drawn.begin()->first);
                    sweep_hi = std::max(sweep_hi, drawn.rbegin()->first);
                    commit(ctl_replace_range(orig, sweep_lo, sweep_hi, drawn));
                }
            }
        } else if (drag == 2) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Right)) drag = 0;
            else {
                const int64_t mt = std::max<int64_t>(0, m_tick);
                sweep_lo = std::min(sweep_lo, mt);  sweep_hi = std::max(sweep_hi, mt);
                std::vector<CtlEvent> nl = orig;
                if (onoff_lane(lane)) ctl_set_state(nl, sweep_lo, sweep_hi > sweep_lo ? sweep_hi : sweep_lo + cstep, 0, 0);
                else ctl_erase_range(nl, sweep_lo - tol, sweep_hi + tol);
                commit(std::move(nl));
            }
        } else if (drag == 4) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) drag = 0;
            else {
                const int64_t tk = std::max<int64_t>(0, snap_round(m_tick, cstep));
                ShapeParams sp;
                sp.shape = tool;  sp.vmax = info.vmax;  sp.depth = depth;  sp.step = cstep;  sp.seed = shape_seed;
                sp.onoff = (onoff_lane(lane));
                sp.cycle = RATE_TICKS[rate_idx];
                const int64_t lo = std::min(shape_a, tk), hi = std::max(shape_a, tk);
                sp.a = lo;  sp.b = hi;
                if (tool == SHAPE_LINE) {                                  // ends are where the mouse went down and where it is now
                    sp.v0 = tk >= shape_a ? shape_v0 : m_val;
                    sp.v1 = tk >= shape_a ? m_val : shape_v0;
                } else {
                    sp.v0 = shape_v0;
                    if (hi - lo < cstep) sp.b = sp.a + (sp.cycle > 0 ? sp.cycle : PPQ);      // a click stamps one cycle
                    sp.close = ctl_value_before(orig, sp.a, ctl_initial(s, s.channel, lane)); // back to what it was before
                }
                if (tool == SHAPE_LINE && sp.b <= sp.a) sp.b = sp.a;       // a click makes nothing
                const std::map<int64_t, int> pts = ctl_shape_points(sp);
                if (!pts.empty()) commit(ctl_replace_range(orig, sp.a, sp.b, pts));
            }
        } else if (drag == 3) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) drag = 0;
            else {
                std::vector<CtlEvent> nl = orig;
                ctl_move(nl, move_i, is_tempo && move_i == 0 ? 0 : snap_round(m_tick, cstep), m_val);   // the start tempo stays at tick 0
                commit(std::move(nl));
            }
        }
    } else drag = 0;

    // ---- draw: background, guides, grid ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(x_l, origin.y + ROLL_RULER_H), ImVec2(x_r, origin.y + canvas_h), TC(ROLL_ROW_BLACK));
    for (int q = 0; q <= 4; ++q) {
        const int v = is_vel ? (q == 4 ? 127 : q * 32) : info.vmax * q / 4;
        const float y = std::floor(y_of(v));
        dl->AddLine(ImVec2(x_l, y), ImVec2(x_r, y), TC(LANE_GRID_BEAT));
    }
    if (info.center >= 0) {
        const float y = std::floor(y_of(info.center));
        dl->AddLine(ImVec2(x_l, y), ImVec2(x_r, y), TC(CTL_CENTER));
    }
    int grid = std::max(SNAP_TICKS[snap_idx], 1);
    const int64_t t_first = std::max<int64_t>(0, (int64_t)std::floor((x_l - x_tick0) / tick_px));
    const int64_t t_last  = std::min<int64_t>(total_ticks, (int64_t)std::ceil((x_r - x_tick0) / tick_px));
    draw_grid_lines(dl, t_first, t_last, grid, tick_px, x_tick0, origin.y + ROLL_RULER_H, origin.y + canvas_h);

    // ---- draw: the lane ----
    dl->PushClipRect(ImVec2(x_l, origin.y + ROLL_RULER_H), ImVec2(x_r, origin.y + canvas_h), true);
    const ImU32 col = lane_col(info);
    const ImU32 col_fill = (col & 0x00FFFFFF) | (60u << 24);
    const ImU32 col_dim  = (col & 0x00FFFFFF) | (110u << 24);
    // first event that matters: the last one before the view (it sets the level the view starts at)
    size_t i0 = std::lower_bound(L.begin(), L.end(), t_first, [](const CtlEvent& e, int64_t tk) { return e.tick < tk; }) - L.begin();
    if (i0 > 0) --i0;
    if (is_vel) {
        const int chn = s.channel;                        // the channel's colour, like the piano roll
        if (drag == 5 && vshape && v_sb > v_sa)                            // the range a shape is stamping over
            dl->AddRectFilled(ImVec2(x_tick0 + v_sa * tick_px, gy0), ImVec2(x_tick0 + v_sb * tick_px, gy1), TC(CTL_SHADE));
        for (int pass = 0; pass < 2; ++pass)                               // selected bars on top
            for (int i = 0; i < (int)t.notes.size(); ++i) {
                const NoteEvent& n = t.notes[i];
                if (n.selected != (pass == 1)) continue;
                const float x = std::floor(x_tick0 + n.start * tick_px);
                if (x < x_l - 4.0f || x > x_r + 4.0f) continue;
                const float y = std::floor(y_of(n.velocity));
                const bool active = i == vhit || (vgrab >= 0 && std::find(vidx.begin(), vidx.end(), i) != vidx.end());
                ImU32 c = theme::chan(chn, 1.0f, 0.55f + 0.45f * n.velocity / 127.0f);
                if (n.selected) c = n.pasted ? TC(NOTE_PASTE_FILL) : theme::chan(chn, 0.5f, 1.0f);
                if (active) c = TC(NOTE_SEL_OUTLINE);
                dl->AddRectFilled(ImVec2(x - 1.0f, y), ImVec2(x + 2.0f, gy1), c & 0xDDFFFFFF);          // stem
                dl->AddRectFilled(ImVec2(x - 3.0f, y - 1.0f), ImVec2(x + 4.0f, y + 3.0f), c);           // head
            }
        if (t.notes.empty())
            dl->AddText(ImVec2(x_l + 8.0f, gy0 + 4.0f), TC(CTL_HINT), "No notes on this channel yet: add some in the piano roll or the rack");
    } else if (onoff_lane(lane)) {
        bool on = i0 < L.size() && L[i0].tick < t_first ? L[i0].value >= 64 : false;
        float x_on = x_l;
        for (size_t i = (i0 < L.size() && L[i0].tick < t_first) ? i0 + 1 : i0; i <= L.size(); ++i) {
            const bool end = (i == L.size());
            const float x = end ? x_r : x_tick0 + L[i].tick * tick_px;
            if (!end && x > x_r) { if (on) dl->AddRectFilled(ImVec2(x_on, gy0), ImVec2(x_r, gy1), col_fill); on = false; break; }
            const bool v = end ? on : L[i].value >= 64;
            if (!on && v) { x_on = x; on = true; }
            else if (on && !v) {
                dl->AddRectFilled(ImVec2(x_on, gy0), ImVec2(x, gy1), col_fill);
                dl->AddRect(ImVec2(x_on, gy0), ImVec2(x, gy1), col);
                on = false;
            }
            if (end && on) { dl->AddRectFilled(ImVec2(x_on, gy0), ImVec2(x_r, gy1), col_fill); dl->AddRect(ImVec2(x_on, gy0), ImVec2(x_r + 4.0f, gy1), col); }
        }
        if (L.empty() && lane == CTL_SUSTAIN && s.ch[s.channel].sustain)
            dl->AddText(ImVec2(x_l + 8.0f, gy0 + 4.0f), TCA(CTL_SUSTAIN, 200), "Sustain button is latched on: the pedal is down for the whole song");
        if (L.empty() && lane == CTL_LEGATO && s.ch[s.channel].portalegato)
            dl->AddText(ImVec2(x_l + 8.0f, gy0 + 4.0f), TCA(CTL_LEGATO, 200), "Porta button is on Legato: legato for the whole song");
    } else {
        const float base = info.center >= 0 ? y_of(info.center) : gy1;
        const int init = ctl_initial(s, s.channel, lane);
        float px = x_tick0, py = y_of(init);                               // where the path is now
        bool open = (L.empty() || L.front().tick > 0);
        if (i0 < L.size() && L[i0].tick < t_first) { px = x_l; py = y_of(L[i0].value); open = false; ++i0; }
        auto seg = [&](float x1, float y_level, bool dim) {                // horizontal piece from px to x1 at py, with its fill
            const float a = std::max(px, x_l), b = std::min(x1, x_r);
            if (b > a) {
                dl->AddRectFilled(ImVec2(a, std::min(py, base)), ImVec2(b, std::max(py, base)), col_fill);
                dl->AddLine(ImVec2(a, py), ImVec2(b, py), dim ? col_dim : col, 2.0f);
            }
            (void)y_level;
        };
        for (size_t i = i0; i < L.size(); ++i) {
            const float x = x_tick0 + L[i].tick * tick_px, y = y_of(L[i].value);
            if (x > x_r + 40.0f) { seg(x_r, py, open); px = x_r; i = L.size(); break; }
            seg(x, py, open);
            if (x >= x_l && x <= x_r) dl->AddLine(ImVec2(x, py), ImVec2(x, y), col, 2.0f);
            px = x;  py = y;  open = false;
        }
        seg(x_r, py, open);
        for (size_t i = i0; i < L.size(); ++i) {                           // the points
            const float x = x_tick0 + L[i].tick * tick_px;
            if (x < x_l - 6.0f) continue;
            if (x > x_r + 6.0f) break;
            const bool hot = ((int)i == hit) || (drag == 3 && i == move_i);
            dl->AddCircleFilled(ImVec2(x, y_of(L[i].value)), hot ? 5.5f : 3.5f, hot ? TC(NOTE_SEL_OUTLINE) : col);
            dl->AddCircle(ImVec2(x, y_of(L[i].value)), hot ? 5.5f : 3.5f, TC(CTL_POINT_RING));
        }
    }
    // a ghost of what a click would write
    if (can_edit && in_area && drag == 0 && hit < 0 && !onoff_lane(lane) && !is_vel && tool == SHAPE_PENCIL) {
        const float gx = x_tick0 + std::max<int64_t>(0, snap_round(m_tick, cstep)) * tick_px;
        dl->AddCircle(ImVec2(gx, y_of(m_val)), 4.5f, TCA(NOTE_SEL_OUTLINE, 150), 0, 1.5f);
    }
    dl->PopClipRect();

    if (can_edit && in_area && drag == 0) {                                // tooltip: where, and what is there
        char vb[24], bb[64];
        const int shown = is_vel ? (vhit >= 0 ? t.notes[vhit].velocity : std::max(1, m_val))
                        : hit >= 0 ? L[hit].value : onoff_lane(lane) ? ctl_value_at(L, m_tick, ctl_initial(s, s.channel, lane)) : m_val;
        ctl_format(lane, shown, s.cur().bend_range, vb, sizeof vb, false, lane_tg(s, lane));
        const int64_t tk = std::max<int64_t>(0, is_vel ? (vhit >= 0 ? t.notes[vhit].start : m_tick) : hit >= 0 ? L[hit].tick : m_tick);
        std::snprintf(bb, sizeof bb, "%s  bar %s", vb, ts_pos_name(tk).c_str());
        ImGui::SetTooltip("%s", bb);
    }

    draw_marker_lines(dl, s, x_tick0, tick_px, x_l, x_r, origin.y + ROLL_RULER_H, origin.y + canvas_h);
    draw_loop_band(dl, s, false, x_tick0, tick_px, x_l, x_r, origin.y + ROLL_RULER_H, origin.y + canvas_h);

    // ---- start position and playhead ----
    if (s.play_from > 0) {
        const float x = x_tick0 + s.play_from * tick_px;
        dl->AddLine(ImVec2(x, origin.y + ROLL_RULER_H), ImVec2(x, origin.y + canvas_h), TCA(RULER_START, 200), 1.0f);
    }
    if (running) {
        const float x = playhead_x(x_tick0, x_l, tick_px, cur_tick, ImGui::GetScrollX(), view_lane_w(key_w), key_w);
        dl->AddLine(ImVec2(x, view_min.y), ImVec2(x, view_max.y), TC(PLAYHEAD), 2.0f);
        follow_scroll(tick_px, key_w, cur_tick);
    }

    // ---- ruler ----
    dl->PushClipRect(ImVec2(x_l, view_min.y), ImVec2(view_max.x, view_min.y + ROLL_RULER_H), true);
    dl->AddRectFilled(ImVec2(x_l, view_min.y), ImVec2(view_max.x, view_min.y + ROLL_RULER_H), TC(RULER_BG));
    draw_loop_band(dl, s, true, x_tick0, tick_px, x_l, x_r, view_min.y, view_min.y + ROLL_RULER_H);
    draw_marker_flags(dl, s, x_tick0, tick_px, x_l, x_r, view_min.y);
    draw_bar_numbers(dl, t_first, t_last, tick_px, x_tick0, view_min.y);
    for (const TempoPoint& tp : g_tempo) {
        const float x = std::floor(x_tick0 + tp.tick * tick_px);
        if (x < x_l - 60.0f || x > x_r) continue;
        char b[16];  std::snprintf(b, sizeof b, "%.4g", tp.bpm);
        dl->AddLine(ImVec2(x, view_min.y), ImVec2(x, view_min.y + ROLL_RULER_H), TC(RULER_TEMPO), 2.0f);
        dl->AddText(ImVec2(x + tempo_label_dx(tp.tick), view_min.y + 2.0f), TC(RULER_TEMPO), b);
    }
    {
        const float x = x_tick0 + s.play_from * tick_px, y = view_min.y + ROLL_RULER_H;
        dl->AddTriangleFilled(ImVec2(x - 5.0f, y - 10.0f), ImVec2(x + 5.0f, y - 10.0f), ImVec2(x, y - 1.0f), TC(RULER_START));
    }
    dl->PopClipRect();

    // ---- fixed label column on the left: the lane's scale ----
    dl->PushClipRect(view_min, ImVec2(x_l, view_max.y), true);
    dl->AddRectFilled(view_min, ImVec2(x_l, view_max.y), TC(RULER_BG));
    {
        const int bend_range = s.cur().bend_range;
        auto label = [&](int v, float y) {
            char b[24];  ctl_format(lane, v, bend_range, b, sizeof b, true, lane_tg(s, lane));
            const float w = ImGui::CalcTextSize(b).x;
            dl->AddText(ImVec2(x_l - 6.0f - w, std::clamp(y - ImGui::GetTextLineHeight() * 0.5f, gy0 - 6.0f, gy1 - ImGui::GetTextLineHeight() + 6.0f)), TC(CTL_SCALE_TEXT), b);
        };
        if (onoff_lane(lane)) { label(127, gy0 + 8.0f); label(0, gy1 - 8.0f); }
        else {
            label(info.vmax, y_of(info.vmax));
            const int mid = info.center >= 0 ? info.center : is_vel ? 64 : info.vmax / 2;
            label(mid, y_of(mid));
            label(0, y_of(0));
        }
        dl->AddText(ImVec2(view_min.x + 4.0f, view_min.y + 3.0f), col, info.name);
    }
    dl->PopClipRect();
    dl->AddRectFilled(view_min, ImVec2(x_l, view_min.y + ROLL_RULER_H), TC(RULER_BG));
    dl->AddText(ImVec2(view_min.x + 4.0f, view_min.y + 3.0f), col, info.name);

    g_roll_scroll_x = ImGui::GetScrollX();
    ImGui::EndChild();

    if (is_tempo) {
        if (icon_available(IC_TEMPO_POINTS)) { if (IconButton("tempopts", IC_TEMPO_POINTS, "Tempo points", tp_open)) tp_open = !tp_open; }
        else CheckBox("Tempo points", &tp_open);
        tip("The exact tempo changes of the song as a list: edit the BPM, remove a change, or add one at a bar and beat.");
        if (tp_open) draw_tempo_panel(s, tp_h);
    }
}

// ---------------------------------------------------------------- tempo points (under the Tempo lane of the Control tab)

static void draw_tempo_panel(Synth& s, float h) {
    static int   add_bar  = 2;
    static int   add_beat = 1;
    static float add_bpm  = 120.0f;
    static bool  tempo_pushed = false;                                     // the drag in progress has saved its undo step
    const bool locked = g_transport_running.load();

    if (!begin_fixed_child("##tempopanel", ImVec2(0, h), ImGuiChildFlags_Borders)) { ImGui::EndChild(); return; }
    // Each row takes over at its position and lasts until the next row. Notes are stored in beats, so a change moves everything
    // after it in time, not in beats.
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
            if (ImGui::DragFloat("##bpm", &v, 0.5f, (float)BPM_MIN, (float)BPM_MAX, "%.1f BPM", ImGuiSliderFlags_AlwaysClamp)) {
                if (!tempo_pushed) { s.push_tempo_undo();  tempo_pushed = true; }       // one undo step per drag
                s.set_tempo_at(pts[i].tick, v);
            }
            if (ImGui::IsItemDeactivated()) tempo_pushed = false;
            ImGui::TableNextColumn();
            if (i > 0) {
                if (IconButton("rmtempo", IC_REMOVE, "Remove")) { s.push_tempo_undo();  s.remove_tempo_at(pts[i].tick); }
                if (icon_available(IC_REMOVE) && ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this tempo change.");
            }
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
    add_beat = std::clamp(add_beat, 1, g_tsmap.beats_per_bar_at(g_tsmap.bar_to_tick(add_bar - 1)));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f);
    ImGui::DragFloat("##addbpm", &add_bpm, 0.5f, (float)BPM_MIN, (float)BPM_MAX, "%.1f BPM", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    if (IconButton("addtempo", IC_ADD, "Add")) s.push_tempo_undo(), s.set_tempo_at(g_tsmap.bar_to_tick(add_bar - 1) + (int64_t)(add_beat - 1) * g_tsmap.beat_ticks_at(g_tsmap.bar_to_tick(add_bar - 1)), add_bpm);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bar 1 beat 1 changes the starting tempo. An existing change at that spot is replaced.");
    ImGui::EndDisabled();
    ImGui::EndChild();
}

void settings_note(const char* text) {                                  // grey explanation under a setting
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}
