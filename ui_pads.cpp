#include "ui_internal.h"

static std::vector<std::string> g_preset_names;                       // the pads presets listed in the Presets box (refreshed when it opens)

void draw_pads_tab(Synth& s) {
    ImGuiIO& io = ImGui::GetIO();
    const ImGuiStyle& gs = ImGui::GetStyle();
    PadSet& ps = s.pads;
    static int edit_idx = 0;
    g_pads_frame = ImGui::GetFrameCount();
    ImVec2 pad_min[PAD_COUNT], pad_max[PAD_COUNT];                         // where each pad is drawn now (for a dropped file)

    const TbWrap tb;                                                       // the rows wrap (see TbWrap)
    if (icon_available(IC_NUMPAD)) { if (IconButton("numpadon", IC_NUMPAD, "Numpad pads on", ps.enabled, IM_COL32(120, 200, 255, 255))) ps.enabled = !ps.enabled; }
    else ImGui::Checkbox("Numpad pads on", &ps.enabled);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Numpad 1-9 play the pads of the current bank, Numpad 0 switches to the next bank.\nTurn off to leave the Numpad free.");
    tb.next(TbWrap::txt("Bank:"));
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Bank:");
    for (int b = 0; b < PAD_BANKS; ++b) {
        static const Icon BANK_ICONS[3] = { IC_BANK_A, IC_BANK_B, IC_BANK_C };
        const Icon bic = b < 3 ? BANK_ICONS[b] : IC_BANK_A;
        char bl[4] = { (char)('A' + b), 0, 0, 0 };
        tb.next(icon_btn_w(bic, "A"));
        char bid[16];  std::snprintf(bid, sizeof bid, "bank%d", b);
        if (IconButton(bid, bic, bl, ps.bank == b)) ps.bank = b;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bank %c", 'A' + b);
    }
    tb.next(TbWrap::txt("(Numpad 0: next bank)"));
    ImGui::TextDisabled("(Numpad 0: next bank)");

    // where the notes sound
    float row2_right = 0.0f;                                               // right edge of the last item of this row (a combo list changes "the last item")
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Notes sound on:");
    ImGui::SameLine();
    {
        const int now = s.pad_channel_now();
        char prev[120];
        if (ps.channel == -1)      std::snprintf(prev, sizeof prev, "Auto: channel %d", now + 1);
        else if (ps.channel == -2) std::snprintf(prev, sizeof prev, "Selected channel (%d)", s.channel + 1);
        else                       std::snprintf(prev, sizeof prev, "%s", ch_text(s, ps.channel).c_str());
        ImGui::SetNextItemWidth(220.0f);
        const bool padch_open = ImGui::BeginCombo("##padch", prev);
        row2_right = ImGui::GetItemRectMax().x;
        if (padch_open) {
            if (ImGui::Selectable("Auto (first drum kit, else channel 10)", ps.channel == -1)) ps.channel = -1;
            if (ImGui::Selectable("Selected channel", ps.channel == -2)) ps.channel = -2;
            for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
                const int p = s.ch[c].preset;
                const std::string item = ch_item(s, c, std::string(p < (int)s.preset_names.size() ? s.preset_names[p].c_str() : "?") + (s.is_drum_channel(c) ? "  (drum kit)" : ""));
                if (ImGui::Selectable(item.c_str(), ps.channel == c)) ps.channel = c;
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The channel the drum pads play on (and record onto). Auto picks the first channel that has a drum kit selected.");
        if (!s.is_drum_channel(now)) {
            char warn[48];  std::snprintf(warn, sizeof warn, "channel %d is not a drum kit", now + 1);
            tb.next(TbWrap::txt(warn), row2_right);
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "%s", warn);
            row2_right = ImGui::GetItemRectMax().x;
        }
    }
    tb.next(icon_btn_w(IC_RESET_PADS, "Reset pads"), row2_right);
    if (IconButton("resetpads", IC_RESET_PADS, "Reset pads")) {
        const bool en = ps.enabled; const int ch = ps.channel;  ps = PadSet();  ps.enabled = en;  ps.channel = ch;
        for (int slot = 0; slot < PAD_BANKS * PAD_COUNT; ++slot) audio_sample_ensure(slot, "");        // the samples are let go
        g_preset_current = "Default";
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Back to the General MIDI drum template and the three banks as they came (sample pads are emptied)."); 
    {
        bool any_outside = false;
        for (int b = 0; b < PAD_BANKS && !any_outside; ++b)
            for (int i = 0; i < PAD_COUNT; ++i) { const Pad& p = ps.pad[b][i]; if (p.type == PAD_SAMPLE && !p.path.empty() && !smpdir::inside(p.path)) { any_outside = true; break; } }
        tb.next(TbWrap::btn("Presets..."));
        if (ImGui::Button("Presets...")) { ImGui::OpenPopup("##padpresets");  g_preset_names = padpreset::list(); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pad presets: whole pad layouts kept in ~/AverageSynthSoftware/pads. Load one, or save the pads as they are now.\nImporting a package saves its pads here too.");
        if (ImGui::BeginPopup("##padpresets")) {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
            static PadSet before;  static bool have_before = false;       // the pads before the last load: "Undo load"
            auto load_set = [&](const PadSet& np, const std::string& label, int missing) {
                before = s.pads;  have_before = true;
                apply_pad_set(s, np);
                g_preset_current = label;
                ui_toast("Pads: " + label + (missing ? " (" + std::to_string(missing) + " sample file(s) not found)" : std::string()), missing > 0);
            };
            ImGui::TextDisabled("Load a preset (right-click: rename, save as file, delete)");
            if (ImGui::BeginChild("##presetlist", ImVec2(ImGui::CalcTextSize("A fairly long preset name here").x + 40.0f, std::min(12.0f, (float)g_preset_names.size() + 1.0f) * ImGui::GetFrameHeightWithSpacing()), ImGuiChildFlags_None)) {
                if (ImGui::Selectable("Default (General MIDI drums)", g_preset_current == "Default")) {
                    PadSet d;  load_set(d, "Default", 0);  ImGui::CloseCurrentPopup();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The pads as they came: the General MIDI drum template in banks A and B, the actions in bank C (the same as Reset pads).");
                std::string to_delete, to_rename_from, to_rename_to;
                for (const std::string& n : g_preset_names) {
                    if (ImGui::Selectable(n.c_str(), g_preset_current == n)) {
                        PadSet np;  int missing = 0;  std::string err;
                        if (padpreset::load(n, np, missing, err)) load_set(np, n, missing);
                        else ui_toast(err, true);
                        ImGui::CloseCurrentPopup();
                    }
                    if (ImGui::IsItemHovered()) {
                        int sp = 0, ms = 0;
                        if (padpreset::summary(n, sp, ms)) ImGui::SetTooltip("%d sample pad(s)%s", sp, ms ? (", " + std::to_string(ms) + " file(s) not found").c_str() : "");
                    }
                    if (ImGui::BeginPopupContextItem(("##pd" + n).c_str())) {
                        static char rn[80];
                        if (ImGui::IsWindowAppearing()) { std::snprintf(rn, sizeof rn, "%s", n.c_str());  ImGui::SetKeyboardFocusHere(); }
                        ImGui::SetNextItemWidth(180.0f);
                        const bool enter = ImGui::InputText("##rename", rn, sizeof rn, ImGuiInputTextFlags_EnterReturnsTrue);
                        ImGui::SameLine();
                        if (ImGui::Button("Rename") || enter) { to_rename_from = n;  to_rename_to = rn;  ImGui::CloseCurrentPopup(); }
                        if (ImGui::MenuItem("Save as file...")) { g_pads_export_name = n;  open_browser(fb_pads_save, "Save pads preset as a file", padpreset::EXT, g_pads_io_dir.empty() ? project_dir() : g_pads_io_dir, n + padpreset::EXT);  ImGui::CloseCurrentPopup(); }
                        if (ImGui::MenuItem("Delete preset")) to_delete = n;
                        ImGui::EndPopup();
                    }
                }
                if (!to_delete.empty()) { padpreset::remove(to_delete);  if (g_preset_current == to_delete) g_preset_current.clear();  g_preset_names = padpreset::list(); }
                if (!to_rename_from.empty()) {
                    std::string err;
                    if (padpreset::rename(to_rename_from, to_rename_to, err)) {
                        if (g_preset_current == to_rename_from) g_preset_current = padpreset::clean_name(to_rename_to);
                        g_preset_names = padpreset::list();
                    } else ui_toast(err, true);
                }
            }
            ImGui::EndChild();
            if (ImGui::Button("Open file...")) { open_browser(fb_pads_open, "Open a pads preset file", padpreset::EXT, g_pads_io_dir.empty() ? project_dir() : g_pads_io_dir);  ImGui::CloseCurrentPopup(); }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Load a .pads file somebody sent you. It is kept in your presets too.\nIts samples must be in your samples folder (a package brings them).");
            ImGui::SameLine();
            if (ImGui::Button("Save as file...")) { g_pads_export_name.clear();  open_browser(fb_pads_save, "Save the pads as a file", padpreset::EXT, g_pads_io_dir.empty() ? project_dir() : g_pads_io_dir, "pads" + std::string(padpreset::EXT));  ImGui::CloseCurrentPopup(); }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Write the pads as they are now into a .pads file to share (right-click a preset to save that one).\nSamples are not inside it: use Export package for those.");
            ImGui::SameLine();
            ImGui::BeginDisabled(!have_before);
            if (ImGui::Button("Undo load")) { apply_pad_set(s, before);  have_before = false;  g_preset_current.clear();  ImGui::CloseCurrentPopup(); }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Put back the pads you had before the last preset was loaded (this session).");
            ImGui::Separator();
            static char name[80] = "";
            ImGui::SetNextItemWidth(180.0f);
            ImGui::InputTextWithHint("##presetname", "name for the current pads", name, sizeof name);
            ImGui::SameLine();
            const bool exists = std::find(g_preset_names.begin(), g_preset_names.end(), padpreset::clean_name(name)) != g_preset_names.end();
            ImGui::BeginDisabled(padpreset::clean_name(name).empty());
            if (ImGui::Button(exists ? "Replace" : "Save")) {
                std::string err;
                if (padpreset::save(name, ps, err)) { g_preset_current = padpreset::clean_name(name);  ui_toast("Pads saved as the preset \"" + g_preset_current + "\"", false);  g_preset_names = padpreset::list();  name[0] = 0; }
                else ui_toast(err, true);
            }
            ImGui::EndDisabled();
            ImGui::EndPopup();
        }
        tb.next(TbWrap::btn("Collect samples"));
        ImGui::BeginDisabled(!any_outside || g_col.on || g_copy.running());
        if (ImGui::Button("Collect samples")) collect_start(s);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Copy the samples of all pads (every bank) that are not in the samples folder yet into it, and let the pads use the copies,\nso the sounds stay even if the originals are moved or deleted. A file that is already there is reused.%s",
                              any_outside ? "" : "\nNothing to collect: every sample pad already uses a file in the samples folder.");
    }
    ImGui::Spacing();

    // the grid: 7 8 9 / 4 5 6 / 1 2 3
    const float gap = gs.ItemSpacing.x * 1.5f;
    const float pw = std::clamp((ImGui::GetContentRegionAvail().x - 2.0f * gap) / 3.0f, 70.0f, 170.0f);
    const float ph = std::clamp(ImGui::GetContentRegionAvail().y / 3.5f, 44.0f, 80.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    bool hovered_any = false, open_edit = false;
    static bool choose_sample = false;
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            const int idx = (2 - row) * 3 + col;                           // top row = pads 7 8 9 (index 6..8)
            const Pad& p = ps.pad[ps.bank][idx];
            if (col > 0) ImGui::SameLine(0.0f, gap);
            ImGui::PushID(idx);
            ImGui::InvisibleButton("##pad", ImVec2(pw, ph));
            if (ImGui::IsItemActivated()) s.pad_press(idx, true);          // the mouse plays it like the key
            if (ImGui::IsItemDeactivated()) s.pad_press(idx, false);
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { edit_idx = idx;  open_edit = true; }   // opened below, outside PushID: the popup id must match BeginPopup
            const bool hov = ImGui::IsItemHovered();
            hovered_any |= hov;
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            const bool down = s.pad_down[idx];
            pad_min[idx] = a;  pad_max[idx] = b;
            const int slot = ps.bank * PAD_COUNT + idx;
            int smp_status = 0, smp_state = 0;                             // a sample pad: 0 empty, 1 loaded, 2 failed; idle / armed / playing
            if (p.type == PAD_SAMPLE) {
                smp_status = p.path.empty() ? 0 : audio_sample_ensure(slot, p.path);   // (cached: it only reads the file when the path is new)
                smp_state = audio_sample_state(slot);
            }
            ImU32 fill = p.type == PAD_NOTE ? IM_COL32(150, 80, 45, 255) : p.type == PAD_ACTION ? IM_COL32(50, 100, 165, 255)
                       : p.type == PAD_SAMPLE ? (smp_status == 2 ? IM_COL32(120, 40, 40, 255) : smp_status == 1 ? IM_COL32(32, 108, 88, 255) : IM_COL32(40, 70, 64, 255))
                       : IM_COL32(48, 48, 56, 255);
            if (hov) fill = ImColor(ImGui::ColorConvertU32ToFloat4(fill).x + 0.07f, ImGui::ColorConvertU32ToFloat4(fill).y + 0.07f, ImGui::ColorConvertU32ToFloat4(fill).z + 0.07f, 1.0f);
            if (down) fill = p.type == PAD_ACTION ? IM_COL32(110, 170, 240, 255) : p.type == PAD_SAMPLE ? IM_COL32(90, 220, 180, 255) : IM_COL32(255, 175, 100, 255);
            else if (smp_state == smp::PLAYING) fill = IM_COL32(48, 150, 120, 255);
            else if (smp_state == smp::ARMED && std::fmod(ImGui::GetTime(), 0.5) < 0.25) fill = IM_COL32(200, 160, 60, 255);   // waiting for the beat: blinks
            dl->AddRectFilled(a, b, fill, 6.0f);
            dl->AddRect(a, b, down ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 255, 255, 50), 6.0f, 0, down ? 2.0f : 1.0f);
            char num[16];  std::snprintf(num, sizeof num, "%d", idx + 1);
            dl->AddText(ImVec2(a.x + 7.0f, a.y + 4.0f), IM_COL32(255, 255, 255, 150), num);
            const bool light = down && p.type != PAD_ACTION;               // a bright pad gets dark text
            if (p.type == PAD_SAMPLE && smp_status == 1) {                 // the waveform, and a line where the sample is now
                const std::vector<float>& pk = audio_sample_peaks(slot);
                if (!pk.empty()) {
                    const float x0 = a.x + 6.0f, x1 = b.x - 6.0f, my = (a.y + b.y) * 0.5f - 2.0f, hh = std::max(4.0f, (b.y - a.y) * 0.30f);
                    const int cols = std::max(2, (int)(x1 - x0));
                    const ImU32 wc = light ? IM_COL32(10, 40, 30, 150) : IM_COL32(255, 255, 255, 80);
                    for (int i = 0; i < cols; ++i) {
                        const int k = std::min((int)pk.size() - 1, (int)((long long)i * (int)pk.size() / cols));
                        const float h = std::max(0.5f, std::min(1.0f, pk[(size_t)k] * 1.2f) * hh);      // (a little boosted: quiet samples stay visible)
                        dl->AddLine(ImVec2(x0 + (float)i, my - h), ImVec2(x0 + (float)i, my + h), wc);
                    }
                    if (smp_state == smp::PLAYING) {
                        const float px = x0 + (x1 - x0) * audio_sample_progress(slot);
                        dl->AddLine(ImVec2(px, a.y + 3.0f), ImVec2(px, b.y - 3.0f), IM_COL32(255, 255, 255, 230), 2.0f);
                    }
                }
            }
            if (p.type == PAD_SAMPLE && smp_status != 0) {                 // small tag: the mode, and when it starts
                static const char* MT[3] = { "ONE", "HOLD", "LOOP" };  static const char* ST[3] = { "", " beat", " bar" };
                char tag[24];  std::snprintf(tag, sizeof tag, "%s%s", MT[std::clamp(p.mode, 0, 2)], ST[std::clamp(p.sync, 0, 2)]);
                dl->AddText(ImVec2(b.x - 6.0f - ImGui::CalcTextSize(tag).x, a.y + 4.0f), light ? IM_COL32(10, 40, 30, 200) : IM_COL32(255, 255, 255, 140), tag);
            }
            const char* lab = pad_label(p);                                // shrinks to fit
            if (p.type == PAD_SAMPLE && smp_status == 2) lab = "missing";
            else if (p.type == PAD_SAMPLE && p.path.empty()) lab = "Sample: right-click";
            ImFont* font = ImGui::GetFont();
            const float base = ImGui::GetFontSize();
            const ImVec2 full = font->CalcTextSizeA(base, FLT_MAX, 0.0f, lab);
            const float size = full.x > pw - 12.0f ? std::max(8.0f, base * (pw - 12.0f) / full.x) : base;
            const ImVec2 sz = font->CalcTextSizeA(size, FLT_MAX, 0.0f, lab);
            const float ty = p.type == PAD_SAMPLE && smp_status == 1 ? b.y - sz.y - 4.0f : (a.y + b.y - sz.y) * 0.5f + 4.0f;   // a loaded sample: the name under its waveform
            dl->AddText(font, size, ImVec2((a.x + b.x - sz.x) * 0.5f, ty), down && p.type != PAD_ACTION ? IM_COL32(20, 20, 22, 255) : IM_COL32(255, 255, 255, 240), lab);
            if (p.type == PAD_NOTE) {
                char n2[8];  std::snprintf(n2, sizeof n2, "%d", p.value);
                dl->AddText(ImVec2(b.x - 6.0f - ImGui::CalcTextSize(n2).x, a.y + 4.0f), IM_COL32(255, 255, 255, 110), n2);
            }
            ImGui::PopID();
        }
    }
    if (open_edit) ImGui::OpenPopup("##padedit");
    if (hovered_any) ui_hint("Pad: click plays it | right-click programs it | drop a WAV, FLAC or MP3 file on a pad to load it | Numpad 1-9 play, Numpad 0 = next bank");

    // a file dropped on the window: the sample of the pad under the pointer
    if (!g_drop_path.empty()) {
        const fs::path dp = g_drop_path;
        const ImVec2 mp((float)g_drop_x, (float)g_drop_y);
        g_drop_path.clear();
        int hit = -1;
        for (int i = 0; i < PAD_COUNT; ++i) if (mp.x >= pad_min[i].x && mp.x < pad_max[i].x && mp.y >= pad_min[i].y && mp.y < pad_max[i].y) hit = i;
        if (!sample_extension_ok(dp)) ui_toast("Use a WAV, FLAC or MP3 file", true);
        else if (hit < 0) ui_toast("Drop the file onto one of the pads", true);
        else { edit_idx = hit;  set_pad_sample(s, ps.bank, hit, dp); }
    }

    // programming one pad
    if (ImGui::BeginPopup("##padedit")) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();   // Esc closes it (the program takes the key from ImGui otherwise)
        Pad& p = ps.pad[ps.bank][edit_idx];
        ImGui::TextDisabled("Pad %d, bank %c", edit_idx + 1, 'A' + ps.bank);
        int type = p.type;
        ImGui::SetNextItemWidth(160.0f);
        const int edit_slot = ps.bank * PAD_COUNT + edit_idx;
        if (ImGui::Combo("##padtype", &type, "Empty\0Drum / note\0Action\0Sample\0")) {
            if (type != p.type) {
                if (p.type == PAD_SAMPLE) audio_sample_ensure(edit_slot, "");               // the old sample is let go
                if (type == PAD_SAMPLE) { p = Pad{};  p.type = PAD_SAMPLE; }
                else { p.type = type;  p.value = type == PAD_NOTE ? 36 : 0; }
            }
        }
        if (p.type == PAD_NOTE) {
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::BeginCombo("##paddrum", pad_drum_name(p.value))) {
                for (int n = 35; n <= 81; ++n) {
                    char it[48];  std::snprintf(it, sizeof it, "%d  %s", n, pad_drum_name(n));
                    if (ImGui::Selectable(it, n == p.value)) p.value = n;
                    if (n == p.value) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::SetNextItemWidth(110.0f);
            ImGui::InputInt("note", &p.value, 1, 12);
            p.value = std::clamp(p.value, 0, 127);
        } else if (p.type == PAD_ACTION) {
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::BeginCombo("##padact", pad_action_name(p.value))) {
                for (int a = 0; a < PA_COUNT; ++a) if (ImGui::Selectable(pad_action_name(a), a == p.value)) p.value = a;
                ImGui::EndCombo();
            }
        } else if (p.type == PAD_SAMPLE) {
            std::string smsg;  double secs = 0.0;
            const int st = p.path.empty() ? 0 : audio_sample_ensure(edit_slot, p.path, &smsg, &secs);
            if (ImGui::Button("Choose file...", ImVec2(160.0f, 0))) choose_sample = true;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pick a WAV, FLAC or MP3 file (120 seconds at most).\nYou can also drop a file on the pad.");
            if (st == 1) {
                ImGui::TextDisabled("%s", fit_text(ImGui::GetFontSize(), 220.0f, pad_label(p)).c_str());
                ImGui::TextDisabled("%.1f seconds", secs);
                if (!smsg.empty()) ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "%s", smsg.c_str());
            } else if (st == 2) {
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 18.0f);
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.40f, 1.0f), "%s", smsg.c_str());
                ImGui::TextDisabled("%s", p.path.c_str());
                ImGui::PopTextWrapPos();
                if (ImGui::Button("Try again")) { audio_sample_reload(edit_slot);  audio_sample_ensure(edit_slot, p.path); }
                if (ImGui::IsItemHovered()) ui_hint("Reads the file again (after you put it back)");
            }
            ImGui::SetNextItemWidth(160.0f);
            ImGui::Combo("##padmode", &p.mode, "One-shot\0Hold\0Loop\0");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("One-shot: plays to the end (press again to restart).\nHold: plays while the key is down.\nLoop: press to start, press again to stop.");
            ImGui::SetNextItemWidth(160.0f);
            ImGui::Combo("##padsync", &p.sync, "Start at once\0Start on the next beat\0Start on the next bar\0");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("While the song plays, the sample can wait for the next beat or bar so it stays in time.\nWhen the song is stopped it always starts at once.");
            float pct = p.gain * 100.0f;
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::SliderFloat("##padgain", &pct, 0.0f, 100.0f, "Volume %.0f%%", ImGuiSliderFlags_AlwaysClamp)) p.gain = pct / 100.0f;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Volume of this sample (the master volume comes on top).");
            {                                                                    // reverb / chorus sends, like the bars on a Mixer strip
                FxSettings fxs;  fx_get(fxs);
                const float bh = ImGui::GetFrameHeight();
                send_bar("##padrev", ImGui::GetCursorScreenPos(), 160.0f, bh, &p.send_rev, "Rev", IM_COL32(90, 150, 240, 255), fxs.reverb_on);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Reverb send: how much of this sample goes into the reverb%s.\nDrag or click to set, wheel = 5 %% (Shift 1 %%), double-click = 0.\nThe reverb itself is set in the Effects tab.", fxs.reverb_on ? "" : " (it is off in the Effects tab now)");
                send_bar("##padcho", ImGui::GetCursorScreenPos(), 160.0f, bh, &p.send_cho, "Cho", IM_COL32(170, 120, 240, 255), fxs.chorus_on);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Chorus send: how much of this sample goes into the chorus%s.\nDrag or click to set, wheel = 5 %% (Shift 1 %%), double-click = 0.\nThe chorus itself is set in the Effects tab.", fxs.chorus_on ? "" : " (it is off in the Effects tab now)");
                audio_sample_set_sends(edit_slot, p.send_rev, p.send_cho);                   // live: a playing loop follows it
            }
        }
        ImGui::EndPopup();
    }
    if (choose_sample) {                                                   // the file browser opens outside the popup
        g_sample_bank = ps.bank;  g_sample_idx = edit_idx;
        fb_sample.SetTitle("Choose a sample (WAV, FLAC, MP3)");
        fb_sample.SetWindowSize(520, 330);
        fb_sample.SetTypeFilters({ ".wav", ".flac", ".mp3" });
        std::error_code ec;
        if (g_sample_dir.empty() || !fs::is_directory(g_sample_dir, ec)) { const char* home = std::getenv("HOME"); g_sample_dir = home ? fs::path(home) : fs::current_path(ec); }
        fb_sample.SetDirectory(g_sample_dir);
        fb_sample.Open();
        choose_sample = false;
    }
    (void)io;

    ImGui::Spacing();
    ImGui::PushTextWrapPos(0.0f);                                          // long notes wrap instead of running out of the window
    ImGui::TextDisabled("Left-click a pad to play it, right-click to program it. The pads are saved with the program settings, not with a project.");
    ImGui::TextDisabled("A drum pad plays the note on the channel above at that channel's velocity; with recording on it is recorded there.");
    ImGui::TextDisabled("A sample pad plays a WAV, FLAC or MP3 file (right-click > Sample, or drop a file on the pad). Samples go through the master volume, EQ and limiter; they are not recorded and not in the WAV export."); 
    ImGui::PopTextWrapPos();
}
