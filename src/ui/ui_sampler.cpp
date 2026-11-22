// The Sampler tab: the selected channel plays one recorded or imported sound on its keys instead of a soundfont instrument (see sampinst.h).
// The sound comes from a file (copied into the samples folder like a pad sample) or from a take recorded in the Audio tab.
#include "ui_internal.h"
#include "audiorec.h"
#include "samplefolder.h"
#include "notenames.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include "sf2read.h"

namespace {

ImGui::FileBrowser fb_sampler(ImGuiFileBrowserFlags_CloseOnEsc);
ImGui::FileBrowser fb_sf2(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir | ImGuiFileBrowserFlags_CloseOnEsc);
ImGui::FileBrowser fb_sf2_in(ImGuiFileBrowserFlags_CloseOnEsc);
std::string g_sf2_in_path;  std::vector<sf2r::Preset> g_sf2_in_list;  char g_sf2_in_filter[64] = "";  int g_sf2_in_channel = 0;  bool g_sf2_in_open = false;
int g_sf2_channel = 0;                                                      // the channel whose sampler the open "Save as .sf2" browser saves
int g_zone_sel[16] = {};                                                    // the sound being edited, for each channel          // the sound for the selected channel

// SameLine when an item of width w still fits on this row, otherwise the next item starts a new row (nothing is cut off in a narrow window)
void flow(float w) {
    // The right edge is what can be seen of the window (not the content region, which grows when something in the window is wider than the window:
    // then nothing would wrap any more and the rest of the row would be cut off).
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowSize().x - ImGui::GetStyle().WindowPadding.x - (ImGui::GetScrollMaxY() > 0.0f ? ImGui::GetStyle().ScrollbarSize : 0.0f);
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + w <= right) ImGui::SameLine();
}
float btn_w(const char* l) { return ImGui::CalcTextSize(l).x + 2.0f * ImGui::GetStyle().FramePadding.x; }

// min / max of the sound (both sides) in `n` columns, for the picture
struct Pk { const smp::Data* data = nullptr;  int n = 0;  std::vector<float> mn, mx; };
void make_peaks(Pk& p, const smp::Data& d, int n) {
    p.data = &d;  p.n = n;  p.mn.assign((size_t)n, 0.0f);  p.mx.assign((size_t)n, 0.0f);
    const size_t fr = d.frames();
    if (fr == 0) return;
    for (int i = 0; i < n; ++i) {
        const size_t a = fr * (size_t)i / (size_t)n, b = std::max(a + 1, fr * (size_t)(i + 1) / (size_t)n);
        float lo = 0.0f, hi = 0.0f;
        const size_t step = std::max<size_t>(1, (b - a) / 64);                // (a long column is sampled, not read to the last frame)
        for (size_t j = a; j < b && j < fr; j += step) { const float v = 0.5f * (d.tap(j, 0) + d.tap(j, 1));  lo = std::min(lo, v);  hi = std::max(hi, v); }
        p.mn[(size_t)i] = lo;  p.mx[(size_t)i] = hi;
    }
}

std::string pitch_text(int n) { return notenames::pitch(std::clamp(n, 0, 127)); }

// Copies a file into the samples folder (or finds the same file there) and returns the name to keep in the project; a full path when there is no folder.
std::string bring_into_folder(const fs::path& p, std::string& err) {
    const fs::path dir = smpdir::dir();
    if (dir.empty()) return p.string();
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (smpdir::inside(p)) return p.filename().string();
    const fs::path same = smpdir::find_identical(dir, p);
    if (!same.empty()) return same.filename().string();
    const std::string name = smpdir::free_name(dir, p.filename().string());
    fs::copy_file(p, dir / name, fs::copy_options::none, ec);
    if (ec) { err = "Could not copy the file into the samples folder (" + ec.message() + ")";  return p.string(); }
    return name;
}

}  // namespace

// Top level, every frame (next to the other file browsers): the browser window and what a chosen file does.
static void sf2_import_now(Synth& s, int idx) {
    int kept = 0, found = 0;
    const std::string e = s.import_sf2(g_sf2_in_channel, g_sf2_in_path, idx, &kept, &found);
    if (!e.empty()) { ui_toast(e, true);  return; }
    g_zone_sel[g_sf2_in_channel] = 0;
    char t[200];
    if (found > kept) std::snprintf(t, sizeof t, "Channel %d: %d of the %d sounds imported (the sampler holds %d)", g_sf2_in_channel + 1, kept, found, Synth::MAX_ZONES);
    else std::snprintf(t, sizeof t, "Channel %d: %d sound%s imported", g_sf2_in_channel + 1, kept, kept == 1 ? "" : "s");
    ui_toast(t, false);
}

void sampler_browser_poll(Synth& s) {
    fb_sf2_in.Display();
    if (fb_sf2_in.HasSelected()) {
        const fs::path p = fb_sf2_in.GetSelected();
        fb_sf2_in.ClearSelected();
        g_sample_dir = p.parent_path();
        std::string err;
        g_sf2_in_path = p.string();
        if (!sf2r::list(g_sf2_in_path, g_sf2_in_list, err)) ui_toast(err, true);
        else if (g_sf2_in_list.size() == 1) sf2_import_now(s, 0);
        else {
            std::stable_sort(g_sf2_in_list.begin(), g_sf2_in_list.end(), [](const sf2r::Preset& a, const sf2r::Preset& b) { return a.bank != b.bank ? a.bank < b.bank : a.program < b.program; });   // bank, then program, like the soundfont lists
            g_sf2_in_filter[0] = 0;  g_sf2_in_open = true;
        }
    }
    if (g_sf2_in_open) { ImGui::OpenPopup("Import a SoundFont instrument");  g_sf2_in_open = false; }
    {
        const ImVec2 c = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(c, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal("Import a SoundFont instrument", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("%s", fs::path(g_sf2_in_path).filename().string().c_str());
            const float lw = 440.0f * std::max(1.0f, ImGui::GetFontSize() / 16.0f);                 // the list, the text and the search all have this width
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + lw);
            ImGui::TextDisabled("The instrument you pick replaces the sounds of channel %d. Its samples are copied into the samples folder.", g_sf2_in_channel + 1);
            ImGui::PopTextWrapPos();
            ImGui::SetNextItemWidth(lw);
            ImGui::InputTextWithHint("##sf2f", "Search", g_sf2_in_filter, sizeof g_sf2_in_filter);
            std::string flt = g_sf2_in_filter;  for (char& ch : flt) ch = (char)std::tolower((unsigned char)ch);
            ImGui::BeginChild("##sf2l", ImVec2(lw, 300.0f), true);
            int pick = -1;
            for (const sf2r::Preset& p : g_sf2_in_list) {
                std::string lo = p.name;  for (char& ch : lo) ch = (char)std::tolower((unsigned char)ch);
                if (!flt.empty() && lo.find(flt) == std::string::npos) continue;
                char t[120];  std::snprintf(t, sizeof t, "%03d:%03d  %s##%d", p.bank, p.program, p.name.c_str(), p.index);
                if (ImGui::Selectable(t, false, ImGuiSelectableFlags_AllowDoubleClick) && ImGui::IsMouseDoubleClicked(0)) pick = p.index;
            }
            ImGui::EndChild();
            ImGui::TextDisabled("Double-click an instrument.");
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
            if (pick >= 0) { sf2_import_now(s, pick);  ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
        }
    }
    fb_sf2.Display();
    if (fb_sf2.HasSelected()) {
        fs::path p = fb_sf2.GetSelected();
        fb_sf2.ClearSelected();
        if (p.extension() != ".sf2") p += ".sf2";
        g_sample_dir = p.parent_path();
        const std::string e = s.export_sample_sf2(g_sf2_channel, p.string());
        if (!e.empty()) ui_toast(e, true);
        else { std::error_code ec;  const auto sz = fs::file_size(p, ec);  char t[260];  std::snprintf(t, sizeof t, "Saved %s (%.1f MB)", p.filename().string().c_str(), ec ? 0.0 : sz / 1048576.0);  ui_toast(t, false); }
    }
    fb_sampler.Display();
    if (!fb_sampler.HasSelected()) return;
    const fs::path p = fb_sampler.GetSelected();
    fb_sampler.ClearSelected();
    if (!sample_extension_ok(p)) { ui_toast("Use a WAV, FLAC or MP3 file", true);  return; }
    g_sample_dir = p.parent_path();
    std::string err;
    const std::string name = bring_into_folder(p, err);
    if (!err.empty()) ui_toast(err + " - using the file where it is", true);
    int idx = 0;
    const std::string e = s.add_sample_zone(s.channel, name, &idx);
    if (!e.empty()) ui_toast(e, true);
    else { g_zone_sel[s.channel] = idx;  char t[200];  std::snprintf(t, sizeof t, "Channel %d: added %s (%.1f s)", s.channel + 1, p.filename().string().c_str(), s.zone_seconds(s.channel, idx));  ui_toast(t, false); }
}

void draw_sampler_tab(Synth& s) {
    const int c = s.channel;
    Synth::SampleCfg& k = s.ch[c].smp;
    ImGui::PushTextWrapPos(0.0f);
    int& sel = g_zone_sel[c];
    sel = std::clamp(sel, 0, std::max(0, (int)k.zones.size() - 1));

    // which channel
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Channel");
    ImGui::SameLine();
    {
        char prev[96];
        const std::string nm = s.ch[c].name;
        std::snprintf(prev, sizeof prev, "%d%s%s%s", c + 1, nm.empty() ? "" : "  ", nm.c_str(), s.ch[c].smp.on ? "   (sampler)" : "");
        ImGui::SetNextItemWidth(260.0f);
        if (ImGui::BeginCombo("##smpch", prev)) {
            for (int i = 0; i < Synth::NUM_CHANNELS; ++i) {
                char t[96];
                std::snprintf(t, sizeof t, "%d%s%s%s", i + 1, s.ch[i].name.empty() ? "" : "  ", s.ch[i].name.c_str(), s.ch[i].smp.on ? "   (sampler)" : "");
                if (ImGui::Selectable(t, i == c)) s.select_channel(i);
            }
            ImGui::EndCombo();
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("The Sampler edits the channel you are playing on.");

    // the sound
    bool changed = false;
    if (ImGui::Button(k.zones.empty() ? "Import a file..." : "Add a sound (file)...")) {
        fb_sampler.SetTitle("Choose a sound to add (WAV, FLAC, MP3)");
        fb_sampler.SetWindowSize(520, 330);
        fb_sampler.SetTypeFilters({ ".wav", ".flac", ".mp3" });
        std::error_code ec;
        if (g_sample_dir.empty() || !fs::is_directory(g_sample_dir, ec)) { const char* home = std::getenv("HOME"); g_sample_dir = home ? fs::path(home) : fs::current_path(ec); }
        fb_sampler.SetDirectory(g_sample_dir);
        fb_sampler.Open();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("WAV, FLAC or MP3 up to 120 seconds. The file is copied into the samples folder, so the project keeps its sound.\nAdd one sound for each part of the keyboard (for example a low, a middle and a high note of an instrument): each plays on the keys nearest to its root key, so the pitch never has to stretch far.");
    flow(btn_w("Import SoundFont..."));
    if (ImGui::Button("Import SoundFont...")) {
        g_sf2_in_channel = c;
        fb_sf2_in.SetTitle("Choose a SoundFont (.sf2, .sf3)");
        fb_sf2_in.SetWindowSize(520, 330);
        fb_sf2_in.SetTypeFilters({ ".sf2", ".sf3" });
        std::error_code ec;
        if (g_sample_dir.empty() || !fs::is_directory(g_sample_dir, ec)) { const char* home = std::getenv("HOME"); g_sample_dir = home ? fs::path(home) : fs::current_path(ec); }
        fb_sf2_in.SetDirectory(g_sample_dir);
        fb_sf2_in.Open();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Takes one instrument of a SoundFont (.sf2, or a compressed .sf3) as this channel's sampler: its samples (a stereo pair becomes one stereo sound), key and velocity ranges, root keys, loops, volume, envelope and filter. It replaces the sounds of this channel.\nThe samples are copied into the samples folder as .wav files, one instrument at a time (a big SoundFont is not read into memory). A sampler holds 128 sounds: a bigger instrument loses its extra velocity layers first. .sf3 files are not supported.");
    flow(220.0f + 2.0f * ImGui::GetStyle().FramePadding.x);
    {
        int takes_total = 0;
        for (int ch = 0; ch < arec::CHANNELS; ++ch) takes_total += (int)arec::g_chan[ch].takes.size();
        ImGui::BeginDisabled(takes_total == 0);
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::BeginCombo("##taketo", "Add a recorded take")) {
            for (int ch = 0; ch < arec::CHANNELS; ++ch)
                for (size_t i = 0; i < arec::g_chan[ch].takes.size(); ++i) {
                    const arec::Take& t = arec::g_chan[ch].takes[i];
                    char l[200];
                    std::snprintf(l, sizeof l, "Rec %d, take %d  (%.1f s)  %s", ch + 1, (int)i + 1, (double)t.frames / std::max(1, g_sample_rate), t.file.c_str());
                    if (ImGui::Selectable(l)) {
                        int idx = 0;
                        const std::string e = s.add_sample_zone(c, t.file, &idx);
                        if (!e.empty()) ui_toast(e, true);  else sel = idx;
                    }
                }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip(takes_total ? "A sound you recorded in the Audio tab (the whole file, not only the part that plays in the song)." : "Record a take in the Audio tab first (Rec 1 / Rec 2), then it can be picked here.");
    }
    // record a sound: the input of Rec 1 / Rec 2 (set in the Audio tab) is recorded into a new file, apart from the song
    {
        static int rec_ch = 0;
        const bool busy = arec::sampler_channel() >= 0;
        if (busy) {
            const int rc = arec::sampler_channel();
            const double sec = arec::sampler_seconds();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.15f, 0.15f, 1.0f));
            if (ImGui::Button("Stop and add")) {
                std::string file;
                const std::string e = arec::sampler_stop(file, false);
                if (!e.empty()) ui_toast(e, true);
                else if (file.empty()) ui_toast("Nothing was recorded", true);
                else {
                    int idx = 0;
                    const std::string e2 = s.add_sample_zone(c, file, &idx, true);
                    if (!e2.empty()) ui_toast(e2, true);
                    else { sel = idx;  char t[160];  std::snprintf(t, sizeof t, "Recorded %.1f s: added as sound %d (the silence at the ends is cut off with the start and end points)", sec, idx + 1);  ui_toast(t, false); }
                }
                ImGui::PopStyleColor();
                ImGui::PopTextWrapPos();
                return;
            }
            ImGui::PopStyleColor();
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) { std::string f;  arec::sampler_stop(f, true);  ImGui::PopTextWrapPos();  return; }
            ImGui::SameLine();
            ImGui::Text("Recording Rec %d  %.1f s", rc + 1, sec);
            ImGui::SameLine();
            const float lv = std::max(arec::peak(rc, 0), arec::peak(rc, 1));
            ImGui::ProgressBar(std::min(1.0f, lv), ImVec2(160.0f, 0.0f), "");
            if (sec >= 110.0) ImGui::TextDisabled("(a sound can be 120 seconds long: it stops soon)");
            if (sec >= 119.0) { std::string file;  arec::sampler_stop(file, false);  if (!file.empty()) { int idx = 0;  if (s.add_sample_zone(c, file, &idx, true).empty()) sel = idx; } ImGui::PopTextWrapPos();  return; }
        } else {
            ImGui::BeginDisabled(arec::transport_recording() || arec::recording());
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.4f, 1.0f));
            if (ImGui::Button("Record a sound")) {
                const std::string e = arec::sampler_start(rec_ch);
                if (!e.empty()) ui_toast(e, true);
            }
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Records what comes in on the input below (a microphone, a line in, or another program's sound: pick it in the Audio tab) into a new file, then adds it as a sound. It does not touch the song.");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(330.0f);
            char prev[200];
            std::snprintf(prev, sizeof prev, "Rec %d: %s", rec_ch + 1, arec::input_label(arec::input_name(rec_ch)).c_str());
            if (ImGui::BeginCombo("##recin", prev)) {
                for (int r = 0; r < arec::CHANNELS; ++r) {
                    char t[200];  std::snprintf(t, sizeof t, "Rec %d: %s", r + 1, arec::input_label(arec::input_name(r)).c_str());
                    if (ImGui::Selectable(t, r == rec_ch)) rec_ch = r;
                }
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Which audio input records. The inputs, their gain and the program-capture choice are set in the Audio tab (Rec 1 / Rec 2).");
        }
    }
    if (k.zones.empty()) {
        ImGui::Spacing();
        ImGui::TextDisabled("No sound yet. Import a file, record one here, or add a take you recorded in the Audio tab. The sound is then played on the keys, higher keys faster and lower keys slower, like a piano made from your sound. Add more sounds later for other parts of the keyboard (a multisample).");
        ImGui::PopTextWrapPos();
        return;
    }

    // the sounds of the channel: click one to edit it
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Sounds");
    {
        const int nz = (int)k.zones.size();
        const bool boxed = nz > 24;                                                       // many sounds: a box of four rows that scrolls
        if (boxed) { ImGui::SameLine();  {
            double mb = 0.0;  for (int i = 0; i < nz; ++i) { const Synth::SampleRt* r0 = s.zone_rt(c, i);  if (r0 && r0->data) mb += r0->data->bytes() / 1048576.0; }
            ImGui::TextDisabled("(%d sounds, %.0f MB in memory)", nz, mb);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Every sound is kept in memory, decoded, while the project is open (Settings > Interface: compact storage is 16 bit and one side when both are equal, about 2.5 MB per minute of a mono sound at 44.1 kHz; the full storage is stereo float, about 10 MB), so a big instrument costs memory.");
        }  ImGui::BeginChild("##zlist", ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 4.4f), true); }
        for (int i = 0; i < nz; ++i) {
            char l[80];
            std::snprintf(l, sizeof l, "%d: %s", i + 1, pitch_text(k.zones[(size_t)i].root).c_str());   // (TextButton draws the whole label: no "##id" in it, the id comes from PushID)
            if (i > 0 || !boxed) { if (i == 0) ImGui::SameLine();  else flow(ImGui::CalcTextSize(l).x + ImGui::GetStyle().FramePadding.x * 2.0f); }
            ImGui::PushID(i);
            if (TextButton(l, i == sel)) sel = i;
            ImGui::PopID();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nroot %s, keys %s to %s, velocity %d to %d", k.zones[(size_t)i].file.c_str(), pitch_text(k.zones[(size_t)i].root).c_str(), pitch_text(k.zones[(size_t)i].lo).c_str(), pitch_text(k.zones[(size_t)i].hi).c_str(), k.zones[(size_t)i].vlo, k.zones[(size_t)i].vhi);
        }
        if (boxed) ImGui::EndChild();
    }
    flow(btn_w("Remove this sound"));
    if (ImGui::Button("Remove this sound")) { s.remove_sample_zone(c, sel);  sel = std::max(0, sel - 1);  ImGui::PopTextWrapPos();  return; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Takes the selected sound out of the channel (the file stays in the samples folder). Without any sound the channel plays its soundfont instrument again.");
    bool moved_away = false;
    for (int mv = 0; mv < 2; ++mv) {                                                   // Copy to ... / Move to ...: the whole sampler of this channel goes to another channel
        const char* what = mv ? "Move to..." : "Copy to...";
        flow(btn_w(what));
        if (ImGui::Button(what)) ImGui::OpenPopup(mv ? "##smpmove" : "##smpcopy");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(mv ? "Moves all the sounds and settings of this channel to another channel; this channel is left without a sampler sound." : "Copies all the sounds and settings of this channel to another channel (the sound files are shared, nothing is read again). A channel that already has sounds gets them replaced.");
        if (ImGui::BeginPopup(mv ? "##smpmove" : "##smpcopy")) {
            ImGui::TextDisabled("%s channel", mv ? "Move to" : "Copy to");
            for (int i = 0; i < Synth::NUM_CHANNELS; ++i) {
                if (i == c) continue;
                char t[96];
                std::snprintf(t, sizeof t, "%d%s%s%s", i + 1, s.ch[i].name.empty() ? "" : "  ", s.ch[i].name.c_str(), s.ch[i].smp.zones.empty() ? "" : "   (replaces its sounds)");
                if (ImGui::Selectable(t)) {
                    s.copy_sampler(c, i, mv != 0);
                    g_zone_sel[i] = sel;
                    if (mv) { s.select_channel(i);  moved_away = true; }
                    char m[96];  std::snprintf(m, sizeof m, "Sampler %s channel %d", mv ? "moved to" : "copied to", i + 1);  ui_toast(m, false);
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndPopup();
        }
    }
    if (moved_away) { ImGui::PopTextWrapPos();  return; }
    flow(btn_w("Save as .sf2..."));
    if (ImGui::Button("Save as .sf2...")) {
        g_sf2_channel = c;
        std::error_code ec;
        if (g_sample_dir.empty() || !fs::is_directory(g_sample_dir, ec)) { const char* home = std::getenv("HOME"); g_sample_dir = home ? fs::path(home) : fs::current_path(ec); }
        std::string nm = s.sample_label(c);
        for (char& ch : nm) if (ch == '/' || ch == '\\' || ch == ':') ch = '_';
        open_browser(fb_sf2, "Save the sampler as a SoundFont", ".sf2", g_sample_dir, (nm.empty() ? std::string("sampler") : nm) + ".sf2");
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Writes this channel's sampler as a normal SoundFont (.sf2) that any SoundFont player can load: one instrument with all the sounds (key and velocity ranges, root keys, loops, volume), 16 bit, mono where both sides are the same.\nThe part of each sound that plays is saved, written straight to the file (it needs almost no extra memory).\nThe envelope and the filter go with it. Not in a SoundFont: Shift (fast / smooth) plays as plain Pitch there, and the pitch envelope is left out when the filter envelope is used (a SoundFont has one for both).");                                  // (this channel has no sounds left; the next frame shows the other channel)
    if (k.zones.size() > 1) {
        flow(btn_w("Spread the keys"));
        if (ImGui::Button("Spread the keys")) { s.spread_sample_zones(c);  s.apply_sample(c); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Gives each sound the keys nearest to its root key (the first one down to the lowest key, the last one up to the highest). Done automatically when a sound is added or removed.");
    }
    Synth::SampleZoneCfg& z = k.zones[(size_t)sel];
    {
        const Synth::SampleRt* r0 = s.zone_rt(c, sel);
        if (!r0 || r0->loaded != z.file || !r0->data) s.apply_sample(c);        // (reads the file; the patch itself is rebuilt below when a setting changed)
    }
    const Synth::SampleRt* rt = s.zone_rt(c, sel);
    if (!rt || !rt->data) {
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "The file %s can't be read%s%s. This sound stays silent until it is back.", z.file.c_str(), rt && !rt->err.empty() ? ": " : "", rt ? rt->err.c_str() : "");
        ImGui::PopTextWrapPos();
        return;
    }
    const std::shared_ptr<const smp::Data>& data = rt->data;
    const double secs = s.zone_seconds(c, sel);
    ImGui::Text("%s  -  %.2f s", z.file.c_str(), secs);
    ImGui::SameLine();
    if (CheckBox("Play it on this channel", &k.on)) changed = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("On: the keys of this channel play this sound. Off: the soundfont instrument plays (the settings below stay).");

    // the picture, with the loop handles
    static Pk pk;
    static int drag = 0;
    const float W = std::max(200.0f, ImGui::GetContentRegionAvail().x), H = 150.0f;
    const int cols = std::clamp((int)W, 100, 2000);
    if (pk.data != data.get() || pk.n != cols) make_peaks(pk, *data, cols);
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + W, a.y + H);
    ImGui::InvisibleButton("##wave", ImVec2(W, H));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, ImGui::GetColorU32(ImGuiCol_FrameBg));
    const float mid = a.y + H * 0.5f;
    const double t0 = z.start, t1 = z.end > z.start ? z.end : secs;                  // the part that plays
    const float st_x = a.x + (float)(t0 / secs) * W, en_x = a.x + (float)(t1 / secs) * W;
    const float ls_x = a.x + (float)(z.loop_start / secs) * W;
    const float le_x = a.x + (float)((z.loop_end > z.loop_start ? z.loop_end : t1) / secs) * W;
    if (z.loop) dl->AddRectFilled(ImVec2(ls_x, a.y), ImVec2(le_x, b.y), ImGui::GetColorU32(ImGuiCol_TextSelectedBg));
    const ImU32 wc = ImGui::GetColorU32(ImGuiCol_PlotLines), wdim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    for (int i = 0; i < pk.n; ++i) {
        const float x = a.x + (float)i * W / (float)pk.n;
        dl->AddLine(ImVec2(x, mid - std::min(1.0f, pk.mx[(size_t)i]) * H * 0.48f), ImVec2(x, mid - std::max(-1.0f, pk.mn[(size_t)i]) * H * 0.48f + 1.0f), x >= st_x && x <= en_x ? wc : wdim);
    }
    dl->AddRectFilled(a, ImVec2(st_x, b.y), IM_COL32(0, 0, 0, 90));                  // the cut-off parts are darkened
    dl->AddRectFilled(ImVec2(en_x, a.y), b, IM_COL32(0, 0, 0, 90));
    dl->AddLine(ImVec2(a.x, mid), ImVec2(b.x, mid), ImGui::GetColorU32(ImGuiCol_Border));
    dl->AddRect(a, b, ImGui::GetColorU32(ImGuiCol_Border));
    {
        const ImU32 tc = IM_COL32(80, 200, 120, 255), ec = IM_COL32(230, 90, 80, 255);
        dl->AddLine(ImVec2(st_x, a.y), ImVec2(st_x, b.y), tc, 2.0f);
        dl->AddLine(ImVec2(en_x, a.y), ImVec2(en_x, b.y), ec, 2.0f);
        dl->AddText(ImVec2(st_x + 3.0f, b.y - 16.0f), tc, "start");
        const char* et = "end";
        dl->AddText(ImVec2(en_x - 3.0f - ImGui::CalcTextSize(et).x, b.y - 16.0f), ec, et);
        if (z.loop) {
            const ImU32 hc = ImGui::GetColorU32(ImGuiCol_PlotHistogram);
            dl->AddLine(ImVec2(ls_x, a.y), ImVec2(ls_x, b.y), hc, 2.0f);
            dl->AddLine(ImVec2(le_x, a.y), ImVec2(le_x, b.y), hc, 2.0f);
            dl->AddText(ImVec2(ls_x + 3.0f, a.y + 2.0f), hc, "loop start");
            const char* lt = "loop end";
            dl->AddText(ImVec2(le_x - 3.0f - ImGui::CalcTextSize(lt).x, a.y + 2.0f), hc, lt);
        }
        const ImVec2 m = ImGui::GetIO().MousePos;
        const float xs[4] = { ls_x, le_x, st_x, en_x };                              // 1 loop start, 2 loop end, 3 start, 4 end
        int near = 0;  float nd = 7.0f;
        for (int i = 0; i < 4; ++i) if ((i >= 2 || z.loop) && std::fabs(m.x - xs[i]) < nd) { nd = std::fabs(m.x - xs[i]);  near = i + 1; }
        if (ImGui::IsItemHovered() && near) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (ImGui::IsItemActivated()) drag = near;
        if (!ImGui::IsMouseDown(0)) drag = 0;
        if (drag) {
            const double t = std::clamp((double)(m.x - a.x) / W, 0.0, 1.0) * secs;
            if (drag == 3) z.start = (float)std::clamp(t, 0.0, t1 - 0.01);
            else if (drag == 4) z.end = (float)std::clamp(t, (double)z.start + 0.01, secs);
            else if (drag == 1) z.loop_start = (float)std::clamp(t, t0, (z.loop_end > z.loop_start ? (double)z.loop_end : t1) - 0.01);
            else z.loop_end = (float)std::clamp(t, (double)z.loop_start + 0.01, t1);
            changed = true;
        }
    }
    ImGui::TextDisabled("0 s");
    ImGui::SameLine(W - ImGui::CalcTextSize("0.00 s").x);
    ImGui::TextDisabled("%.2f s", secs);

    // what plays and how
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Play");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(170.0f);
    {
        float st = z.start;
        if (ImGui::SliderFloat("##tst", &st, 0.0f, (float)secs, "start %.3f s")) { z.start = std::min(st, (float)t1 - 0.01f);  changed = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where the sound starts. Move it past a silence or a click at the beginning, or to the part you want.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(170.0f);
        float en = (float)t1;
        if (ImGui::SliderFloat("##ten", &en, 0.0f, (float)secs, "end %.3f s")) { z.end = std::max(en, z.start + 0.01f);  changed = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where the sound stops (the drag lines in the picture do the same).");
        ImGui::SameLine();
        if (ImGui::Button("Whole sound##trim")) { z.start = 0.0f;  z.end = 0.0f;  changed = true; }
    }
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Mode");
    ImGui::SameLine();
    if (TextButton("Pitch", k.shift == 0)) { k.shift = 0;  changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pitch: the sound is played faster for higher keys and slower for lower keys, like a tape or a record. High keys are short, low keys long and the sound changes character (a voice gets chipmunk-like).");
    ImGui::SameLine();
    if (TextButton("Shift (smooth)", k.shift == 2)) { k.shift = 2;  changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Shift (smooth): the pitch changes but the sound keeps its speed and length, so a spoken word or a drum loop stays in time on every key. It uses a phase vocoder: much cleaner than Shift (fast) on big shifts, a little soft on sharp attacks, and it uses more CPU (every playing note is analysed and rebuilt, so very many notes at once can load the DSP).");
    ImGui::SameLine();
    if (TextButton("Shift (fast)", k.shift == 1)) { k.shift = 1;  changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Shift (fast): the same, made with two crossfading grains. Very light on the CPU, but a little rough (a slight flutter) on big shifts; best within about 7 semitones of the root key.");
    ImGui::SameLine();
    ImGui::TextDisabled(k.shift ? "same length on every key" : "higher keys are shorter");
    ImGui::BeginDisabled(k.shift != 2);
    ImGui::AlignTextToFramePadding();  ImGui::TextDisabled("Voice");  ImGui::SameLine();
    if (TextButton("Keep formants", k.formant && k.shift == 2)) { k.formant = !k.formant;  changed = true; }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Keep formants (Shift (smooth) only): the sound keeps its own colour while the pitch moves. A voice or a vowel sung higher stays a man or a woman instead of turning into a chipmunk (or a giant when it goes lower); the same for a horn or a flute. It costs a little more CPU. Off = every part of the spectrum moves with the pitch, which is what a tape does.");

    // pitch
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Root key");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::DragInt("##root", &z.root, 0.2f, 0, 127, "%d")) changed = true;
    z.root = std::clamp(z.root, 0, 127);
    ImGui::SameLine();
    ImGui::Text("= %s", pitch_text(z.root).c_str());
    ImGui::SameLine();
    if (ImGui::Button("Detect")) {
        const int r = smp::detect_root(*data, rt->rate);
        if (r >= 0) { z.root = r;  changed = true;  ui_toast("The sound is about " + pitch_text(r), false); }
        else ui_toast("No clear pitch found (noise or drums): set the root key by ear", true);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Listens to the loudest part and guesses its note. This key plays the sound at its own pitch; the others speed it up or slow it down.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(200.0f);
    if (ImGui::SliderFloat("Fine tune", &z.fine, -100.0f, 100.0f, "%.0f cents")) changed = true;
    flow(200.0f + 90.0f);
    ImGui::SetNextItemWidth(200.0f);
    if (ImGui::SliderFloat("Key scale", &z.scale, 0.0f, 200.0f, "%.0f cents/key")) changed = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How far the pitch moves for each key away from the root key. 100 is normal (a semitone per key). 50: half, keys sound closer together. 0: every key plays the same pitch (useful for noise, drums, effects). Ctrl+click to type a value (up to 400).\nThe scale tuning of a SoundFont sound; it is kept when a SoundFont is imported or saved.");

    // loop
    if (CheckBox("Loop", &z.loop)) {
        changed = true;
        if (z.loop && !(z.loop_end > z.loop_start)) { z.loop_start = (float)(t0 + (t1 - t0) * 0.25);  z.loop_end = (float)(t0 + (t1 - t0) * 0.9); }
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Repeats a part of the sound while a key is held, so a short sound can be held as long as you like. Drag the two lines in the picture. The join is blended so it does not click. Pick a steady part (after the attack of the sound).");
    if (z.loop) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160.0f);
        float ls = z.loop_start;
        if (ImGui::SliderFloat("##ls", &ls, (float)t0, (float)t1, "start %.3f s")) { z.loop_start = std::min(ls, (z.loop_end > z.loop_start ? z.loop_end : (float)t1) - 0.01f);  changed = true; }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160.0f);
        float le = z.loop_end > z.loop_start ? z.loop_end : (float)t1;
        if (ImGui::SliderFloat("##le", &le, (float)t0, (float)t1, "end %.3f s")) { z.loop_end = std::max(le, z.loop_start + 0.01f);  changed = true; }
        ImGui::SameLine();
        if (ImGui::Button("Whole sound")) { z.loop_start = (float)t0;  z.loop_end = (float)t1;  changed = true; }
    }

    // the shape of each note
    ImGui::Spacing();
    ImGui::TextDisabled("Each note");
    const float x0 = ImGui::GetCursorPosX(), half = ImGui::GetContentRegionAvail().x * 0.5f;     // two columns: the sliders shrink with the window, nothing is cut off
    const float lw = ImGui::CalcTextSize("Filter time").x + ImGui::GetStyle().ItemInnerSpacing.x;
    const float sw = std::max(60.0f, half - lw - ImGui::GetStyle().ItemSpacing.x);
    ImGui::SetNextItemWidth(sw);  if (ImGui::SliderFloat("Attack", &k.attack, 0.0f, 3.0f, "%.3f s", ImGuiSliderFlags_Logarithmic)) changed = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How long the note takes to fade in.");
    ImGui::SameLine(x0 + half);
    ImGui::SetNextItemWidth(sw);  if (ImGui::SliderFloat("Decay", &k.decay, 0.001f, 8.0f, "%.3f s", ImGuiSliderFlags_Logarithmic)) changed = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How long it takes to settle from full volume down to the Sustain level while the key is held.");
    ImGui::SetNextItemWidth(sw);  if (ImGui::SliderFloat("Sustain", &k.sustain, 0.0f, 1.0f, "%.2f")) changed = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The volume it stays at while the key is held (1 = full, 0 = it dies away by itself).");
    ImGui::SameLine(x0 + half);
    ImGui::SetNextItemWidth(sw);  if (ImGui::SliderFloat("Release", &k.release, 0.001f, 8.0f, "%.3f s", ImGuiSliderFlags_Logarithmic)) changed = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How long the sound rings out after the key is let go.");

    // filter and pitch envelope
    ImGui::Spacing();
    ImGui::TextDisabled("Filter and pitch");
    ImGui::SetNextItemWidth(sw);  if (ImGui::SliderFloat("Cutoff", &k.cutoff, 20.0f, 20000.0f, k.cutoff >= 19999.0f ? "off" : "%.0f Hz", ImGuiSliderFlags_Logarithmic)) changed = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A low-pass filter: cuts the high tones above this pitch, so the sound gets duller. All the way right = no filter.");
    ImGui::SameLine(x0 + half);
    ImGui::SetNextItemWidth(sw);  if (ImGui::SliderFloat("Resonance", &k.reso, 0.0f, 1.0f, "%.2f")) changed = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Boosts the tones right at the cutoff: a thin, whistling or \"wow\" colour. High values ring.");
    ImGui::SetNextItemWidth(sw);  if (ImGui::SliderFloat("Filter env", &k.fenv, -6.0f, 6.0f, "%+.1f oct")) changed = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How far each note opens (+) or closes (-) the filter at its start, in octaves of the cutoff. It then falls back to the Cutoff over the time on the right. 0 = off.");
    ImGui::SameLine(x0 + half);
    ImGui::SetNextItemWidth(sw);  if (ImGui::SliderFloat("Filter time", &k.fdec, 0.005f, 5.0f, "%.3f s", ImGuiSliderFlags_Logarithmic)) changed = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How long the filter takes to come back to the Cutoff after the note starts.");
    ImGui::SetNextItemWidth(sw);  if (ImGui::SliderFloat("Pitch env", &k.penv, -24.0f, 24.0f, "%+.1f st")) changed = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Each note starts this many semitones higher (+) or lower (-) and slides to its own pitch: a laser zap, a kick drum thump, a scoop. 0 = off.");
    ImGui::SameLine(x0 + half);
    ImGui::SetNextItemWidth(sw);  if (ImGui::SliderFloat("Pitch time", &k.pdec, 0.005f, 3.0f, "%.3f s", ImGuiSliderFlags_Logarithmic)) changed = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How long the pitch takes to settle.");
    if (ImGui::Button("Reset filter and pitch")) { k.cutoff = 20000.0f; k.reso = 0.0f; k.fenv = 0.0f; k.fdec = 0.5f; k.penv = 0.0f; k.pdec = 0.1f;  changed = true; }

    // level
    ImGui::SetNextItemWidth(sw);
    if (ImGui::SliderFloat("Volume", &z.gain, 0.0f, 4.0f, "%.2f")) changed = true;
    ImGui::SameLine(x0 + half);
    if (ImGui::Button("Normalize")) {
        const float pkv = data->peak();
        if (pkv > 1e-4f) { z.gain = std::clamp(0.9f / pkv, 0.1f, 4.0f);  changed = true; }
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Makes the loudest point of the sound 90 %% of full scale (at a velocity of 127).");

    // the keys that play it
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Keys");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The keys this sound answers. Sounds may overlap (they then play together, a layer). Far from the root key a sound gets thin or chipmunk-like: that is what more sounds are for.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    if (ImGui::DragInt("##lo", &z.lo, 0.2f, 0, 127, "%d")) { z.lo = std::clamp(z.lo, 0, z.hi);  changed = true; }
    ImGui::SameLine(); ImGui::Text("%s", pitch_text(z.lo).c_str());
    ImGui::SameLine(); ImGui::Text("to");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    if (ImGui::DragInt("##hi", &z.hi, 0.2f, 0, 127, "%d")) { z.hi = std::clamp(z.hi, z.lo, 127);  changed = true; }
    ImGui::SameLine(); ImGui::Text("%s", pitch_text(z.hi).c_str());
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Velocity");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How hard the key must be pressed for this sound (1 to 127). Put a soft and a hard recording of the same note on the same keys and give them different velocity ranges (a velocity layer): soft playing then sounds soft, not just quieter. Two sounds with the same root key split the range by themselves when you add them. A velocity nobody covers plays the nearest layer.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    if (ImGui::DragInt("##vlo", &z.vlo, 0.2f, 1, 127, "%d")) { z.vlo = std::clamp(z.vlo, 1, z.vhi);  changed = true; }
    ImGui::SameLine(); ImGui::Text("to");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    if (ImGui::DragInt("##vhi", &z.vhi, 0.2f, 1, 127, "%d")) { z.vhi = std::clamp(z.vhi, z.vlo, 127);  changed = true; }

    // try it
    ImGui::Spacing();
    ImGui::TextDisabled("Try it (click and hold; the computer keyboard and a MIDI keyboard play the channel as always)");
    {
        int rmin = 127, rmax = 0;
        for (const Synth::SampleZoneCfg& q : k.zones) { rmin = std::min(rmin, q.root);  rmax = std::max(rmax, q.root); }
        const int count = std::clamp(rmax - rmin + 25, 37, 73);
        const int first = std::clamp(rmin - 12, 0, 127 - (count - 1));
        const float kw = std::max(14.0f, ImGui::GetContentRegionAvail().x / (float)count), kh = 46.0f;
        const ImVec2 o = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##keys", ImVec2(kw * (float)count, kh));
        const bool active = ImGui::IsItemActive();
        int over = -1;
        if (ImGui::IsItemHovered() || active) over = std::clamp((int)((ImGui::GetIO().MousePos.x - o.x) / kw), 0, count - 1);
        static int sounding = -1;
        if (ImGui::IsItemActivated() && over >= 0) { sounding = first + over;  s.audition_on(sounding, std::clamp(s.ch[c].velocity, 1, 127)); }
        else if (active && over >= 0 && sounding != first + over) { sounding = first + over;  s.audition_on(sounding, std::clamp(s.ch[c].velocity, 1, 127)); }
        if (ImGui::IsItemDeactivated() && sounding >= 0) { s.audition_off();  sounding = -1; }
        ImDrawList* d2 = ImGui::GetWindowDrawList();
        for (int i = 0; i < count; ++i) {
            const int n = first + i, pc = n % 12;
            const bool black = pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
            const ImVec2 p0(o.x + kw * (float)i, o.y), p1(o.x + kw * (float)(i + 1), o.y + kh);
            ImU32 fill = black ? IM_COL32(40, 40, 46, 255) : IM_COL32(225, 225, 230, 255);
            int owner = -1, root_of = -1;                                      // which sound plays this key (the first), and whose root key it is
            for (int i2 = 0; i2 < (int)k.zones.size(); ++i2) {
                const Synth::SampleZoneCfg& q = k.zones[(size_t)i2];
                if (owner < 0 && n >= q.lo && n <= q.hi) owner = i2;
                if (root_of < 0 && n == q.root) root_of = i2;
            }
            if (owner < 0) fill = IM_COL32(110, 110, 116, 255);
            else if (owner == sel) fill = black ? IM_COL32(70, 90, 120, 255) : IM_COL32(190, 215, 245, 255);
            if (root_of >= 0) fill = root_of == sel ? ImGui::GetColorU32(ImGuiCol_PlotHistogram) : ImGui::GetColorU32(ImGuiCol_PlotLines);
            if (n == sounding) fill = ImGui::GetColorU32(ImGuiCol_ButtonActive);
            d2->AddRectFilled(p0, p1, fill);
            d2->AddRect(p0, p1, IM_COL32(20, 20, 24, 255));
            if (pc == 0) { char t[16];  std::snprintf(t, sizeof t, "C%d", n / 12 - 1);  d2->AddText(ImVec2(p0.x + 2.0f, p1.y - 16.0f), IM_COL32(10, 10, 10, 255), t); }
            if (root_of >= 0) { char t[16];  std::snprintf(t, sizeof t, "%d", root_of + 1);  d2->AddText(ImVec2(p0.x + 2.0f, p0.y + 2.0f), IM_COL32(255, 255, 255, 255), t); }
        }
        ImGui::TextDisabled("Numbered keys = the root keys of the sounds. Blue keys = the keys of the sound you are editing. Grey keys play nothing.");
    }
    ImGui::PopTextWrapPos();
    if (changed) {
        const float e1 = z.end > z.start ? z.end : (float)secs;                      // the loop stays inside the part that plays
        if (z.loop_start < z.start) z.loop_start = z.start;
        if (z.loop_end > e1) z.loop_end = e1;
        if (z.loop && z.loop_end <= z.loop_start) { z.loop_start = z.start;  z.loop_end = e1; }
        s.apply_sample(c);
    }
}
