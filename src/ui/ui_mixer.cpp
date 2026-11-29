#include "mixlink.h"
#include <algorithm>
#include "ui_internal.h"
#include "preset_ui.h"
#include "audiorec.h"

// ---- Mixer tab ----
static const char* const FADER_DB_LABELS[5] = { "0", "-6", "-12", "-20", "-40" };   // for the five ticks of the faders (0, -6, -12, -20, -40 dB)

// A vertical fader with a slot, tick lines and a two-bar level meter on its right. p = top-left, w x h = the whole thing. *v01 is 0 (bottom) .. 1 (top).
// Drag the handle (it keeps the spot you grabbed it at) or click the slot to jump there; wheel = small steps (Shift = finer); double-click = def01.
// ticks are positions (0..1) of the marks. Returns true when *v01 changed. Moves the cursor (it ends up inside the fader).
static bool mixer_fader(const char* id, ImVec2 p, float w, float h, float* v01, float def01, const float* ticks, int nticks, float lv, float rv, const char* const* tick_labels = nullptr) {
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiStorage* st = ImGui::GetStateStorage();
    const float handle_h = 12.0f, half = handle_h * 0.5f;
    const float lab_w = 18.0f;                                                     // the dB numbers of the level bars, right of them
    const float reg_w = std::max(16.0f, w - BARS_W - 8.0f - lab_w);                // the fader part; the meter and its numbers take the rest
    const float top = p.y + half, usable = std::max(1.0f, h - handle_h);
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton(id, ImVec2(reg_w, h));
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);                                  // the wheel moves the fader, it must not scroll the tab
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const ImGuiID uid = ImGui::GetID(id), k_off = uid + 1, k_skip = uid + 2;       // per-fader memory: where on the handle it was grabbed, "ignore the drag until release"

    float v = *v01;
    const float before = v;
    if (ImGui::IsItemActivated()) {
        float off = io.MousePos.y - (top + (1.0f - v) * usable);
        if (std::fabs(off) > half) off = 0.0f;                                     // clicked on the slot: the handle jumps to the mouse
        st->SetFloat(k_off, off);
    }
    if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { v = def01; st->SetInt(k_skip, 1); }
    if (st->GetInt(k_skip, 0) && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) st->SetInt(k_skip, 0);
    if (act && !st->GetInt(k_skip, 0))
        v = std::clamp(1.0f - (io.MousePos.y - st->GetFloat(k_off, 0.0f) - top) / usable, 0.0f, 1.0f);
    if (hov && io.MouseWheel != 0.0f)
        v = std::clamp(v + (io.MouseWheel > 0 ? 1.0f : -1.0f) * (io.KeyShift ? 0.005f : 0.03f), 0.0f, 1.0f);
    *v01 = v;

    const float cx = std::floor(p.x + reg_w * 0.5f);
    dl->AddRectFilled(ImVec2(cx - 2.0f, top), ImVec2(cx + 2.0f, top + usable), TC(MIX_SLOT));
    for (int i = 0; i < nticks; ++i) {
        const float y = std::floor(top + (1.0f - ticks[i]) * usable) + 0.5f;
        if (tick_labels) {                                                         // a small dB number left of the slot, a tick line on the right
            ImFont* fnt = ImGui::GetFont();
            const float fs = std::max(9.0f, ImGui::GetFontSize() * 0.72f);
            const ImVec2 ts = fnt->CalcTextSizeA(fs, FLT_MAX, 0.0f, tick_labels[i]);
            dl->AddText(fnt, fs, ImVec2(std::floor(cx - 6.0f - ts.x), std::floor(y - ts.y * 0.5f)), TC(MIX_TICK_TEXT), tick_labels[i]);
        } else {
            dl->AddLine(ImVec2(p.x + 1.0f, y), ImVec2(cx - 5.0f, y), TC(MIX_TICK));
        }
        dl->AddLine(ImVec2(cx + 5.0f, y), ImVec2(p.x + reg_w - 1.0f, y), TC(MIX_TICK));
    }
    const float hy = std::floor(top + (1.0f - v) * usable);
    const float hw = std::min(reg_w - 2.0f, 26.0f);
    dl->AddRectFilled(ImVec2(cx - hw * 0.5f, hy - half), ImVec2(cx + hw * 0.5f, hy + half),
                      (hov || act) ? TC(MIX_CAP_HOVER) : TC(MIX_CAP));
    dl->AddRectFilled(ImVec2(cx - hw * 0.5f + 3.0f, hy), ImVec2(cx + hw * 0.5f - 3.0f, hy + 1.0f), TC(MIX_CAP_LINE));

    draw_level_bars(ImVec2(p.x + reg_w + 8.0f, p.y), lv, rv, h);
    {   // dB numbers beside the level bars (the bars are a -60..0 dB scale; the marks sit where the colours change: -6 red, -18 yellow)
        static const float  MDB[5] = { 0.0f, -6.0f, -18.0f, -30.0f, -45.0f };
        static const char*  MTX[5] = { "0", "-6", "-18", "-30", "-45" };
        ImFont* fnt = ImGui::GetFont();
        const float fs = std::max(9.0f, ImGui::GetFontSize() * 0.72f), by = p.y + 3.0f, bh = h - 6.0f, lx = p.x + reg_w + 8.0f + BARS_W;
        for (int i = 0; i < 5; ++i) {
            const float y = std::floor(by + bh * (1.0f - (MDB[i] + 60.0f) / 60.0f));
            const ImVec2 ts = fnt->CalcTextSizeA(fs, FLT_MAX, 0.0f, MTX[i]);
            dl->AddLine(ImVec2(lx, y + 0.5f), ImVec2(lx + 2.0f, y + 0.5f), TC(MIX_TICK));
            dl->AddText(fnt, fs, ImVec2(lx + 3.0f, std::floor(y - ts.y * 0.5f)), TC(MIX_TICK_TEXT), MTX[i]);
        }
    }
    return v != before;
}


// ---- fader link groups: the strips with the same group (A..D) keep their distance in dB when one of their faders moves ----
static const char* const LINK_NAMES[MIX_LINK_GROUPS + 1] = { "Link", "A", "B", "C", "D" };
static ImVec4 link_color(int g) {
    static const ImVec4 C[MIX_LINK_GROUPS + 1] = { ImVec4(0, 0, 0, 0), ImVec4(0.36f, 0.66f, 0.95f, 1), ImVec4(0.95f, 0.66f, 0.30f, 1), ImVec4(0.45f, 0.82f, 0.50f, 1), ImVec4(0.85f, 0.50f, 0.85f, 1) };
    return C[std::clamp(g, 0, MIX_LINK_GROUPS)];
}
static float link_get(int slot) {                                          // the strip's fader value (0..1; Rec: 0..2 is shown up to 1)
    if (slot < Synth::NUM_CHANNELS) return g_ch_vol[slot].load();
    if (slot < Synth::NUM_CHANNELS + arec::CHANNELS) return std::min(1.0f, arec::g_chan[slot - Synth::NUM_CHANNELS].level);
    return g_pad_level.load();
}
static void link_set(Synth& s, int slot, float v) {
    if (slot < Synth::NUM_CHANNELS) { s.set_volume(slot, v);  return; }
    if (slot < Synth::NUM_CHANNELS + arec::CHANNELS) {
        const int a = slot - Synth::NUM_CHANNELS;  arec::Chan& ac = arec::g_chan[a];
        ac.level = v;  audio_chan_mix(a, ac.level, ac.balance, ac.mute);  return;
    }
    g_pad_level = v;
}
// Call right after the fader of `slot` moved (it must be the last item): the other strips of its group follow by the same number of dB.
// A drag is measured from where it began, so dragging down to the bottom and back up brings the others back to where they were.
static void link_follow(Synth& s, int slot, float old_v, float new_v) {
    const int g = g_mix_link[slot];
    if (g == 0) return;
    static int g_slot = -1, g_frame = -1;  static float g_src0 = 0.0f, g_start[MIX_LINK_SLOTS];
    const int fr = ImGui::GetFrameCount();
    if (!(g_slot == slot && fr - g_frame <= 1 && ImGui::IsItemActive())) {   // a new gesture: remember where every strip of the group is now
        g_slot = slot;  g_src0 = old_v;
        for (int j = 0; j < MIX_LINK_SLOTS; ++j) g_start[j] = link_get(j);
    }
    g_frame = fr;
    // -inf (the bottom of the fader, value 0) counts as -80 dB, so a fader at the bottom follows too and one dragged to the bottom takes the others down with it
    constexpr float FLOOR_DB = -80.0f;
    auto db = [&](float v) { return v <= 0.0f ? FLOOR_DB : std::max(FLOOR_DB, 40.0f * std::log10(v)); };
    const float delta = db(new_v) - db(g_src0);
    for (int j = 0; j < MIX_LINK_SLOTS; ++j) {
        if (j == slot || g_mix_link[j] != g) continue;
        const float d = std::min(0.0f, db(g_start[j]) + delta);
        const float v = d <= FLOOR_DB ? 0.0f : std::pow(10.0f, d / 40.0f);
        link_set(s, j, v);
    }
}
// The Link button under a strip's dB text: click = next group (none, A, B, C, D), right-click = none.
static void link_button(int slot, float ix, float y, float iw, float h) {
    ImGui::SetCursorScreenPos(ImVec2(ix, y));
    const int g = g_mix_link[slot];
    char lab[24];  std::snprintf(lab, sizeof lab, "%s##lnk", LINK_NAMES[g]);
    if (g) {
        const ImVec4 c = link_color(g);
        ImGui::PushStyleColor(ImGuiCol_Button, c);  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(c.x * 1.1f, c.y * 1.1f, c.z * 1.1f, 1));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(c.x * 0.9f, c.y * 0.9f, c.z * 0.9f, 1));  ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.05f, 0.05f, 0.05f, 1));
    }
    if (ImGui::Button(lab, ImVec2(iw, h))) g_mix_link[slot] = (g + 1) % (MIX_LINK_GROUPS + 1);
    if (g) ImGui::PopStyleColor(4);
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) g_mix_link[slot] = 0;
    if (ImGui::IsItemHovered()) {
        if (g) ImGui::SetTooltip("Linked in group %s: the faders of all strips of group %s move together, by the same number of dB.\nClick = next group, right-click = not linked.", LINK_NAMES[g], LINK_NAMES[g]);
        else   ImGui::SetTooltip("Link the fader to others: click to put this strip in group A, again for B, C, D.\nThe faders of the strips with the same group move together, by the same number of dB (their distance stays).\nRight-click = not linked.");
    }
}

// The send bars of a strip: one per aux bus. Drag = amount, right-click = pre / post fader (a pre send is taken before the strip's fader, so the fader does not change it).
static void aux_send_bars(const char* idp, int owner, bool rec, std::atomic<float>* snd, std::atomic<bool>* pre, const FxSettings& fxs, float ix, float& y, float iw, float send_h) {
    for (int k = 0; k < NUM_AUX; ++k) {
        const AuxCfg& ac = fxs.aux[k];
        const ImU32 col = aux_send_color(ac.type);
        char id[24], nm[24];
        std::snprintf(id, sizeof id, "##%ss%d", idp, k);
        const bool p = pre[k].load();
        std::snprintf(nm, sizeof nm, "%s%s", aux_type_short(ac.type), p ? " pre" : "");
        float v = snd[k].load();
        if (send_bar(id, ImVec2(ix, y), iw, send_h, &v, nm, col, ac.active())) snd[k] = v;
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) pre[k] = !p;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Send of %s %d to aux %d (%s): how much of it goes into that effect%s.\nDrag or click to set, wheel = 5 %% (Shift 1 %%), double-click = 0.\nRight-click: %s fader (now: %s).\nPre = taken before the fader, so moving the fader does not change the send.\nThe effect itself is set in the Effects tab.",
                              rec ? "Rec" : "channel", owner + 1, k + 1, aux_type_name(ac.type), ac.active() ? "" : " (the aux is off now)",
                              p ? "back to post" : "take it pre", p ? "pre" : "post");
        y += send_h + 2.0f;
    }
}

bool send_bar(const char* id, ImVec2 p, float w, float h, float* v, const char* name, ImU32 col, bool enabled) {
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton(id, ImVec2(w, h));
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);                                  // the wheel changes the amount, it must not scroll the window under it
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const float before = *v;
    if (act) *v = std::round(std::clamp((io.MousePos.x - p.x) / w, 0.0f, 1.0f) * 100.0f) / 100.0f;
    if (hov && ImGui::IsMouseDoubleClicked(0)) *v = 0.0f;
    if (hov && io.MouseWheel != 0.0f) { *v = std::clamp(std::round((*v + (io.KeyShift ? 0.01f : 0.05f) * (io.MouseWheel > 0 ? 1.0f : -1.0f)) * 100.0f) / 100.0f, 0.0f, 1.0f); io.MouseWheel = 0.0f; }
    const float a = enabled ? 1.0f : 0.45f;
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), TC(MIX_BTN_BG));
    if (*v > 0.0f) dl->AddRectFilled(p, ImVec2(p.x + std::max(3.0f, w * *v), p.y + h), (col & 0x00FFFFFFu) | ((ImU32)(190 * a) << 24));
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), hov || act ? TC(MIX_BTN_EDGE_HOVER) : TC(MIX_BTN_EDGE));
    char txt[24];
    if (*v > 0.0f) std::snprintf(txt, sizeof txt, "%s %d", name, (int)std::lround(*v * 100.0f)); else std::snprintf(txt, sizeof txt, "%s", name);
    const ImVec2 ts = ImGui::CalcTextSize(txt);
    dl->PushClipRect(p, ImVec2(p.x + w, p.y + h), true);
    dl->AddText(ImVec2(std::floor(p.x + (w - ts.x) * 0.5f), std::floor(p.y + (h - ts.y) * 0.5f)), *v > 0.0f ? TCA(MIX_BTN_ON, (int)(255 * a)) : TCA(MIX_BTN_OFF, (int)(255 * a)), txt);
    dl->PopClipRect();
    return *v != before;
}

// A thin bar for a whole number between lo and hi (like send_bar): the label and value on a bar that fills with the position.
// Drag or click = set, wheel = 1 step, double-click = def. Returns true when *v changed.
static bool step_bar(const char* id, ImVec2 p, float w, float h, int* v, int lo, int hi, int def, const char* name, ImU32 col) {
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton(id, ImVec2(w, h));
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);                                  // the wheel changes the value, it must not scroll the window under it
    const bool hov = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled), act = ImGui::IsItemActive();
    const int before = *v;
    if (act) *v = lo + (int)std::lround(std::clamp((io.MousePos.x - p.x) / w, 0.0f, 1.0f) * (float)(hi - lo));
    if (hov && ImGui::IsMouseDoubleClicked(0)) *v = def;
    if (hov && io.MouseWheel != 0.0f) { *v = std::clamp(*v + (io.MouseWheel > 0 ? 1 : -1), lo, hi); io.MouseWheel = 0.0f; }
    const float a = ImGui::GetStyle().Alpha;                                      // BeginDisabled dims it
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), TC(MIX_BTN_BG));
    dl->AddRectFilled(p, ImVec2(p.x + std::max(3.0f, w * (float)(*v - lo) / (float)(hi - lo)), p.y + h), (col & 0x00FFFFFFu) | ((ImU32)(170 * a) << 24));
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), hov || act ? TCA(MIX_BTN_EDGE_HOVER, (int)(120 * a)) : TCA(MIX_BTN_EDGE, (int)(40 * a)));
    char txt[24];  std::snprintf(txt, sizeof txt, "%s %d", name, *v);
    const ImVec2 ts = ImGui::CalcTextSize(txt);
    dl->PushClipRect(p, ImVec2(p.x + w, p.y + h), true);
    dl->AddText(ImVec2(std::floor(p.x + (w - ts.x) * 0.5f), std::floor(p.y + (h - ts.y) * 0.5f)), TCA(MIX_BTN_ON, (int)(255 * a)), txt);
    dl->PopClipRect();
    return *v != before;
}

// "Presets..." in the Mixer tab: the 16 channels and the effects as a named preset kept in the program's config (mixpreset.h). Clicking a saved preset
// asks once ("Load ... ?") because it replaces the whole mixer. "Keep instruments" leaves the 16 instruments, "Keep effects" the sends, the channel
// equalizers and the Reverb / Chorus / master equalizer settings. The master volume is not part of a preset.
static void mixer_presets_button(Synth& s) {
    static PresetListState st;
    static char nm[64];
    static std::string load_pending;
    static bool keep_inst = false, keep_fx = false;
    struct Undo { bool have = false;  mixp::Preset p;  int inst[Synth::NUM_CHANNELS] = {}; };     // the mixer as it was before the last load
    static Undo undo;
    if (ImGui::Button("Presets...##mixp")) { st.names = mixp::list();  st.del_pending.clear();  st.ren_from.clear();  load_pending.clear();  ImGui::OpenPopup("##mixpre"); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mixer presets: save all 16 channels and the effects under a name, or load a saved one.");
    if (!ImGui::BeginPopup("##mixpre")) return;
    const float w = 340.0f;
    ImGui::TextDisabled("Mixer presets (all 16 channels and the effects)");
    CheckBox("Keep instruments", &keep_inst);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("On: the 16 channels keep their instruments; the rest of the preset is loaded.");
    ImGui::SameLine();
    CheckBox("Keep effects", &keep_fx);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("On: the sends, the channel equalizers and the Reverb, Chorus and master equalizer settings stay as they are.");
    auto do_apply = [&](const mixp::Preset& p, const std::string& what) {
        undo.have = true;  undo.p = mixp::capture(s);
        for (int c = 0; c < Synth::NUM_CHANNELS; ++c) undo.inst[c] = s.ch[c].preset;
        const std::string note = mixp::apply(s, p, keep_inst, keep_fx);
        ui_toast("Mixer preset " + what + (note.empty() ? "" : " (" + note + ")"), !note.empty());
        ImGui::CloseCurrentPopup();
    };
    if (ImGui::Selectable("Default (all settings reset)")) load_pending = "\001default";
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Every channel's volume, pan, sound ... and the effects back to their starting values.");
    if (undo.have) {
        if (ImGui::Selectable("Undo the last load")) {
            mixp::apply(s, undo.p, true, false);                                                  // everything but the instruments (they are put back by index below)
            const int sel = s.channel;
            for (int c = 0; c < Synth::NUM_CHANNELS; ++c) if (s.ch[c].preset != undo.inst[c]) { s.select_channel(c);  s.select_preset(undo.inst[c]); }
            if (s.channel != sel) s.select_channel(sel);
            undo.have = false;
            ui_toast("The mixer is back as before the preset", false);
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Puts all 16 channels and the effects back as they were before the last preset was loaded.");
    }
    ImGui::TextDisabled("Saved presets");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Kept as plain text files in\n%s", mixp::dir().string().c_str());
    const std::string clicked = preset_list<MixApi>(st, "##mixplist", w, load_pending, "Export mixer preset");
    if (!clicked.empty()) load_pending = clicked;
    if (!load_pending.empty()) {                                                   // the confirmation: loading replaces the whole mixer
        const bool def = load_pending == "\001default";
        ImGui::Separator();
        const std::string q = "Replace the mixer with " + (def ? std::string("the defaults") : "\"" + fp::shown(load_pending) + "\"") + "?";
        ImGui::PushStyleColor(ImGuiCol_Text, TC(ON_ORANGE));
        ImGui::TextUnformatted(q.c_str());
        ImGui::PopStyleColor();
        if (ImGui::Button("Load##mixp")) {
            mixp::Preset p;  std::string m;
            if (def || fp::mix_load(load_pending, p, m)) { const std::string what = def ? "Default" : "\"" + fp::shown(load_pending) + "\"";  load_pending.clear();  do_apply(p, what); }
            else ui_toast(m, true);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel##mixp")) load_pending.clear();
    }
    ImGui::Separator();
    ImGui::TextUnformatted("Save the mixer as:");
    ImGui::SetNextItemWidth(w - 60.0f);
    bool save = ImGui::InputTextWithHint("##mixpname", "name", nm, sizeof nm, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Save##mixp")) save = true;
    const std::string clean = mixp::clean_name(nm);
    if (!clean.empty() && mixp::exists(clean)) ImGui::TextDisabled("A preset with this name is replaced.");
    if (save) {
        std::string m;
        if (clean.empty()) ui_toast("Type a name for the preset", true);
        else if (mixp::save(clean, mixp::capture(s), m)) { st.names = mixp::list();  ui_toast("Saved mixer preset \"" + clean + "\"", false);  std::snprintf(nm, sizeof nm, "%s", clean.c_str()); }
        else ui_toast(m, true);
    }
    if (ImGui::Button("Import...##mixp")) {
        if (g_eq_io_dir.empty()) { const char* h = std::getenv("HOME");  g_eq_io_dir = h && *h ? fs::path(h) : fs::path("."); }
        open_browser(fb_preset_import, "Import a channel or mixer preset", ".*", g_eq_io_dir);
        ImGui::CloseCurrentPopup();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Read a preset file (a mixer preset or a channel preset: the program sees which). A copy is kept in the saved presets.");
    ImGui::EndPopup();
}

// The master strip (left) and 16 channel strips side by side (they scroll sideways when the window is narrow).
// Every channel strip: header (click = select the channel), instrument, pan knob, sends, [the channel's settings: velocity, transpose, tune,
// expression, gain, Sustain and Mono, the bend / mod pad and the bend range bar], fader + meter, dB, Mute / Solo. The settings of the selected channel (velocity, transpose, tune, expression, gain, bend range) are in a panel at the top of the tab.
void draw_mixer_tab(Synth& s) {
    const ImGuiStyle& gs = ImGui::GetStyle();
    const float fh = ImGui::GetFrameHeight(), lh = ImGui::GetTextLineHeight();
    const bool  kn = s.show_mix;

    ImGui::AlignTextToFramePadding();
    if (IconButton("cs", kn ? IC_HIDE_SETTINGS : IC_SHOW_SETTINGS, kn ? "Hide channel settings" : "Show channel settings")) s.show_mix = !s.show_mix;
    if (icon_available(kn ? IC_HIDE_SETTINGS : IC_SHOW_SETTINGS) && ImGui::IsItemHovered()) ImGui::SetTooltip(kn ? "Hide channel settings" : "Show channel settings");
    if (ImGui::IsItemHovered()) ui_hint("Show or hide the two panels at the top for the selected channel: its settings (velocity, transpose, tune, expression, gain, bend range) and its sound controllers (brightness, resonance, release, attack, pressure, soundfont sends, breath, portamento, glide time). The strips keep the live controls only.");
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s selected.", ch_text(s, s.channel).c_str());
    ImGui::SameLine(0.0f, 20.0f);
    mutes_off_button(s);
    ImGui::SameLine();
    solos_off_button(s);
    ImGui::SameLine();
    mixer_presets_button(s);

    const float master_w = std::max(88.0f, ImGui::CalcTextSize("Limit -00.0 dB").x + 14.0f);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float chans_w = std::max(100.0f, avail.x - master_w - gs.ItemSpacing.x);
    // A small window shows ONE strip at a time (the selected channel, or Rec 1 / Rec 2 / Pads), picked in a row of buttons on top: fewer than 8 strips would fit.
    const bool  compact = chans_w < 8.0f * 84.0f;
    static int  s_other = -1, s_other_ch = -1;                                                   // compact: -1 = the selected channel, else 0..arec::CHANNELS = Rec 1, Rec 2, Pads
    if (s_other >= 0 && s.channel != s_other_ch) s_other = -1;                                   // another channel was selected elsewhere: show that one
    const bool  slim = compact && s_other < 0;                                                   // small window, a channel: a slim strip (name, instrument, fader, mute / solo) with the panels beside it
    const bool  slimr = compact && s_other >= 0;                                                 // small window, Rec 1 / Rec 2 / Pads: a slim strip with one box beside it
    const bool  kn_p = kn && !compact;                                                           // the panels above the strips (in a small window they are beside the strip)
    // the panels' geometry (the right column: the two panels above the strips; the master stays at the left, over the whole height)
    const float pkd = std::floor(34.0f * g_prefs.knob_scale / 100.0f), pkcell = pkd + lh + 3.0f;
    const float cell = std::max(pkd + 8.0f, ImGui::CalcTextSize("RELEASE").x + 12.0f);          // a knob's column: as wide as the longest label
    const int   NSND = 11;                                                                          // brightness, resonance, release, attack, pressure, soundfont sends, breath, portamento, glide time, BR TONE, one-shot
    const float availw = chans_w, padx2 = 2.0f * gs.WindowPadding.x;
    int R = 3;                                                                                     // rows: the fewest in which both panels fit side by side
    for (int r = 1; r <= 3; ++r) if (((6 + r - 1) / r + (NSND + r - 1) / r) * cell + 2.0f * padx2 + gs.ItemSpacing.x <= availw) { R = r;  break; }
    const int   ccols = (6 + R - 1) / R, scols = (NSND + R - 1) / R, srows = R;
    const float setw = std::min(ccols * cell + padx2, availw);
    const float soundw = std::min(availw - setw - gs.ItemSpacing.x, scols * cell + padx2);
    const float ph = lh + (float)R * pkcell + 3.0f * gs.WindowPadding.y + 2.0f;
    const float panel_h = kn_p ? ph + gs.ItemSpacing.y : 0.0f;
    const int   N = Synth::NUM_CHANNELS;
    const int   NA = arec::CHANNELS;                                                             // the two audio strips (Rec 1, Rec 2) follow the 16 channels
    const float asep = 10.0f;                                                                    // the gap before them
    const int   NSTRIP = N + NA + 1;                                                              // 16 channels, Rec 1, Rec 2, Pads
    const float strip_w = compact ? 92.0f
                                  : std::clamp(std::floor((chans_w - asep) / NSTRIP), 84.0f, 96.0f);    // the same width with the knobs shown or hidden (a strip holds two columns of knobs)
    const bool  need_scroll = !compact && strip_w * NSTRIP + asep > chans_w + 0.5f;
    int sel_rows = 1, sel_per = NSTRIP;                                                          // compact: the buttons on top, in as few rows as keep them 26 px wide
    if (compact) {
        for (; sel_rows < 4; ++sel_rows) { sel_per = (NSTRIP + sel_rows - 1) / sel_rows; if (std::floor((chans_w - (sel_per - 1) * 2.0f) / sel_per) >= 26.0f) break; }
        sel_per = (NSTRIP + sel_rows - 1) / sel_rows;
    }
    const float sel_h = compact ? sel_rows * fh + (sel_rows - 1) * 2.0f + gs.ItemSpacing.y : 0.0f;
    const int   cur = s_other >= 0 ? N + s_other : s.channel;                                    // compact: the strip shown
    const float chans_cw = compact ? strip_w + 2.0f : chans_w;                                      // width of the strips viewport
    auto strip_x = [&](float ox, int i) {                                                        // left edge of strip i (compact: the one strip, centred)
        return compact ? ox + std::floor((chans_cw - strip_w) * 0.5f) : ox + i * strip_w + (i >= N ? asep : 0.0f);
    };
    const float sb_h = need_scroll ? gs.ScrollbarSize : 0.0f;
    const float vh_all = std::max(120.0f, avail.y - gs.ItemSpacing.y), vh = std::max(120.0f, vh_all - panel_h - sel_h);       // vh_all: the master; vh: the strips (under the panels)                               // the two viewports (master, channels) fill the tab; the tab itself never scrolls
    const float H = std::max(150.0f, vh - sb_h - 3.0f), Hm = std::max(150.0f, vh_all - sb_h - 3.0f);                                          // height of one strip

    // the panels' geometry: in the normal view two boxes side by side above the strips; in a small window two boxes stacked beside the slim strip, filling its width and the height
    int   pc_cols = ccols, sc_cols = scols, sb = 0;
    float pk_use = pkd;                                                                          // the knobs' size in the panels (a small window with room to spare: bigger knobs, to fill the boxes)
    float pc_cell = cell, sc_cell = cell, pc_pitch = pkcell, sc_pitch = pkcell, pset_w = setw, psnd_w = soundw, pset_h = ph, psnd_h = ph, sends_col_w = 0.0f, slim_send_h = 0.0f, pad_col_w = 0.0f, slim_pad = 0.0f;
    const float rcol_w = std::max(120.0f, chans_w - (strip_w + 2.0f) - gs.ItemSpacing.x);
    if (slim && kn) {
        const float wpx = gs.WindowPadding.x, wpy = gs.WindowPadding.y;
        const float sw = std::clamp(std::floor(rcol_w * 0.2f), 64.0f, 90.0f);                    // the send bars' column, then the bend / mod pad's, at the right of the settings box
        const float pw = 84.0f;
        const float kw = rcol_w - 2.0f * wpx - sw - pw - 2.0f * gs.ItemSpacing.x;
        auto fit = [](float w, float mn, int n, int& cols) { cols = std::clamp((int)std::floor(w / mn), 1, n); const int rows = (n + cols - 1) / cols; cols = (n + rows - 1) / rows; return rows; };
        int colsS = 1, colsN = 1;
        const int rowsS = fit(kw, std::max(pkd + 6.0f, ImGui::CalcTextSize("TUNE").x + 6.0f), 9, colsS);          // pan, velocity, transpose, tune, expression, gain, range, sustain, mono
        const int rowsN = fit(rcol_w - 2.0f * wpx, cell, NSND, colsN);
        const float title = lh + 3.0f * wpy + 2.0f;
        const float send_min = std::max((NUM_AUX + 1) * (lh + 4.0f) + 2.0f * NUM_AUX, 48.0f + 2.0f * lh + 12.0f);   // the sends, or the smallest pad with its label and lock
        const float cw_min = std::min(kw / colsS, (rcol_w - 2.0f * wpx) / colsN);
        const float f = std::clamp((vh_all - sel_h - 2.0f * title - (rowsS + rowsN) * (lh + 3.0f) - gs.ItemSpacing.y) / ((rowsS + rowsN) * pkd), 1.0f, std::max(1.0f, std::min(1.6f, (cw_min - 6.0f) / pkd)));
        pk_use = std::floor(pkd * f);
        const float pkc = pk_use + lh + 3.0f;
        float pitS = std::max(pkc, send_min / rowsS), pitN = pkc;
        float hS = title + rowsS * pitS, hN = title + rowsN * pitN;
        const float room = vh_all - sel_h - hS - hN - gs.ItemSpacing.y;
        if (room > 0.0f) { const float add = std::min(room / (rowsS + rowsN), 0.6f * pkcell);  pitS += add;  pitN += add;  hS += add * rowsS;  hN += add * rowsN; }   // fill the height
        pc_cols = colsS;  pc_cell = kw / colsS;  pc_pitch = pitS;  sc_cols = colsN;  sc_cell = (rcol_w - 2.0f * wpx) / colsN;  sc_pitch = pitN;
        pset_w = psnd_w = rcol_w;  pset_h = hS;  psnd_h = hN;  sends_col_w = sw;  pad_col_w = pw;  sb = 1;
        slim_pad = std::clamp(rowsS * pitS - 2.0f * lh - 12.0f, 48.0f, 76.0f);
        slim_send_h = std::clamp((rowsS * pitS - 2.0f * NUM_AUX) / (NUM_AUX + 1), lh + 4.0f, 26.0f);
    }

    const float pad = 3.0f, gap = 4.0f;
    const float hdr_h = fh, name_h = lh + 2.0f, db_h = lh + 2.0f, ms_h = fh, lnk_h = lh + 4.0f;
    const float knob_d = std::clamp(strip_w - 22.0f, 24.0f, 38.0f), pan_h = knob_d + 2.0f;
    const float kd = std::min(std::floor(34.0f * g_prefs.knob_scale / 100.0f), std::floor(strip_w * 0.5f) - 2.0f), kcell_h = kd + lh + 3.0f;                                           // a small knob and its label
    const float pad_sz = std::min(strip_w - 2.0f * pad, 76.0f), pad_row_h = pad_sz + lh + 3.0f + 3.0f;   // the bend / mod pad: a square row of its own
    const float lock_h = lh + 4.0f + 2.0f;                                                       // the bend lock button under the pad
    static bool bend_lock[16] = {};                                                              // per channel: the bend stays where it was left
    const float knob_rows_h = 0.0f;                                                              // (the knobs are in the settings panel at the top of the tab)
    const float knobs_h = knob_rows_h + (fh + 3.0f) + 4.0f + pad_row_h + lock_h;   // 3 rows of knobs (the last one holds GAIN alone), a row of Sustain / Mono, the pad, then the bend range bar
    const float send_h = lh + 4.0f, sends_h = (NUM_AUX + 1) * send_h + 2.0f * NUM_AUX;                              // the reverb and chorus send bars and the EQ bar
    const float fixed_h = compact ? (2.0f * pad + hdr_h + name_h + db_h + lnk_h + ms_h + 6.0f * gap) : 2.0f * pad + hdr_h + name_h + pan_h + sends_h + db_h + lnk_h + ms_h + 7.0f * gap + knobs_h + gap;   // everything but the fader, margins included
    const float fader_h = std::max(80.0f, H - fixed_h);
    const float rec_fixed = 2.0f * pad + hdr_h + name_h + pan_h + (kcell_h + 3.0f + gap) + db_h + ms_h + (sends_h + gap) + (send_h + 2.0f) + db_h + lnk_h + ms_h + 9.0f * gap;   // what a Rec strip needs besides its fader: balance, GAIN, sends and EQ
    const float SH = compact ? fixed_h + fader_h : std::max(fixed_h + fader_h, rec_fixed + 60.0f);                           // the strip's real height (H, or more in a very short window)
    const float fixed_h0 = fixed_h - (knobs_h + gap);                                           // what a strip needs without the settings panel (the master strip)
    const float SHm = fixed_h0 + std::max(80.0f, Hm - fixed_h0);                                // the master strip's height: the same whether the settings are shown or not
    // a window too short for a strip scrolls the channels viewport up and down (its sideways scrollbar stays at the bottom of the viewport)
    const float fader_pos[] = { 1.0f, std::pow(10.0f, -6.0f / 40.0f), 0.5f, std::pow(10.0f, -20.0f / 40.0f), 0.1f };   // 0, -6, -12, -20, -40 dB (volume is 40 * log10)
    const float master_pos[] = { (0.0f - Synth::MASTER_DB_MIN) / (Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN),
                                 (-6.0f - Synth::MASTER_DB_MIN) / (Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN),
                                 (-12.0f - Synth::MASTER_DB_MIN) / (Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN),
                                 (-20.0f - Synth::MASTER_DB_MIN) / (Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN),
                                 (-40.0f - Synth::MASTER_DB_MIN) / (Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN) };

    auto centred = [&](float x0, float w, float y, const char* t, ImU32 col) {       // text centred in [x0, x0 + w), clipped to it
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(ImVec2(x0, y), ImVec2(x0 + w, y + lh + 2.0f), true);
        const float tw = ImGui::CalcTextSize(t).x;
        dl->AddText(ImVec2(std::floor(x0 + std::max(0.0f, (w - tw) * 0.5f)), y), col, t);
        dl->PopClipRect();
    };

    auto draw_sends = [&](int c, float ix, float& y, float iw, float send_h) {                  // a channel's send bars and its EQ bar
            {
                FxSettings fxs;  fx_get(fxs);
                aux_send_bars("c", c, false, g_ch_send[c], g_ch_send_pre[c], fxs, ix, y, iw, send_h);
                {   // the channel's own equalizer: lit while it is on; click = edit it in the Effects tab, right-click = on / off
                    const bool on = fxs.ch_eq[c].on;
                    ImGui::SetCursorScreenPos(ImVec2(ix, y));
                    ImGui::PushID("cheq");
                    ImGui::InvisibleButton("##eqbar", ImVec2(iw, send_h));
                    ImGui::PopID();
                    const bool hov = ImGui::IsItemHovered();
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) { g_eq_target = c; g_goto_effects = true; }
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { fxs.ch_eq[c].on = !on; fx_set(fxs); }
                    ImDrawList* edl = ImGui::GetWindowDrawList();
                    const ImVec2 p0(ix, y), p1(ix + iw, y + send_h);
                    edl->AddRectFilled(p0, p1, on ? TC(FX_EQ_ON) : TC(MIX_BTN_BG));
                    edl->AddRect(p0, p1, hov ? TC(MIX_BTN_EDGE_HOVER) : TC(MIX_BTN_EDGE));
                    const ImVec2 ts = ImGui::CalcTextSize("EQ");
                    edl->AddText(ImVec2(std::floor(p0.x + (iw - ts.x) * 0.5f), std::floor(p0.y + (send_h - ts.y) * 0.5f)), on ? TC(MIX_BTN_ON) : TC(MIX_BTN_OFF), "EQ");
                    if (hov) ImGui::SetTooltip("Equalizer of channel %d (%s).\nClick: edit it in the Effects tab. Right-click: switch it on / off.\nIt works on this channel alone, before its sends.", c + 1, on ? "on" : "off");
                    y += send_h;
                }
            }
    };

    auto draw_rec_sends = [&](int a, float ix, float& y, float iw, float send_h) {              // a Rec strip's send bars, EQ bar and Monitor bar
        const bool armed = arec::g_chan[a].armed;
            {
                FxSettings fxs;  fx_get(fxs);
                aux_send_bars("r", a, true, g_rec_send[a], g_rec_send_pre[a], fxs, ix, y, iw, send_h);
                {
                    const int slot = AUDIO_CHANNELS + a;
                    const bool on = fxs.ch_eq[slot].on;
                    ImGui::SetCursorScreenPos(ImVec2(ix, y));
                    ImGui::InvisibleButton("##aeq", ImVec2(iw, send_h));
                    const bool hov = ImGui::IsItemHovered();
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) { g_eq_target = slot;  g_goto_effects = true; }
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { fxs.ch_eq[slot].on = !on;  fx_set(fxs); }
                    ImDrawList* edl = ImGui::GetWindowDrawList();
                    const ImVec2 p0(ix, y), p1(ix + iw, y + send_h);
                    edl->AddRectFilled(p0, p1, on ? TC(FX_EQ_ON) : TC(MIX_BTN_BG));
                    edl->AddRect(p0, p1, hov ? TC(MIX_BTN_EDGE_HOVER) : TC(MIX_BTN_EDGE));
                    const ImVec2 ts = ImGui::CalcTextSize("EQ");
                    edl->AddText(ImVec2(std::floor(p0.x + (iw - ts.x) * 0.5f), std::floor(p0.y + (send_h - ts.y) * 0.5f)), on ? TC(MIX_BTN_ON) : TC(MIX_BTN_OFF), "EQ");
                    if (hov) ImGui::SetTooltip("Equalizer of Rec %d (%s).\nClick: edit it in the Effects tab. Right-click: switch it on / off.\nIt works on the takes of this channel, before their sends.", a + 1, on ? "on" : "off");
                    y += send_h + 2.0f;
                }
                {   // Monitor: the live input plays through the GAIN, the EQ and the sends (use headphones: with speakers the microphone howls)
                    const bool mon = g_rec_mon[a].load();
                    
                    const bool bnc = arec::input_name(a) == arec::BOUNCE_INPUT || arec::is_app(a);
                    ImGui::SetCursorScreenPos(ImVec2(ix, y));
                    ImGui::InvisibleButton("##amon", ImVec2(iw, send_h));
                    const bool hov = ImGui::IsItemHovered();
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) g_rec_mon[a] = !mon;
                    ImDrawList* mdl = ImGui::GetWindowDrawList();
                    const ImVec2 p0(ix, y), p1(ix + iw, y + send_h);
                    mdl->AddRectFilled(p0, p1, mon ? TC(ON_GREEN) : TC(MIX_BTN_BG));
                    mdl->AddRect(p0, p1, hov ? TC(MIX_BTN_EDGE_HOVER) : TC(MIX_BTN_EDGE));
                    const ImVec2 ts = ImGui::CalcTextSize("Mon");
                    mdl->AddText(ImVec2(std::floor(p0.x + (iw - ts.x) * 0.5f), std::floor(p0.y + (send_h - ts.y) * 0.5f)), mon ? TC(MIX_BTN_ON) : TC(MIX_BTN_OFF), "Mon");
                    if (hov) ImGui::SetTooltip("Monitor of Rec %d (%s): plays the live input through its GAIN, EQ and sends,\nso you can tune the EQ before a recording (the recording itself stays dry).\nIt works while the channel is armed; the level, balance, Mute and Solo of the strip apply.\nUse headphones: with speakers the microphone howls. Saved with the project.%s",
                                                a + 1, mon ? "on" : "off", bnc ? "\nThe bounce input and the sound of an application have no monitor (they play through your speakers already)." : (mon && !armed ? "\nArm the channel to hear it." : ""));
                    y += send_h;
                }
            }
    };

    // ---- master (on the left, always visible) ----
    if (begin_fixed_child("##mixmaster", ImVec2(master_w, vh_all), ImGuiChildFlags_None, ImGuiWindowFlags_None)) {
        const ImVec2 org = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float x0 = org.x, ix = x0 + pad, iw = master_w - 2.0f * pad;
        float y = org.y;
        dl->AddRectFilled(ImVec2(x0 + 1.0f, y), ImVec2(x0 + master_w - 1.0f, y + SHm), TC(MIX_MASTER_FILL));
        dl->AddRect(ImVec2(x0 + 1.0f, y), ImVec2(x0 + master_w - 1.0f, y + SHm), TC(MIX_MASTER_EDGE));
        dl->AddRectFilled(ImVec2(ix, y + pad), ImVec2(ix + iw, y + pad + hdr_h), TC(MIX_MASTER_HDR));
        centred(ix, iw, y + pad + (hdr_h - lh) * 0.5f, "Master", TC(MIX_HDR_TEXT));
        y += pad + hdr_h + gap;

        // peak hold (1.5 s), or how much the limiter takes off
        {
            static float hold = 0.0f;
            static double hold_t = 0.0;
            const float ml = g_master_level[0].load(), mr = g_master_level[1].load(), now_v = std::max(ml, mr);
            const double now_t = ImGui::GetTime();
            if (now_v <= 0.0f || now_v >= hold || now_t - hold_t > 1.5) { hold = now_v; hold_t = now_t; }
            char pk[24];
            const float lim = g_limiter_gr.load();
            if (lim > 0.0f) std::snprintf(pk, sizeof pk, "Limit -%.1f dB", lim);
            else if (hold <= 0.0f) std::snprintf(pk, sizeof pk, "Peak -inf");
            else std::snprintf(pk, sizeof pk, "Peak %.1f dB", 20.0f * std::log10(hold));
            centred(ix, iw, y, pk, lim > 0.0f ? TC(LIMIT_ON) : hold >= 0.89f ? TC(METER_HOT) : TC(MIX_PEAK_DIM));
        }
        y += name_h + gap;

        const float mfader_h = SHm - (2.0f * pad + hdr_h + name_h + db_h + ms_h + 4.0f * gap);      // no instrument, pan or knobs here: the fader takes their room
        {
            const float range = Synth::MASTER_DB_MAX - Synth::MASTER_DB_MIN;
            float v = (s.master_db - Synth::MASTER_DB_MIN) / range;
            if (mixer_fader("##mvol", ImVec2(ix, y), iw, mfader_h, &v, (Synth::MASTER_DB_DEFAULT - Synth::MASTER_DB_MIN) / range, master_pos, 5,
                            g_master_level[0].load(), g_master_level[1].load(), FADER_DB_LABELS)) {
                s.master_db = std::round(Synth::MASTER_DB_MIN + v * range);
                s.apply_volume();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Master volume in dB (0 dB = full level).\nDrag, wheel (Shift = fine), double-click = %.0f dB.", Synth::MASTER_DB_DEFAULT);
        }
        y += mfader_h + gap;

        {
            char t[16];
            if (s.master_db <= Synth::MASTER_DB_MIN + 0.5f) std::snprintf(t, sizeof t, "-inf"); else std::snprintf(t, sizeof t, "%.0f", s.master_db);
            centred(ix, iw, y, t, TC(MIX_DB_TEXT));
        }
        y += db_h + gap;

        {
            const bool m = s.muted;
            ImGui::SetCursorScreenPos(ImVec2(ix, y));
            const bool mi = icon_available(IC_MUTE) && icon_available(IC_UNMUTE);
            if (m && !mi) { push_btn(TC(CH_MUTE)); }
            if (mi ? IconSized("##mm", m ? IC_MUTE : IC_UNMUTE, ImVec2(iw, ms_h), m, TC(CH_MUTE)) : ImGui::Button(m ? "Unmute###mm" : "Mute###mm", ImVec2(iw, ms_h))) s.toggle_mute();
            if (m && !mi) ImGui::PopStyleColor(2);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Master mute: silences all instruments (the metronome keeps going).");
        }
    }
    ImGui::EndChild();

    // ---- the right column: the two panels, then the 16 channels ----
    ImGui::SameLine();
    ImGui::BeginGroup();
    if (compact) {                                                                               // the row(s) of buttons: 1..16, R1, R2, Pd
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImDrawList* sdl = ImGui::GetWindowDrawList();
        const float bw = std::floor((chans_w - (sel_per - 1) * 2.0f) / sel_per);
        for (int i = 0; i < NSTRIP; ++i) {
            const int row = i / sel_per, col = i % sel_per;
            const ImVec2 a(p0.x + col * (bw + 2.0f), p0.y + row * (fh + 2.0f)), b(a.x + bw, a.y + fh);
            ImGui::PushID(3000 + i);
            ImGui::SetCursorScreenPos(a);
            const bool clicked = ImGui::InvisibleButton("##sb", ImVec2(bw, fh));
            const bool hov = ImGui::IsItemHovered();
            const bool ch = i < N, on = i == cur;
            char lb[8];
            if (ch) std::snprintf(lb, sizeof lb, "%d", i + 1); else if (i < N + NA) std::snprintf(lb, sizeof lb, "R%d", i - N + 1); else std::snprintf(lb, sizeof lb, "Pd");
            const bool muted = ch && s.ch[i].muted, solo = ch && s.ch[i].solo;
            const ImU32 fill = ch ? theme::chan(i, 0.9375f, on || hov ? 0.72f : muted ? 0.30f : 0.50f) : on || hov ? TC(REC_ON) : TC(REC_OFF);
            sdl->AddRectFilled(a, b, fill);
            if (on) sdl->AddRect(a, b, TC(MIX_STRIP_FRAME), 0.0f, 0, 2.0f);
            if (solo) sdl->AddRectFilled(ImVec2(a.x, b.y - 3.0f), b, TC(CH_SOLO));
            const ImVec2 ts = ImGui::CalcTextSize(lb);
            sdl->AddText(ImVec2(std::floor(a.x + (bw - ts.x) * 0.5f), std::floor(a.y + (fh - ts.y) * 0.5f)), TC(MIX_HDR_TEXT), lb);
            if (hov) {
                if (ch) ImGui::SetTooltip("Channel %d%s%s%s", i + 1, s.ch[i].name.empty() ? "" : ": ", s.ch[i].name.c_str(), muted ? " (muted)" : solo ? " (solo)" : "");
                else if (i < N + NA) ImGui::SetTooltip("Rec %d: audio channel", i - N + 1);
                else ImGui::SetTooltip("Pads: the sample pads' level, mute and solo");
            }
            if (clicked) {
                if (ch) { s.select_channel(i); s_other = -1; }
                else { s_other = i - N; s_other_ch = s.channel; }
            }
            ImGui::PopID();
        }
        ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + sel_rows * fh + (sel_rows - 1) * 2.0f));
        ImGui::Dummy(ImVec2(chans_w, 0.0f));
    }
    // the settings and the sound controllers of the selected channel (shown while the top-left button is on)
    auto draw_panels = [&]() {
        const int c = s.channel;
        if (begin_fixed_child("##mixset", ImVec2(pset_w, pset_h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
            ImGui::TextDisabled("Channel settings: %s", ch_text(s, c).c_str());
            const ImVec2 org = ImGui::GetCursorScreenPos();
            const float py = org.y;
            auto pcx = [&](int i) { return org.x + (0.5f + (float)(i % pc_cols)) * pc_cell; };
            auto pcy = [&](int i) { return py + (float)(i / pc_cols) * pc_pitch; };                                // six knobs, in rows when the window is narrow
            auto place = [&](float cx, float row_y, const char* label) {
                const float w = std::max(pkd, ImGui::CalcTextSize(label).x);
                ImGui::SetCursorScreenPos(ImVec2(std::floor(cx - w * 0.5f), row_y));
            };
            const Synth::ChannelCfg def{};
            const bool drum = s.is_drum_channel(c);
            const float kd = pk_use;
            char txt[16];
                place(pcx(0 + sb), pcy(0 + sb), "VEL");
                float vel = (float)s.ch[c].velocity;
                std::snprintf(txt, sizeof txt, "%d", s.ch[c].velocity);
                if (Knob("##vel", "VEL", &vel, 1.0f, 127.0f, (float)def.velocity, txt, kd, false, 1.0f)) s.ch[c].velocity = (int)std::lround(vel);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Channel %d velocity: for the notes you play on it.\nDouble-click to reset to %d.", c + 1, def.velocity);

                place(pcx(1 + sb), pcy(1 + sb), "TRN");
                ImGui::BeginDisabled(drum);
                float trn = (float)s.ch[c].transpose;
                if (drum || s.ch[c].transpose == 0) std::snprintf(txt, sizeof txt, "0"); else std::snprintf(txt, sizeof txt, "%+d", s.ch[c].transpose);
                if (Knob("##trn", "TRN", &trn, -24.0f, 24.0f, 0.0f, txt, kd, true, 1.0f)) s.set_transpose(c, (int)std::lround(trn));
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(drum ? "Drum kits are not transposed (each key is a different drum)." : "Transpose in semitones (-24..+24): changes what you hear,\nthe notes you recorded stay as played.\nDouble-click to reset to 0.");
                ImGui::EndDisabled();

                place(pcx(2 + sb), pcy(2 + sb), "TUNE");
                float tune = (float)s.ch[c].tune;
                if (s.ch[c].tune == 0) std::snprintf(txt, sizeof txt, "0"); else std::snprintf(txt, sizeof txt, "%+d", s.ch[c].tune);
                if (Knob("##tune", "TUNE", &tune, -100.0f, 100.0f, 0.0f, txt, kd, true, 1.0f)) s.set_tune(c, (int)std::lround(tune));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Fine tuning in cents (100 cents = 1 semitone), -100..+100.\nDouble-click to reset to 0.");

                place(pcx(3 + sb), pcy(3 + sb), "EXP");
                float ex = std::round(g_ch_expr[c].load() * 127.0f);                    // what sounds now: it follows the Expression lane while the song plays
                std::snprintf(txt, sizeof txt, "%d", (int)ex);
                if (Knob("##exp", "EXP", &ex, 0.0f, 127.0f, 127.0f, txt, kd, false, 1.0f)) s.set_expression(c, ex / 127.0f);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Expression (like MIDI CC 11): a second volume that multiplies the channel volume,\nfor balancing a channel without touching its fader (127 = full).\nFollows the Expression lane (Control tab) while the song plays and is recorded into it when you turn it during a recording.\nSaved in the project and written to .mid and .wav. Double-click to reset to 127.");

                place(pcx(4 + sb), pcy(4 + sb), "GAIN");
                float gdb = s.ch[c].gain_db;
                if (std::fabs(gdb) < 0.05f) std::snprintf(txt, sizeof txt, "0"); else if (std::fabs(gdb - std::round(gdb)) < 0.05f) std::snprintf(txt, sizeof txt, "%+.0f", gdb); else std::snprintf(txt, sizeof txt, "%+.1f", gdb);
                if (Knob("##gain", "GAIN", &gdb, GAIN_DB_MIN, GAIN_DB_MAX, 0.0f, txt, kd, false, 0.5f)) s.set_gain_db(c, std::round(gdb * 2.0f) / 2.0f);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Channel %d gain in dB (-12..+24): a trim before the fader, for an instrument that the soundfont records quiet.\nIt applies to everything on the channel. The master limiter catches what gets too loud.\nSaved in the project and used by the audio export. Double-click to reset to 0 dB.", c + 1);
                place(pcx(5 + sb), pcy(5 + sb), "RNG");                                                       // pitch bend range of the pad, 1 to 12 semitones
                ImGui::BeginDisabled(drum);
                float rng = (float)s.ch[c].bend_range;
                std::snprintf(txt, sizeof txt, "%d", s.ch[c].bend_range);
                if (Knob("##rng", "RNG", &rng, 1.0f, 12.0f, (float)def.bend_range, txt, kd, false, 1.0f)) s.set_bend_range(c, (int)std::lround(rng));
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(drum ? "Drum kits have no pitch bend." : "Pitch bend range in semitones (1..12) for the pad's full left / right.\nDouble-click to reset to %d.", def.bend_range);
                ImGui::EndDisabled();
                if (slim) {                                                                          // small window: pan, sustain, mono and the sends belong to this box too
                    place(pcx(0), pcy(0), "PAN");
                    {
                        const bool mono = g_ch_mono[c].load();
                        float pan = g_ch_pan[c].load() * 100.0f;
                        if (std::fabs(pan) < 0.5f) std::snprintf(txt, sizeof txt, "C"); else std::snprintf(txt, sizeof txt, "%c%.0f", pan < 0 ? 'L' : 'R', std::fabs(pan));
                        ImGui::BeginDisabled(mono);
                        if (Knob("##pan", "PAN", &pan, -100.0f, 100.0f, 0.0f, txt, kd, true, 1.0f)) s.set_pan(c, pan / 100.0f);
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                            ImGui::SetTooltip(mono ? "Pan is ignored while Mono is on (channel %d)." : "Pan of channel %d: L = left, C = centre, R = right.\nDouble-click to centre.", c + 1);
                        ImGui::EndDisabled();
                    }
                    const float bw = std::floor(pc_cell - 6.0f);
                    bool sus = s.sustain_active(c), mono = g_ch_mono[c].load();
                    const bool sus_ico = icon_available(IC_SUSTAIN), mono_ico = icon_available(IC_MONO);
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f, gs.FramePadding.y));
                    ImGui::SetCursorScreenPos(ImVec2(std::floor(org.x + (0.5f + (float)(7 % pc_cols)) * pc_cell - bw * 0.5f), pcy(7) + 0.5f * (kd - fh) + 2.0f));
                    if (sus && !sus_ico) { push_btn(TC(MIX_SUSTAIN)); }
                    if (sus_ico ? IconSized("##sus", IC_SUSTAIN, ImVec2(bw, fh), sus, TC(MIX_SUSTAIN)) : ImGui::Button("Sus##sus", ImVec2(bw, fh))) s.set_sustain(c, !s.ch[c].sustain);
                    if (sus && !sus_ico) ImGui::PopStyleColor(2);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sustain: pedal of channel %d: released keys keep ringing until it goes off.\nClick to latch it on / off (the Space key is the pedal for the selected channel).", c + 1);
                    ImGui::SetCursorScreenPos(ImVec2(std::floor(org.x + (0.5f + (float)(8 % pc_cols)) * pc_cell - bw * 0.5f), pcy(8) + 0.5f * (kd - fh) + 2.0f));
                    if (mono && !mono_ico) { push_btn(TC(MIX_MONO)); }
                    if (mono_ico ? IconSized("##mono", IC_MONO, ImVec2(bw, fh), mono, TC(MIX_MONO)) : ImGui::Button("Mono##mono", ImVec2(bw, fh))) s.set_mono(c, !mono);
                    if (mono && !mono_ico) ImGui::PopStyleColor(2);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mono: both speakers get the same signal from channel %d (pan is ignored).\nOff = stereo: pan places it between left and right.", c + 1);
                    ImGui::PopStyleVar();
                    float sy = py;
                    draw_sends(c, org.x + (float)pc_cols * pc_cell + gs.ItemSpacing.x, sy, sends_col_w, slim_send_h);
                    {   // the bend / mod pad and its lock, at the far right
                        const float px = org.x + (float)pc_cols * pc_cell + sends_col_w + 2.0f * gs.ItemSpacing.x;
                        ImGui::BeginDisabled(drum);
                        ImGui::SetCursorScreenPos(ImVec2(px + std::floor((pad_col_w - slim_pad) * 0.5f), py));
                        float bend = g_ch_bend[c].load(), mod = g_ch_mod[c].load();
                        if (BendModControl("##bm", "BEND / MOD", g_prefs.bm_type, &bend, &mod, slim_pad, bend_lock[c])) { s.set_bend(c, bend);  s.set_mod(c, mod); }
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                            ImGui::SetTooltip(drum ? "Drum kits have no pitch bend or modulation." : "Pitch bend (springs back to the middle when released, unless Lock is on) and modulation = vibrato (stays where you leave it).\nBend %+.2f of the range, mod %.0f %%.", bend, mod * 100.0f);
                        ImGui::SetCursorScreenPos(ImVec2(px + 2.0f, py + slim_pad + lh + 6.0f));
                        const bool lk = bend_lock[c];
                        if (lk) { push_btn(TC(MIX_RANGE)); }
                        if (ImGui::Button("Lock##bl", ImVec2(pad_col_w - 4.0f, lh + 4.0f))) { bend_lock[c] = !lk;  if (lk) s.set_bend(c, 0.0f); }
                        if (lk) ImGui::PopStyleColor(2);
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                            ImGui::SetTooltip(drum ? "Drum kits have no pitch bend." : "Bend lock of channel %d: on = the pitch bend stays where you leave it, so you can play with both hands.", c + 1);
                        ImGui::EndDisabled();
                    }
                }
        }
        ImGui::EndChild();
        if (psnd_w > sc_cell) {                                    // the sound controllers of the selected channel (they were behind the strip's Sound button): live, so they are one look away
            if (!slim) ImGui::SameLine();
            if (begin_fixed_child("##mixsnd", ImVec2(psnd_w, psnd_h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
                ImGui::TextDisabled("Sound: %s", ch_text(s, c).c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("Reset##snd")) { for (int k = 0; k < SND_COUNT; ++k) s.set_snd(c, k, 0.0f);  s.set_sfsend(c, 0.0f);  s.set_breath(c, 1.0f);  s.set_breath_bright(c, 0.0f);  s.set_porta(c, false);  s.set_portalegato(c, false);  s.set_portatime(c, 64); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Puts all these controls of channel %d back to their middle / default (a double-click on a knob resets that knob).", c + 1);
                if (g_sf_engine.load() != SF_ENGINE_OWN) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "(no effect: the engine is TinySoundFont; Settings > Soundfont engine > WASTE)");
                }
                const ImVec2 so = ImGui::GetCursorScreenPos();
                char txt[16];
                const float kd = pk_use;
                auto cellpos = [&](int i, const char* label) {
                    const float w = std::max(kd, ImGui::CalcTextSize(label).x);
                    ImGui::SetCursorScreenPos(ImVec2(std::floor(so.x + ((float)(i % sc_cols) + 0.5f) * sc_cell - w * 0.5f), so.y + (float)(i / sc_cols) * sc_pitch));
                };
                static const char* SL[SND_COUNT] = { "BRIGHT", "RESO", "RELEASE", "ATTACK", "PRESS" };
                static const char* ST[SND_COUNT] = {
                    "Brightness (CC 74): the filter cutoff, up to 2 octaves each way. Raising it only helps instruments whose filter is closed.",
                    "Resonance (CC 71): the filter peak, +-12 dB.",
                    "Release time (CC 72): 4 times shorter .. longer.",
                    "Attack time (CC 73): 4 times shorter .. longer.",
                    "Pressure (aftertouch): vibrato up to 50 cents." };
                for (int k = 0; k < SND_COUNT; ++k) {
                    cellpos(k, SL[k]);
                    const bool bip = k != SND_PRESSURE;
                    float v = g_ch_snd[c][k].load() * 100.0f;
                    std::snprintf(txt, sizeof txt, bip ? "%+.0f" : "%.0f", v);
                    if (Knob(("##snd" + std::to_string(k)).c_str(), SL[k], &v, bip ? -100.0f : 0.0f, 100.0f, 0.0f, txt, kd, bip, 1.0f)) s.set_snd(c, k, std::fabs(v) < 2.0f ? 0.0f : v / 100.0f);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nDouble-click to reset.", ST[k]);
                }
                {   // the soundfont's own reverb / chorus sends of this channel: 0..200 %, 100 = as the soundfont says
                    cellpos(SND_COUNT, "SF SEND");
                    float pc = std::round(100.0f + 100.0f * g_ch_sfsend[c].load());
                    if (pc == 0.0f) std::snprintf(txt, sizeof txt, "off"); else std::snprintf(txt, sizeof txt, "%.0f", pc);
                    if (Knob("##sfs", "SF SEND", &pc, 0.0f, 200.0f, 100.0f, txt, kd, false, 1.0f)) s.set_sfsend(c, std::abs(pc - 100.0f) <= 1.0f ? 0.0f : (pc - 100.0f) / 100.0f);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How much of the soundfont's own reverb and chorus this channel sends to the Reverb and Chorus (Effects tab): 100 = as the soundfont says, 0 = none.\nDouble-click to reset.");
                }
                {   // breath (CC 2)
                    cellpos(SND_COUNT + 1, "BREATH");
                    float br = std::round(g_ch_breath[c].load() * 127.0f);
                    std::snprintf(txt, sizeof txt, "%.0f", br);
                    if (Knob("##br", "BREATH", &br, 0.0f, 127.0f, 127.0f, txt, kd, false, 1.0f)) s.set_breath(c, br / 127.0f);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Breath controller (CC 2): multiplies the channel volume (127 = open, the default). A wind controller or breath sensor sends it.\nDouble-click to reset.");
                }
                {   // how much a closed breath darkens the brightness
                    cellpos(SND_COUNT + 4, "BR TONE");
                    float bb = std::round(g_ch_breath_bright[c].load() * 100.0f);
                    if (bb == 0.0f) std::snprintf(txt, sizeof txt, "off"); else std::snprintf(txt, sizeof txt, "%.0f", bb);
                    if (Knob("##brt", "BR TONE", &bb, 0.0f, 100.0f, 0.0f, txt, kd, false, 1.0f)) s.set_breath_bright(c, bb / 100.0f);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Breath to tone: how much a closed breath controller (CC 2) also makes the sound darker (WASTE engine; the BRIGHT knob moves down as the breath closes). 0 = the breath only changes the volume, as before.\nDouble-click to reset.");
                }
                {   // one-shot keys: a key up does not end a sound that does not loop
                    cellpos(SND_COUNT + 5, "1-SHOT");
                    const bool os = s.ch[c].oneshot;
                    const ImVec2 bp = ImGui::GetCursorScreenPos();
                    ImGui::SetCursorScreenPos(ImVec2(bp.x, bp.y + 0.5f * (kd - fh) + 2.0f));
                    if (os) { push_btn(TC(MIX_RANGE)); }
                    if (ImGui::Button("1-SHOT##os", ImVec2(std::max(kd, ImGui::CalcTextSize("1-SHOT").x + 8.0f), fh))) s.set_oneshot(c, !os);
                    if (os) ImGui::PopStyleColor(2);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("One-shot keys (for sound effects and a soundboard): letting go of a key does not stop its sound: a sound that does not loop plays to its end, whatever the instrument's release is. A sound that loops ends as usual when the key goes up, so nothing can hang.\nAll soundfont engines and the Sampler. Saved in projects and channel presets; the panic key (Esc) stops everything.");
                }
                {   // portamento (CC 65) on / off, then its glide time (CC 5)
                    const bool po = g_ch_porta[c].load();
                    auto porta_cycle = [&] {                                                                // off > Porta > Legato > off
                        if (!po) { s.set_portalegato(c, false);  s.set_porta(c, true); }
                        else if (!g_ch_porta_legato[c].load()) s.set_portalegato(c, true);
                        else { s.set_porta(c, false);  s.set_portalegato(c, false); }
                    };
                    const bool leg = g_ch_porta_legato[c].load();
                    cellpos(SND_COUNT + 2, "PORTA");                                                    // (always this label: the cell must not move when the mode changes; Legato has its own icon)
                    const ImVec2 bp = ImGui::GetCursorScreenPos();
                    ImGui::SetCursorScreenPos(ImVec2(bp.x, bp.y + 0.5f * (kd - fh) + 2.0f));
                    const Icon po_ic = po && leg ? IC_LEGATO : IC_PORTA;                                   // the icon of the mode shown (a note sliding up to another; with a slur over it in Legato mode)
                    if (icon_available(po_ic)) {                                                           // text ("Porta", "Legato") when the icon file of that mode is missing
                        if (IconSized("##po", po_ic, ImVec2(kd, fh), po, TC(MIX_RANGE))) porta_cycle();
                    } else {
                        if (po) { push_btn(TC(MIX_RANGE)); }
                        if (ImGui::Button(po && leg ? "Legato##po" : "Porta##po", ImVec2(std::max(kd, ImGui::CalcTextSize("Legato").x + 8.0f), fh))) porta_cycle();
                        if (po) ImGui::PopStyleColor(2);
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Portamento (CC 65): a new note slides from the last note of this channel instead of jumping (both soundfont engines and the Sampler).\nClick: off > Porta (every note slides in, with its own attack) > Legato (slur icon, MIDI CC 68) > off.\nLegato: only a key pressed while the last one is still held slides: the same note, no new attack. Let the newest key go while an older one is still down and the note slides back to it.");
                    cellpos(SND_COUNT + 3, "GLIDE");
                    int pt = g_ch_portatime[c].load();
                    float ptf = (float)pt;
                    const float psec = porta_seconds(pt);
                    if (psec < 1.0f) std::snprintf(txt, sizeof txt, "%.0fms", psec * 1000.0f); else std::snprintf(txt, sizeof txt, "%.1fs", psec);
                    if (Knob("##pt", "GLIDE", &ptf, 0.0f, 127.0f, 64.0f, txt, kd, false, 1.0f)) s.set_portatime(c, (int)std::lround(ptf));
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Glide time (CC 5): how long the slide takes, 10 ms to 3 s, the same for a small or a big step.\nDouble-click to reset.");
                }
            }
            ImGui::EndChild();
        }
    };
    if (kn_p) draw_panels();
    auto draw_side_box = [&]() {                                                                 // small window: the box beside the Rec / Pads strip
        const float wpx = gs.WindowPadding.x, wpy = gs.WindowPadding.y;
        const float title = lh + 3.0f * wpy + 2.0f, iw = rcol_w - 2.0f * wpx;
        const ImGuiWindowFlags nf = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
        if (s_other < NA) {
            const int a = s_other;
            arec::Chan& ac = arec::g_chan[a];
            const bool armed = ac.armed, recording = arec::recording() && armed;
            const float bh = std::clamp((vh - title - 4.0f - 2.0f * NUM_AUX) / (NUM_AUX + 2), lh + 4.0f, 34.0f);   // the send, EQ and Monitor bars: as tall as the room allows
            const float content_h = (NUM_AUX + 2) * bh + 2.0f * NUM_AUX;
            const float box_h = std::min(vh, title + content_h);
            if (begin_fixed_child("##mixrec", ImVec2(rcol_w, box_h), ImGuiChildFlags_Borders, nf)) {
                ImGui::PushID(1000 + a);
                ImGui::TextDisabled("Rec %d settings", a + 1);
                const ImVec2 org = ImGui::GetCursorScreenPos();
                const float sw = std::clamp(std::floor(iw * 0.4f), 90.0f, 160.0f), lw = iw - sw - gs.ItemSpacing.x;
                const float f = std::clamp((content_h * 0.5f - lh - 3.0f) / pkd, 1.0f, std::max(1.0f, std::min(1.6f, (lw * 0.5f - 6.0f) / pkd)));
                const float kd2 = std::floor(pkd * f);
                char txt[16];
                {   // balance
                    float bal = ac.balance * 100.0f;
                    if (std::fabs(bal) < 0.5f) std::snprintf(txt, sizeof txt, "C"); else std::snprintf(txt, sizeof txt, "%c%.0f", bal < 0 ? 'L' : 'R', std::fabs(bal));
                    ImGui::SetCursorScreenPos(ImVec2(std::floor(org.x + lw * 0.25f - std::max(kd2, ImGui::CalcTextSize("BAL").x) * 0.5f), org.y));
                    if (Knob("##abal", "BAL", &bal, -100.0f, 100.0f, 0.0f, txt, kd2, true, 1.0f)) { ac.balance = bal / 100.0f;  audio_chan_mix(a, ac.level, ac.balance, ac.mute); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Balance of Rec %d: L = left, C = centre, R = right.\nDouble-click to centre.", a + 1);
                }
                {   // the input gain
                    const bool bnc = arec::input_name(a) == arec::BOUNCE_INPUT;
                    float gdb = arec::gain_db(a);
                    if (std::fabs(gdb) < 0.05f) std::snprintf(txt, sizeof txt, "0"); else if (std::fabs(gdb - std::round(gdb)) < 0.05f) std::snprintf(txt, sizeof txt, "%+.0f", gdb); else std::snprintf(txt, sizeof txt, "%+.1f", gdb);
                    ImGui::SetCursorScreenPos(ImVec2(std::floor(org.x + lw * 0.75f - std::max(kd2, ImGui::CalcTextSize("GAIN").x) * 0.5f), org.y));
                    ImGui::BeginDisabled(bnc);
                    if (Knob("##again", "GAIN", &gdb, arec::GAIN_DB_MIN, arec::GAIN_DB_MAX, 0.0f, txt, kd2, false, 0.5f)) arec::set_gain_db(a, gdb);
                    ImGui::EndDisabled();
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip(bnc ? "The bounce input records the program's output as it is: no input gain."
                                              : "Input gain of Rec %d in dB (-12..+36): a boost for a microphone that records quiet.\nIt is in the meter and in what is recorded, so set it while the channel is armed, watching the meter.", a + 1);
                }
                const float ay = org.y + kd2 + lh + 3.0f + 6.0f;
                const float ah = std::clamp(content_h - (ay - org.y) - lh - 8.0f, fh, 34.0f);
                ImGui::SetCursorScreenPos(ImVec2(org.x + 2.0f, ay));
                ImGui::BeginDisabled(arec::recording());
                if (armed) { push_btn(TC(REC_ON)); }
                if (ImGui::Button("Arm##arm", ImVec2(lw - 4.0f, ah))) {
                    std::string e;
                    if (!arec::arm(a, !armed, e)) ui_toast(e, true);
                }
                if (armed) ImGui::PopStyleColor(2);
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(armed ? "Armed: the input is open and records when you press Rec (not while the loop is on). Click to close it."
                                            : "Open the input of Rec %d. While it is armed, Rec records it together with the MIDI recording.", a + 1);
                {   // takes
                    char tk[24];
                    if (recording) std::snprintf(tk, sizeof tk, "recording");
                    else if (arec::loading() && armed) std::snprintf(tk, sizeof tk, "loading...");
                    else std::snprintf(tk, sizeof tk, "%d take%s", (int)ac.takes.size(), ac.takes.size() == 1 ? "" : "s");
                    const float tw = ImGui::CalcTextSize(tk).x;
                    ImGui::GetWindowDrawList()->AddText(ImVec2(std::floor(org.x + (lw - tw) * 0.5f), ay + ah + 4.0f), recording ? TC(REC_ON) : TC(MIX_DB_TEXT), tk);
                }
                float sy = org.y;
                draw_rec_sends(a, org.x + lw + gs.ItemSpacing.x, sy, sw, bh);
                ImGui::PopID();
            }
            ImGui::EndChild();
        } else {                                                                                 // Pads: the recorded hits and their Undo / Redo / Clear
            const bool stopped = !g_transport_running.load();
            const float bh = std::clamp(vh - title - lh - 14.0f, fh, 44.0f);
            const float box_h = title + lh + 8.0f + bh;
            if (begin_fixed_child("##mixpad", ImVec2(rcol_w, box_h), ImGuiChildFlags_Borders, nf)) {
                ImGui::PushID(2000);
                const size_t nh = s.pad_hits.size();
                ImGui::TextDisabled("Pads: %d hit%s recorded with the song", (int)nh, nh == 1 ? "" : "s");
                const ImVec2 org = ImGui::GetCursorScreenPos();
                const float bw = std::floor((iw - 2.0f * gs.ItemSpacing.x) / 3.0f);
                ImGui::SetCursorScreenPos(ImVec2(org.x, org.y + 4.0f));
                ImGui::BeginDisabled(!stopped || s.pad_undo_stack.empty());
                if (ImGui::Button("Undo##pu", ImVec2(bw, bh))) s.undo_pad_hits();
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Undo the last pad recording or clear (while the transport is stopped).");
                ImGui::SameLine();
                ImGui::BeginDisabled(!stopped || s.pad_redo_stack.empty());
                if (ImGui::Button("Redo##pu", ImVec2(bw, bh))) s.redo_pad_hits();
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Redo what Undo took back.");
                ImGui::SameLine();
                ImGui::BeginDisabled(!stopped || s.pad_hits.empty());
                if (ImGui::Button("Clear##pc", ImVec2(bw, bh))) s.clear_pad_hits();
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Delete every recorded pad hit (one undo step). The samples and the pads stay.");
                ImGui::PopID();
            }
            ImGui::EndChild();
        }
    };

    if (ImGui::BeginChild("##mixchans", ImVec2(chans_cw, vh), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {   // plain child: scrolls sideways, and up / down when a strip does not fit
        const ImVec2 org = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        // A strip that is scrolled out of view is not drawn at all (it is up to 100 knobs, 30k vertices for all of them). Not while the pointer is down
        // or a popup is open: a drag or a popup belongs to its strip.
        const bool keep_all = ImGui::IsAnyMouseDown() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        const float vis_l = dl->GetClipRectMin().x, vis_r = dl->GetClipRectMax().x;
        for (int c = 0; c < N; ++c) {
            if (compact ? c != cur : !keep_all && (org.x + c * strip_w + strip_w < vis_l || org.x + c * strip_w > vis_r)) continue;
            ImGui::PushID(c);
            const float x0 = strip_x(org.x, c), ix = x0 + pad, iw = strip_w - 2.0f * pad;
            const bool sel = c == s.channel;
            float y = org.y;
            dl->AddRectFilled(ImVec2(x0 + 1.0f, y), ImVec2(x0 + strip_w - 1.0f, y + SH), sel ? TC(MIX_STRIP_SEL) : TC(MIX_STRIP));
            if (sel) dl->AddRect(ImVec2(x0 + 1.0f, y), ImVec2(x0 + strip_w - 1.0f, y + SH), TC(MIX_STRIP_FRAME), 0.0f, 0, 2.0f);

            // header
            ImGui::SetCursorScreenPos(ImVec2(ix, y + pad));
            if (ImGui::InvisibleButton("##sel", ImVec2(iw, hdr_h))) s.select_channel(c);
            const bool hdr_hov = ImGui::IsItemHovered();
            if (hdr_hov) {
                if (s.ch[c].name.empty()) ImGui::SetTooltip("Select channel %d. Double-click or right-click to rename it.", c + 1);
                else ImGui::SetTooltip("Channel %d: %s\nClick to select, double-click or right-click to rename.", c + 1, s.ch[c].name.c_str());
            }
            channel_rename_popup(s, c, hdr_hov && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)));
            dl->AddRectFilled(ImVec2(ix, y + pad), ImVec2(ix + iw, y + pad + hdr_h), theme::chan(c, 0.9375f, ImGui::IsItemHovered() ? 0.72f : 0.62f));
            { char t[8]; std::snprintf(t, sizeof t, "%d", c + 1);  const std::string hn = slim && !s.ch[c].name.empty() ? std::string(t) + " " + s.ch[c].name : std::string(t);  centred(ix, iw, y + pad + (hdr_h - lh) * 0.5f, fit_text(hn, iw - 4.0f).c_str(), TC(MIX_HDR_TEXT)); }
            y += pad + hdr_h + gap;

            // instrument
            const int pr = s.ch[c].preset;
            {
                const std::string nm_s = fit_text(inst_label(s, c, true), iw - 10.0f - 2.0f);                        // "000 Piano 1": the program number dropped, the strip is narrow; too long: cut with "..."
                const char* nm = nm_s.c_str();
                ImGui::SetCursorScreenPos(ImVec2(ix, y));
                if (ImGui::InvisibleButton("##inst", ImVec2(iw, name_h))) ImGui::OpenPopup("##instp");
                const bool ih = ImGui::IsItemHovered();
                if (ih) ImGui::SetTooltip("Instrument of channel %d: click to change it (%s).", c + 1, inst_label(s, c).c_str());
                const float arrow_w = 10.0f;                                      // a small arrow on the right: this is a dropdown
                dl->PushClipRect(ImVec2(ix, y), ImVec2(ix + iw - arrow_w, y + name_h), true);
                const float tw = ImGui::CalcTextSize(nm).x, avail = iw - arrow_w;
                dl->AddText(ImVec2(tw < avail ? ix + (avail - tw) * 0.5f : ix, y + (name_h - lh) * 0.5f), ih ? TC(MIX_NAME) : TC(MIX_NAME_DIM), nm);
                dl->PopClipRect();
                const float ay = y + name_h * 0.5f, ax = ix + iw - 5.0f;
                draw_arrow(dl, ARROW_DOWN, ImVec2(ax, ay), 10.0f, ih ? TC(MIX_NAME) : TC(MIX_ARROW));
                instrument_popup(s, c);
            }
            y += name_h + gap;

            // pan
            if (!slim) {
                const bool mono = g_ch_mono[c].load();
                float pan = g_ch_pan[c].load() * 100.0f;
                char txt[16];
                if (std::fabs(pan) < 0.5f) std::snprintf(txt, sizeof txt, "C"); else std::snprintf(txt, sizeof txt, "%c%.0f", pan < 0 ? 'L' : 'R', std::fabs(pan));
                ImGui::SetCursorScreenPos(ImVec2(std::floor(x0 + (strip_w - knob_d) * 0.5f), y));
                ImGui::BeginDisabled(mono);
                if (Knob("##pan", "", &pan, -100.0f, 100.0f, 0.0f, txt, knob_d, true, 1.0f)) s.set_pan(c, pan / 100.0f);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(mono ? "Pan is ignored while Mono is on (channel %d)." : "Pan of channel %d: L = left, C = centre, R = right.\nDouble-click to centre.", c + 1);
                ImGui::EndDisabled();
            }
            if (!slim) y += pan_h + gap;

            // reverb / chorus sends (the effects themselves are in the Effects tab)
            if (!slim) draw_sends(c, ix, y, iw, send_h);
            if (!slim) y += gap;

            // the channel's knobs: two columns, two rows, GAIN on a row of its own, then Sustain / Mono
            if (!slim) {
                const Synth::ChannelCfg def{};
                const bool drum = s.is_drum_channel(c);
                char txt[16];
                const float cx0 = x0 + strip_w * 0.25f, cx1 = x0 + strip_w * 0.75f;
                auto place = [&](float cx, float row_y, const char* label) {            // put the cursor so a knob (or pad) with this label is centred on cx
                    const float w = std::max(kd, ImGui::CalcTextSize(label).x);
                    ImGui::SetCursorScreenPos(ImVec2(std::floor(cx - w * 0.5f), row_y));
                };
                const float r0 = y, r1 = y + kcell_h + 3.0f, rg = y + 2.0f * (kcell_h + 3.0f), r2 = y + knob_rows_h;        // rg: the GAIN knob, r2: the row of Sustain / Mono buttons


                // Sustain and Mono: side by side in a row of their own
                {
                    const float bw = std::floor((iw - 2.0f) * 0.5f);
                    bool sus = s.sustain_active(c), mono = g_ch_mono[c].load();
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f, gs.FramePadding.y));
                    ImGui::SetCursorScreenPos(ImVec2(ix, r2));
                    const bool sus_ico = icon_available(IC_SUSTAIN), mono_ico = icon_available(IC_MONO);
                    if (sus && !sus_ico) { push_btn(TC(MIX_SUSTAIN)); }
                    if (sus_ico ? IconSized("##sus", IC_SUSTAIN, ImVec2(bw, fh), sus, TC(MIX_SUSTAIN)) : ImGui::Button("Sus##sus", ImVec2(bw, fh))) s.set_sustain(c, !s.ch[c].sustain);
                    if (sus && !sus_ico) ImGui::PopStyleColor(2);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sustain: pedal of channel %d: released keys keep ringing until it goes off.\nClick to latch it on / off (the Space key is the pedal for the selected channel).", c + 1);
                    ImGui::SetCursorScreenPos(ImVec2(ix + bw + 2.0f, r2));
                    if (mono && !mono_ico) { push_btn(TC(MIX_MONO)); }
                    if (mono_ico ? IconSized("##mono", IC_MONO, ImVec2(bw, fh), mono, TC(MIX_MONO)) : ImGui::Button("Mono##mono", ImVec2(bw, fh))) s.set_mono(c, !mono);
                    if (mono && !mono_ico) ImGui::PopStyleColor(2);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mono: both speakers get the same signal from channel %d (pan is ignored).\nOff = stereo: pan places it between left and right.", c + 1);
                    ImGui::PopStyleVar();
                }

                // the bend / mod pad: a row of its own, as wide as the strip allows
                y += knob_rows_h + fh + 3.0f + 4.0f;
                ImGui::SetCursorScreenPos(ImVec2(ix + std::floor((iw - pad_sz) * 0.5f), y));
                ImGui::BeginDisabled(drum);
                float bend = g_ch_bend[c].load(), mod = g_ch_mod[c].load();           // live values: the pad follows the song while it plays
                if (BendModControl("##bm", "BEND / MOD", g_prefs.bm_type, &bend, &mod, pad_sz, bend_lock[c])) { s.set_bend(c, bend);  s.set_mod(c, mod); }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(drum ? "Drum kits have no pitch bend or modulation."
                                           : "Pitch bend (springs back to the middle when released, unless Lock is on) and modulation = vibrato (stays where you leave it).\nBend %+.2f of the range, modulation %.0f%%.\nDouble-click: reset. The layout can be changed in Settings > Mixer.",
                                      bend, mod * 100.0f);
                ImGui::EndDisabled();
                y += pad_row_h;

                // bend lock: hold the bend without holding the mouse (it can still be moved while locked)
                ImGui::BeginDisabled(drum);
                ImGui::SetCursorScreenPos(ImVec2(ix, y));
                const bool lk = bend_lock[c];
                if (lk) { push_btn(TC(MIX_RANGE)); }
                if (ImGui::Button("Bend lock##bl", ImVec2(iw, lh + 4.0f))) {
                    bend_lock[c] = !lk;
                    if (lk) s.set_bend(c, 0.0f);                                  // unlocked: the bend springs back now
                }
                if (lk) ImGui::PopStyleColor(2);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(drum ? "Drum kits have no pitch bend." : "Bend lock of channel %d: on = the pitch bend stays where you leave it, so you can play with both hands.\nIt can still be moved while locked (drag, or double-click to centre). Switching it off lets the bend spring back.", c + 1);
                ImGui::EndDisabled();
                y += lock_h;


            }

            // fader + meter
            {
                float vol = g_ch_vol[c].load();                                       // what sounds now: it follows the song while it plays
                const float vol0 = vol;
                if (mixer_fader("##vol", ImVec2(ix, y), iw, fader_h, &vol, Synth::ChannelCfg().volume, fader_pos, 5, g_level[c][0].load(), g_level[c][1].load(), FADER_DB_LABELS)) {
                    s.set_volume(c, vol);  link_follow(s, c, vol0, vol);
                }
                if (ImGui::IsItemHovered()) {
                    char t[16]; vol_db_text(vol, t, sizeof t, 1);
                    ImGui::SetTooltip("Channel %d volume: %s dB (0 dB = full, the same scale as the master).\nDrag, wheel (Shift = fine), double-click = 0 dB.", c + 1, t);
                }
            }
            y += fader_h + gap;

            // dB
            { char t[16]; vol_db_text(g_ch_vol[c].load(), t, sizeof t, 1); centred(ix, iw, y, t, TC(MIX_DB_TEXT)); }
            y += db_h + gap;
            link_button(c, ix, y, iw, lnk_h);  y += lnk_h + gap;

            // Mute / Solo
            {
                const float bw = std::floor((iw - 2.0f) * 0.5f);
                bool m = s.ch[c].muted, so = s.ch[c].solo;
                ImGui::SetCursorScreenPos(ImVec2(ix, y));
                const bool ico = icon_available(IC_CH_MUTE) && icon_available(IC_CH_SOLO);
                if (m && !ico) { push_btn(TC(CH_MUTE)); }
                if (ico ? IconSized("##m", IC_CH_MUTE, ImVec2(bw, ms_h), m, TC(CH_MUTE)) : ImGui::Button("M##m", ImVec2(bw, ms_h))) s.set_muted(c, !m);
                if (m && !ico) ImGui::PopStyleColor(2);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mute channel %d: silent, but it still plays along.", c + 1);
                ImGui::SetCursorScreenPos(ImVec2(ix + bw + 2.0f, y));
                if (so && !ico) { push_btn(TC(CH_SOLO)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.05f, 0.05f, 0.05f, 1)); }
                if (ico ? IconSized("##s", IC_CH_SOLO, ImVec2(bw, ms_h), so, TC(CH_SOLO)) : ImGui::Button("S##s", ImVec2(bw, ms_h))) s.set_solo(c, !so);
                if (so && !ico) ImGui::PopStyleColor(3);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Solo channel %d: while any channel is soloed, only the soloed ones are heard.", c + 1);
            }
            ImGui::PopID();
        }

        // ---- the audio channels Rec 1 and Rec 2: input, balance, arm, level, mute (their takes play with the song)
        for (int a = 0; a < NA; ++a) {
            { const float rx = strip_x(org.x, N + a);  if (compact ? N + a != cur : !keep_all && (rx + strip_w < vis_l || rx > vis_r)) continue; }
            ImGui::PushID(1000 + a);
            arec::Chan& ac = arec::g_chan[a];
            const float x0 = strip_x(org.x, N + a), ix = x0 + pad, iw = strip_w - 2.0f * pad;
            const bool armed = ac.armed, recording = arec::recording() && armed;
            float y = org.y;
            dl->AddRectFilled(ImVec2(x0 + 1.0f, y), ImVec2(x0 + strip_w - 1.0f, y + SH), TC(MIX_STRIP));

            // header: dark red, lit while armed (right-click: delete the takes)
            ImGui::SetCursorScreenPos(ImVec2(ix, y + pad));
            ImGui::InvisibleButton("##ah", ImVec2(iw, hdr_h));
            const bool ahov = ImGui::IsItemHovered();
            if (ahov) ImGui::SetTooltip("Audio channel Rec %d: records an input together with the MIDI recording.\nTakes: %d. Right-click: delete the takes of this channel.", a + 1, (int)ac.takes.size());
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !g_transport_running.load() && !ac.takes.empty()) ImGui::OpenPopup("##atk");
            if (ImGui::BeginPopup("##atk")) {
                char t[64];
                std::snprintf(t, sizeof t, "Delete %d take%s of Rec %d", (int)ac.takes.size(), ac.takes.size() == 1 ? "" : "s", a + 1);
                if (ImGui::MenuItem(t)) arec::delete_takes(a);
                ImGui::TextDisabled("The .wav files stay in the samples folder.");
                ImGui::EndPopup();
            }
            dl->AddRectFilled(ImVec2(ix, y + pad), ImVec2(ix + iw, y + pad + hdr_h), armed ? TC(REC_ON) : TC(REC_OFF));
            { char t[16]; std::snprintf(t, sizeof t, "Rec %d", a + 1); centred(ix, iw, y + pad + (hdr_h - lh) * 0.5f, t, TC(MIX_HDR_TEXT)); }
            y += pad + hdr_h + gap;

            // input: the name of the device, click to pick another
            {
                const std::string cur = arec::input_name(a);
                const std::string curlab = arec::input_label(cur);
                const bool is_app_cur = arec::is_app_name(cur);
                const char* nm = curlab.c_str();
                ImGui::SetCursorScreenPos(ImVec2(ix, y));
                if (ImGui::InvisibleButton("##ain", ImVec2(iw, name_h))) { arec::devices(true);  arec::programs(true);  ImGui::OpenPopup("##ainp"); }
                const bool ih = ImGui::IsItemHovered();
                if (ih) ImGui::SetTooltip("Input of Rec %d: %s.\nClick to change it.", a + 1, cur.empty() ? "the system's default input" : curlab.c_str());
                const float arrow_w = 10.0f;
                dl->PushClipRect(ImVec2(ix, y), ImVec2(ix + iw - arrow_w, y + name_h), true);
                const float tw = ImGui::CalcTextSize(nm).x, avail = iw - arrow_w;
                dl->AddText(ImVec2(tw < avail ? ix + (avail - tw) * 0.5f : ix, y + (name_h - lh) * 0.5f), ih ? TC(MIX_NAME) : TC(MIX_NAME_DIM), nm);
                dl->PopClipRect();
                const float ay = y + name_h * 0.5f, ax = ix + iw - 5.0f;
                draw_arrow(dl, ARROW_DOWN, ImVec2(ax, ay), 10.0f, ih ? TC(MIX_NAME) : TC(MIX_ARROW));
                if (ImGui::BeginPopup("##ainp")) {
                    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
                    ImGui::TextDisabled("Input of Rec %d", a + 1);
                    if (ImGui::Selectable("Default input", cur.empty())) arec::set_input(a, "");
                    if (ImGui::Selectable("Program output (bounce)", cur == arec::BOUNCE_INPUT)) arec::set_input(a, arec::BOUNCE_INPUT);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Records what the program plays: the song with its effects, the other takes and the pads,\nafter the master volume and the limiter (not the metronome). Arm, press Rec, and play.");
                    for (const CaptureDevice& d : arec::devices()) {
                        const std::string lab = d.name + (d.is_monitor ? "  (sound of an output)" : "");
                        if (ImGui::Selectable(lab.c_str(), d.name == cur)) arec::set_input(a, d.name);
                    }
                    if (arec::devices().empty()) ImGui::TextDisabled("No audio input found.");
                    ImGui::SeparatorText("Sound of one application");
                    for (const CaptureProgram& pr : arec::programs()) {
                        const std::string nm2 = std::string(arec::APP_INPUT_PREFIX) + pr.key;
                        if (ImGui::Selectable((pr.label + (!pr.present ? "  (not playing now)" : pr.playing ? "" : "  (paused)")).c_str(), cur == nm2)) arec::set_input(a, nm2);
                    }
                    if (is_app_cur) {
                        ImGui::TextDisabled("Chosen: %s", arec::input_label(cur).c_str());
                    }
                    if (std::none_of(arec::programs().begin(), arec::programs().end(), [](const CaptureProgram& q) { return q.present; })) {
                        if (!arec::programs_why().empty()) { ImGui::PushTextWrapPos(300.0f);  ImGui::TextDisabled("%s", arec::programs_why().c_str());  ImGui::PopTextWrapPos(); }
                        else ImGui::TextDisabled("No application is playing sound now (start it, then reopen this list).");
                    }
                    ImGui::EndPopup();
                }
            }
            y += name_h + gap;

            // balance (the take is stereo: this moves it between left and right)
            if (!slimr) {
                float bal = ac.balance * 100.0f;
                char txt[16];
                if (std::fabs(bal) < 0.5f) std::snprintf(txt, sizeof txt, "C"); else std::snprintf(txt, sizeof txt, "%c%.0f", bal < 0 ? 'L' : 'R', std::fabs(bal));
                ImGui::SetCursorScreenPos(ImVec2(std::floor(x0 + (strip_w - knob_d) * 0.5f), y));
                if (Knob("##abal", "", &bal, -100.0f, 100.0f, 0.0f, txt, knob_d, true, 1.0f)) { ac.balance = bal / 100.0f;  audio_chan_mix(a, ac.level, ac.balance, ac.mute); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Balance of Rec %d: L = left, C = centre, R = right.\nDouble-click to centre.", a + 1);
            }
            if (!slimr) y += pan_h + gap;

            // GAIN: the input gain, a boost for a quiet microphone (it is in the meter and in what is recorded; the bounce input has none)
            if (!slimr) {
                const bool bnc = arec::input_name(a) == arec::BOUNCE_INPUT;
                float gdb = arec::gain_db(a);
                char txt[16];
                if (std::fabs(gdb) < 0.05f) std::snprintf(txt, sizeof txt, "0"); else if (std::fabs(gdb - std::round(gdb)) < 0.05f) std::snprintf(txt, sizeof txt, "%+.0f", gdb); else std::snprintf(txt, sizeof txt, "%+.1f", gdb);
                ImGui::SetCursorScreenPos(ImVec2(std::floor(x0 + (strip_w - std::max(kd, ImGui::CalcTextSize("GAIN").x)) * 0.5f), y));
                ImGui::BeginDisabled(bnc);
                if (Knob("##again", "GAIN", &gdb, arec::GAIN_DB_MIN, arec::GAIN_DB_MAX, 0.0f, txt, kd, false, 0.5f)) arec::set_gain_db(a, gdb);
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(bnc ? "The bounce input records the program's output as it is: no input gain."
                                          : "Input gain of Rec %d in dB (-12..+36): a boost for a microphone that records quiet.\nIt is in the meter and in what is recorded, so set it while the channel is armed, watching the meter\n(the loudest peaks should come near the top without going over it).\nA recorded take can't be changed this way: use the level for that.\nDouble-click = 0 dB.", a + 1);
            }
            if (!slimr) y += kcell_h + 3.0f + gap;

            // takes
            if (!slimr) {
                char t[24];
                if (recording) std::snprintf(t, sizeof t, "recording");
                else if (arec::loading() && armed) std::snprintf(t, sizeof t, "loading...");
                else std::snprintf(t, sizeof t, "%d take%s", (int)ac.takes.size(), ac.takes.size() == 1 ? "" : "s");
                centred(ix, iw, y, t, recording ? TC(REC_ON) : TC(MIX_DB_TEXT));
            }
            if (!slimr) y += db_h + gap;

            // arm
            if (!slimr) {
                ImGui::SetCursorScreenPos(ImVec2(ix, y));
                ImGui::BeginDisabled(arec::recording());
                if (armed) { push_btn(TC(REC_ON)); }
                if (ImGui::Button("Arm##arm", ImVec2(iw, ms_h))) {
                    std::string e;
                    if (!arec::arm(a, !armed, e)) ui_toast(e, true);
                }
                if (armed) ImGui::PopStyleColor(2);
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(armed ? "Armed: the input is open and records when you press Rec (not while the loop is on). Click to close it."
                                            : "Open the input of Rec %d. While it is armed, Rec records it together with the MIDI recording.", a + 1);
            }
            if (!slimr) y += ms_h + gap;

            // sends and the equalizer of the takes (the effects themselves are in the Effects tab)
            if (!slimr) draw_rec_sends(a, ix, y, iw, send_h);
            if (!slimr) y += gap;

            // fader + meter: the input level while armed (to set the microphone), the take's level otherwise
            const float afixed = compact ? fixed_h : rec_fixed;
            const float afader_h = std::max(60.0f, SH - afixed);
            {
                float vol = std::min(1.0f, ac.level);
                const float lv = armed ? arec::peak(a, 0) : g_audio_level[a][0].load(), rv = armed ? arec::peak(a, 1) : g_audio_level[a][1].load();
                const float vol0 = vol;
                if (mixer_fader("##avol", ImVec2(ix, y), iw, afader_h, &vol, 1.0f, fader_pos, 5, lv, rv, FADER_DB_LABELS)) { ac.level = vol;  audio_chan_mix(a, ac.level, ac.balance, ac.mute);  link_follow(s, N + a, vol0, vol); }
                if (ImGui::IsItemHovered()) {
                    char t[16]; vol_db_text(ac.level, t, sizeof t, 1);
                    ImGui::SetTooltip("Rec %d level: %s dB (the same scale as the channels).\nIt sets how loud the takes play; it does not change what is recorded.\nThe meter shows the input while the channel is armed.", a + 1, t);
                }
            }
            y += afader_h + gap;
            { char t[16]; vol_db_text(ac.level, t, sizeof t, 1); centred(ix, iw, y, t, TC(MIX_DB_TEXT)); }
            y += db_h + gap;
            link_button(N + a, ix, y, iw, lnk_h);  y += lnk_h + gap;

            // mute / solo (the solo is shared with the 16 channels)
            {
                const float bw = std::floor((iw - 2.0f) * 0.5f);
                const bool m = ac.mute, so = ac.solo, ico = icon_available(IC_CH_MUTE) && icon_available(IC_CH_SOLO);
                ImGui::SetCursorScreenPos(ImVec2(ix, y));
                if (m && !ico) { push_btn(TC(CH_MUTE)); }
                if (ico ? IconSized("##am", IC_CH_MUTE, ImVec2(bw, ms_h), m, TC(CH_MUTE)) : ImGui::Button("M##am", ImVec2(bw, ms_h))) { ac.mute = !m;  audio_chan_mix(a, ac.level, ac.balance, ac.mute); }
                if (m && !ico) ImGui::PopStyleColor(2);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mute the takes of Rec %d: silent, but they still play along.", a + 1);
                ImGui::SetCursorScreenPos(ImVec2(ix + bw + 2.0f, y));
                if (so && !ico) { push_btn(TC(CH_SOLO)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.05f, 0.05f, 0.05f, 1)); }
                if (ico ? IconSized("##as", IC_CH_SOLO, ImVec2(bw, ms_h), so, TC(CH_SOLO)) : ImGui::Button("S##as", ImVec2(bw, ms_h))) arec::set_solo(a, !so);
                if (so && !ico) ImGui::PopStyleColor(3);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Solo Rec %d: while anything is soloed (a channel or Rec 1 / Rec 2), only the soloed ones are heard.", a + 1);
            }
            ImGui::PopID();
        }

        // ---- the Pads strip: the sample pads' level, mute and solo; the hits recorded with the song (Undo / Redo / Clear work while the transport is stopped)
        {
            const float rx = strip_x(org.x, N + NA);
            if (compact ? cur == N + NA : keep_all || !(rx + strip_w < vis_l || rx > vis_r)) {
                ImGui::PushID(2000);
                const float x0 = rx, ix = x0 + pad, iw = strip_w - 2.0f * pad;
                const bool stopped = !g_transport_running.load();
                float y = org.y;
                dl->AddRectFilled(ImVec2(x0 + 1.0f, y), ImVec2(x0 + strip_w - 1.0f, y + SH), TC(MIX_STRIP));
                ImGui::SetCursorScreenPos(ImVec2(ix, y + pad));
                ImGui::InvisibleButton("##ph", ImVec2(iw, hdr_h));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pads: the sample pads you play while recording are recorded here and play with the song.\nThe fader, mute and solo work on every sample pad (also the ones you play live).\nEach pad's own sends are set in the Pads tab.");
                dl->AddRectFilled(ImVec2(ix, y + pad), ImVec2(ix + iw, y + pad + hdr_h), arec::recording() ? TC(REC_ON) : TC(REC_OFF));
                centred(ix, iw, y + pad + (hdr_h - lh) * 0.5f, "Pads", TC(MIX_HDR_TEXT));
                y += pad + hdr_h + gap;
                if (!slimr) {
                { char t[24]; const size_t nh = s.pad_hits.size(); std::snprintf(t, sizeof t, "%d hit%s", (int)nh, nh == 1 ? "" : "s");  centred(ix, iw, y, t, TC(MIX_DB_TEXT)); }
                y += db_h + gap;
                const float hw = std::floor((iw - 2.0f) * 0.5f);
                ImGui::SetCursorScreenPos(ImVec2(ix, y));
                ImGui::BeginDisabled(!stopped || s.pad_undo_stack.empty());
                if (ImGui::Button("Undo##pu", ImVec2(hw, ms_h))) s.undo_pad_hits();
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Undo the last pad recording or clear (while the transport is stopped).");
                ImGui::SetCursorScreenPos(ImVec2(ix + hw + 2.0f, y));
                ImGui::BeginDisabled(!stopped || s.pad_redo_stack.empty());
                if (ImGui::Button("Redo##pu", ImVec2(hw, ms_h))) s.redo_pad_hits();
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Redo what Undo took back.");
                y += ms_h + gap;
                ImGui::SetCursorScreenPos(ImVec2(ix, y));
                ImGui::BeginDisabled(!stopped || s.pad_hits.empty());
                if (ImGui::Button("Clear##pc", ImVec2(iw, ms_h))) s.clear_pad_hits();
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Delete every recorded pad hit (one undo step). The samples and the pads stay.");
                y += ms_h + gap;

                }
                const float pfixed = compact ? 2.0f * pad + hdr_h + db_h + lnk_h + ms_h + 5.0f * gap : 2.0f * pad + hdr_h + db_h + 3.0f * ms_h + db_h + lnk_h + ms_h + 10.0f * gap;
                const float pfader_h = std::max(60.0f, SH - pfixed);
                {
                    float vol = g_pad_level.load();
                    const float vol0 = vol;
                    if (mixer_fader("##pvol", ImVec2(ix, y), iw, pfader_h, &vol, 1.0f, fader_pos, 5, audio_pad_peak(0), audio_pad_peak(1), FADER_DB_LABELS)) { g_pad_level = vol;  link_follow(s, N + NA, vol0, vol); }
                    if (ImGui::IsItemHovered()) { char t[16]; vol_db_text(g_pad_level.load(), t, sizeof t, 1);  ImGui::SetTooltip("Pads level: %s dB (the same scale as the channels).\nIt sets how loud every sample pad plays, the recorded hits and the ones you play live.", t); }
                }
                y += pfader_h + gap;
                { char t[16]; vol_db_text(g_pad_level.load(), t, sizeof t, 1);  centred(ix, iw, y, t, TC(MIX_DB_TEXT)); }
                y += db_h + gap;
                link_button(N + NA, ix, y, iw, lnk_h);  y += lnk_h + gap;
                {
                    const float bw = std::floor((iw - 2.0f) * 0.5f);
                    const bool m = g_pad_mute.load(), so = g_pad_solo.load(), ico = icon_available(IC_CH_MUTE) && icon_available(IC_CH_SOLO);
                    ImGui::SetCursorScreenPos(ImVec2(ix, y));
                    if (m && !ico) { push_btn(TC(CH_MUTE)); }
                    if (ico ? IconSized("##pm", IC_CH_MUTE, ImVec2(bw, ms_h), m, TC(CH_MUTE)) : ImGui::Button("M##pm", ImVec2(bw, ms_h))) g_pad_mute = !m;
                    if (m && !ico) ImGui::PopStyleColor(2);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mute the pads: silent, but the recorded hits still play along.");
                    ImGui::SetCursorScreenPos(ImVec2(ix + bw + 2.0f, y));
                    if (so && !ico) { push_btn(TC(CH_SOLO)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.05f, 0.05f, 0.05f, 1)); }
                    if (ico ? IconSized("##ps", IC_CH_SOLO, ImVec2(bw, ms_h), so, TC(CH_SOLO)) : ImGui::Button("S##ps", ImVec2(bw, ms_h))) g_pad_solo = !so;
                    if (so && !ico) ImGui::PopStyleColor(3);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Solo the pads: while anything is soloed (a channel, Rec 1 / Rec 2 or the pads), only the soloed ones are heard.");
                }
                ImGui::PopID();
            }
        }
        ImGui::SetCursorScreenPos(ImVec2(org.x, org.y + SH));
        ImGui::Dummy(ImVec2(compact ? 0.0f : strip_w * NSTRIP + asep, 0.0f));                       // the scrollable width
    }
    ImGui::EndChild();
    if (compact && (slimr || kn)) {                                                              // small window: the boxes beside the slim strip (a channel: settings and sound; Rec / Pads: their one box, always)
        ImGui::SameLine();
        if (ImGui::BeginChild("##mixright", ImVec2(rcol_w, vh), ImGuiChildFlags_None, ImGuiWindowFlags_None)) { if (slimr) draw_side_box(); else draw_panels(); }
        ImGui::EndChild();
    }
    ImGui::EndGroup();
}
