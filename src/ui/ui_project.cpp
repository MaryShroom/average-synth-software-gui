#include "ui_internal.h"
#include "preset_ui.h"
#include "audiorec.h"

// ---------------------------------------------------------------- project tab (in-app file browser)

static ImGui::FileBrowser fb_open(ImGuiFileBrowserFlags_CloseOnEsc);
static ImGui::FileBrowser fb_import(ImGuiFileBrowserFlags_CloseOnEsc);
static ImGui::FileBrowser fb_font(ImGuiFileBrowserFlags_CloseOnEsc);
static ImGui::FileBrowser fb_save(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir |
ImGuiFileBrowserFlags_CloseOnEsc);
static ImGui::FileBrowser fb_midi(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir |
ImGuiFileBrowserFlags_CloseOnEsc);
static ImGui::FileBrowser fb_wav(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir |
ImGuiFileBrowserFlags_CloseOnEsc);
static ImGui::FileBrowser fb_pkg_save(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir | ImGuiFileBrowserFlags_CloseOnEsc);   // Export package
static ImGui::FileBrowser fb_pkg_open(ImGuiFileBrowserFlags_CloseOnEsc);                                                                         // Import package
enum SaveKind { SAVE_PROJECT, SAVE_MIDI, SAVE_WAV, SAVE_EQ, SAVE_PACKAGE, SAVE_PADS, SAVE_PRESET };
static pkg::Job g_pkg;                                    // the package being made or opened (a background thread; the box is drawn in package_poll)
static bool     g_pkg_open_popup = false;
static bool     pending_pkg = false;                      // the "Discard changes?" box is for opening a package

static fs::path pending_path;             // a save target that already exists, waiting for "Replace?"
static bool     pending_new  = false;     // ... or "New" is what waits for it
void ui_file_dropped(const std::string& path, int x, int y) { g_drop_path = path;  g_drop_x = x;  g_drop_y = y; }

bool sample_extension_ok(const fs::path& p) {
    std::string e = p.extension().string();
    for (char& c : e) c = (char)std::tolower((unsigned char)c);
    return e == ".wav" || e == ".flac" || e == ".mp3";
}

// Puts the file on a pad as a sample (the pad keeps its mode / start / volume when it already was a sample pad) and loads it now.
static void apply_pad_sample(Synth& s, int bank, int idx, const fs::path& p, bool quiet = false) {
    Pad& pd = s.pads.pad[bank][idx];
    if (pd.type != PAD_SAMPLE) { pd = Pad{};  pd.type = PAD_SAMPLE; }
    pd.path = p.string();
    g_sample_dir = p.parent_path();
    audio_sample_set_sends(bank * PAD_COUNT + idx, pd.send_rev, pd.send_cho, pd.send_x[0], pd.send_x[1]);
    std::string msg;  double secs = 0.0;
    const int st = audio_sample_ensure(bank * PAD_COUNT + idx, pd.path, &msg, &secs);
    char t[200];
    if (quiet && st != 2) return;                                                  // Collect samples: one summary at the end
    if (st == 2) ui_toast(msg, true);
    else if (!msg.empty()) ui_toast(msg, false);                                  // a warning (cut at 120 s)
    else { std::snprintf(t, sizeof t, "Pad %d, bank %c: %s (%.1f s)", idx + 1, 'A' + bank, p.filename().string().c_str(), secs);  ui_toast(t, false); }
}
static double g_copy_t0 = 0.0;
static bool   g_copy_popup = false;

void ui_sample_copy_shutdown() { g_copy.cancel();  g_copy.join(); }

void set_pad_sample(Synth& s, int bank, int idx, const fs::path& p) {
    g_sample_dir = p.parent_path();
    if (!g_prefs.smp_copy || smpdir::inside(p)) { apply_pad_sample(s, bank, idx, p);  return; }
    std::string err;
    if (g_copy.running()) { ui_toast("Still copying " + g_copy.src().filename().string() + ", try again in a moment", true);  return; }
    g_copy.finish();
    if (!g_copy.start(p, bank, idx, err)) { ui_toast(err + " - using the file where it is", true);  apply_pad_sample(s, bank, idx, p);  return; }
    g_copy_t0 = ImGui::GetTime();  g_copy_popup = false;  g_sample_copy_busy = true;
}

void collect_start(Synth& s) {
    if (g_col.on) return;
    if (g_copy.running() || smpdir::dir().empty()) { ui_toast("Can't collect samples now", true);  return; }
    g_col = CollectJob();
    for (int b = 0; b < PAD_BANKS; ++b)
        for (int i = 0; i < PAD_COUNT; ++i) {
            const Pad& p = s.pads.pad[b][i];
            if (p.type == PAD_SAMPLE && !p.path.empty() && !smpdir::inside(p.path)) g_col.todo.push_back({ b, i });
        }
    g_col.total = (int)g_col.todo.size();
    if (g_col.total == 0) { ui_toast("Nothing to collect: every sample is already in the samples folder", false);  return; }
    std::reverse(g_col.todo.begin(), g_col.todo.end());                          // popped from the back, in pad order
    g_col.on = true;  g_col.open_popup = true;  g_sample_copy_busy = true;
}

static void collect_finish() {
    char t[240];
    std::string extra;
    if (g_col.missing) extra += ", " + std::to_string(g_col.missing) + " file(s) not found";
    if (g_col.failed)  extra += ", " + std::to_string(g_col.failed) + " failed";
    std::snprintf(t, sizeof t, "%s: %d copied, %d already there%s", g_col.cancelled ? "Collect cancelled" : "Samples collected", g_col.copied, g_col.reused, extra.c_str());
    ui_toast(t, g_col.failed > 0);
    g_col.on = false;  g_sample_copy_busy = false;
}

// Starts the next pad's copy (or reuses / skips); returns when a copy is running or the list is empty.
static void collect_next(Synth& s) {
    while (!g_col.todo.empty()) {
        const auto [b, i] = g_col.todo.back();
        g_col.todo.pop_back();
        const fs::path src = s.pads.pad[b][i].path;
        std::error_code ec;
        if (smpdir::inside(src)) continue;                                       // changed meanwhile
        if (!fs::is_regular_file(src, ec)) { ++g_col.missing;  continue; }
        const fs::path same = smpdir::find_identical(smpdir::dir(), src);
        if (!same.empty()) { apply_pad_sample(s, b, i, same, true);  ++g_col.reused;  continue; }
        std::string err;
        if (g_copy.start(src, b, i, err)) return;
        ++g_col.failed;
    }
}

static void collect_poll(Synth& s) {
    if (!g_col.on) return;
    if (g_col.open_popup) { ImGui::OpenPopup("Collecting samples");  g_col.open_popup = false; }
    const int st = g_copy.state();
    if (st == smpdir::Copier::DONE || st == smpdir::Copier::FAILED || st == smpdir::Copier::CANCELLED) {
        const int bank = g_copy.bank(), idx = g_copy.idx();
        const fs::path dst = g_copy.dst();
        g_copy.finish();
        if (st == smpdir::Copier::DONE)        { apply_pad_sample(s, bank, idx, dst, true);  ++g_col.copied; }
        else if (st == smpdir::Copier::FAILED) ++g_col.failed;
        else                                   { g_col.cancelled = true;  g_col.todo.clear(); }
    }
    if (g_copy.state() == smpdir::Copier::IDLE) {
        collect_next(s);
        if (g_copy.state() == smpdir::Copier::IDLE) {                            // nothing left
            if (ImGui::BeginPopupModal("Collecting samples", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) { ImGui::CloseCurrentPopup();  ImGui::EndPopup(); }
            collect_finish();
            return;
        }
    }
    const ImVec2 c = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(c, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Collecting samples", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        const int done = g_col.total - (int)g_col.todo.size();
        ImGui::Text("Copying %s into the samples folder (%d of %d)", g_copy.src().filename().string().c_str(), done, g_col.total);
        ImGui::ProgressBar((float)g_copy.fraction(), ImVec2(380.0f, 0.0f));
        if (ImGui::Button("Cancel")) g_copy.cancel();
        ImGui::EndPopup();
    }
}

static void open_project(Synth& s, const fs::path& p);

// Makes `np` the pad layout (what is switched on, the bank and the channel stay as they are) and loads its samples.
void apply_pad_set(Synth& s, PadSet np) {
    np.enabled = s.pads.enabled;  np.bank = s.pads.bank;  np.channel = s.pads.channel;
    for (int slot = 0; slot < PAD_BANKS * PAD_COUNT; ++slot) audio_sample_ensure(slot, "");
    s.pads = np;
    for (int b = 0; b < PAD_BANKS; ++b)
        for (int i = 0; i < PAD_COUNT; ++i) {
            const Pad& p = s.pads.pad[b][i];
            if (p.type != PAD_SAMPLE) continue;
            audio_sample_set_sends(b * PAD_COUNT + i, p.send_rev, p.send_cho, p.send_x[0], p.send_x[1]);
            audio_sample_ensure(b * PAD_COUNT + i, p.path);
        }
}

static void start_package_import(Synth& s, const fs::path& zip) {
    (void)s;
    pkg::ImportSpec is;
    is.zip = zip;  is.projects_dir = project_dir();  is.samples_dir = smpdir::dir();
    std::string m;
    if (is.samples_dir.empty()) { ui_toast("No home folder for the samples folder", true);  return; }
    if (!g_pkg.start_import(is, m)) ui_toast(m, true);
    else { g_pkg_open_popup = true;  g_sample_copy_busy = true; }
}

// Every frame (top level): the package progress box, and what happens when it ends.
static void package_poll(Synth& s) {
    if (g_pkg.state() == pkg::Job::IDLE) return;
    if (g_pkg_open_popup) { ImGui::OpenPopup("Package");  g_pkg_open_popup = false; }
    const int st = g_pkg.state();
    const ImVec2 c = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(c, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Package", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        ImGui::Text(g_pkg.is_export() ? "Making the package: %s" : "Opening the package: %s", g_pkg.what().c_str());
        ImGui::ProgressBar((float)g_pkg.fraction(), ImVec2(380.0f, 0.0f));
        if (ImGui::Button("Cancel")) g_pkg.cancel();
        if (st != pkg::Job::RUNNING) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (st == pkg::Job::RUNNING) return;
    const bool exporting = g_pkg.is_export();
    const std::string msg = g_pkg.message();
    const pkg::ImportResult res = g_pkg.import_result();
    g_pkg.finish();  g_sample_copy_busy = false;
    if (st != pkg::Job::DONE) { ui_toast(msg, st == pkg::Job::FAILED);  return; }
    ui_toast(msg, false);
    if (exporting) return;
    apply_pad_set(s, res.pads);
    if (res.has_pads) {                                            // the package's pads are also kept as a pads preset (Pads tab > Presets)
        const std::string pn = padpreset::save_unique(res.name, res.pads);
        if (!pn.empty()) ui_toast("Pads saved as the preset \"" + pn + "\"", false);
    }
    open_project(s, res.project);
}

// Every frame (top level): the progress box, and what happens when the copy ends.
static void sample_copy_poll(Synth& s) {
    if (g_col.on) { collect_poll(s);  return; }
    const int st = g_copy.state();
    if (st == smpdir::Copier::IDLE) return;
    if (st == smpdir::Copier::RUNNING && !g_copy_popup && ImGui::GetTime() - g_copy_t0 > 0.3) { ImGui::OpenPopup("Copying sample");  g_copy_popup = true; }
    if (g_copy_popup) {
        const ImVec2 c = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(c, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal("Copying sample", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
            ImGui::Text("Copying %s into the samples folder", g_copy.src().filename().string().c_str());
            ImGui::ProgressBar((float)g_copy.fraction(), ImVec2(340.0f, 0.0f));
            if (ImGui::Button("Cancel")) g_copy.cancel();
            if (st != smpdir::Copier::RUNNING) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    if (st == smpdir::Copier::RUNNING) return;
    const int bank = g_copy.bank(), idx = g_copy.idx();
    const fs::path src = g_copy.src(), dst = g_copy.dst();
    const std::string err = g_copy.error();
    g_copy.finish();  g_copy_popup = false;  g_sample_copy_busy = false;
    if (st == smpdir::Copier::DONE) apply_pad_sample(s, bank, idx, dst);
    else if (st == smpdir::Copier::FAILED) { ui_toast(err + " - using the file where it is", true);  apply_pad_sample(s, bank, idx, src); }
    else ui_toast("Copy cancelled, the pad is unchanged", false);
}

static bool     want_new     = false;     // the New button was pressed (handled in draw_file_dialogs, at the top level)
static bool     want_save    = false;     // Save on the open project was pressed (same reason)
static bool     save_quit    = false;     // ... and the program should quit once it is saved (the quit dialog's Save)
static SaveKind pending_kind = SAVE_PROJECT;
static fs::path pending_open;             // a project (or .mid file) to open, waiting for "Discard changes?"
static bool     pending_midi = false;     // ... and it is a .mid file to import
static bool     quit_after_save = false;  // quit dialog > Save on a never-saved project: quit once the Save As finished
static bool     quit_save_seen  = false;  // ... and the Save As browser has been seen open
static bool     recover_shown   = false;  // the "Recover work?" dialog was opened (once per start)

void open_browser(ImGui::FileBrowser& fb, const char* title, const std::string& ext,
                         const fs::path& dir, const std::string& name) {
    fb.SetTitle(title);
    fb.SetWindowSize(520, 330);
    fb.SetTypeFilters({ ext });
    fb.SetDirectory(dir);
    if (!name.empty()) fb.SetInputName(name);                 // only for the "save" browsers
    fb.Open();
}

// "with soundfont": after a successful Save, the soundfont goes beside the project (background copy; the result comes as a toast).
static void copy_font_after_save(Synth& s, const fs::path& project_file) {
    if (!g_prefs.project_font) return;
    std::string cm;
    const bool started = project_copy_font_start(s, project_file, cm);
    if (!cm.empty()) ui_toast(cm, !started);
}

// The file type chosen in the Project tab: 0 .wav, 1 .flac, 2 .mp3, 3 .ogg
static int audio_type() { return g_prefs.audio_lossy ? 1 + g_prefs.audio_lossy : g_prefs.audio_flac ? 1 : 0; }
static const char* audio_ext() { static const char* const E[] = { ".wav", ".flac", ".mp3", ".ogg" };  return E[audio_type()]; }

static void do_save(Synth& s, const fs::path& p, SaveKind kind) {
    std::string m;
    if (kind == SAVE_MIDI) {
        const bool ok = export_midi(s, p, m, g_prefs.copy_font, g_prefs.mid_format);
        ui_toast(m, !ok);
    } else if (kind == SAVE_WAV) {                                 // renders on a background thread; the progress box follows
        AudioExportOptions o;
        o.format = (WavFormat)std::clamp(g_prefs.wav_format, 0, 2);
        o.flac = p.extension() == ".flac";                         // the file name decides (a typed .flac wins over the box)
        o.lossy = p.extension() == ".mp3" ? 1 : p.extension() == ".ogg" ? 2 : 0;
        o.kbps = g_prefs.audio_kbps;
        o.sample_rate = g_prefs.wav_rate;
        o.normalize = g_prefs.wav_normalize;
        o.speed = std::clamp(g_prefs.export_speed / 100.0, PLAY_SPEED_MIN, PLAY_SPEED_MAX);
        if (!audio_export_start(s, p, o, m)) ui_toast(m, true);
    } else if (kind == SAVE_PADS) {                                // a pads preset (or the pads as they are) as a file to share
        std::string text;
        if (g_pads_export_name.empty() || !padpreset::read_text(g_pads_export_name, text)) text = padpreset::to_text(s.pads);
        const bool ok = padpreset::write_file(p, text, m);
        ui_toast(ok ? "Saved the pads preset " + p.filename().string() : m, !ok);
    } else if (kind == SAVE_PACKAGE) {                             // a background job; the progress box follows
        pkg::ExportSpec es;
        es.zip = p;
        es.project_name = (s.project_path.empty() ? p.stem() : s.project_path.stem()).string() + ".asproj";
        es.project_text = project_to_text(s);
        es.pads = s.pads;
        for (int ch = 0; ch < arec::CHANNELS; ++ch) for (const arec::Take& t : arec::g_chan[ch].takes) es.take_files.push_back(t.file);   // the audio takes
        for (int ch = 0; ch < Synth::NUM_CHANNELS; ++ch) for (const Synth::SampleZoneCfg& z : s.ch[ch].smp.zones) if (z.file.find('/') == std::string::npos) es.take_files.push_back(z.file);   // the channels' own sounds (files in the samples folder)
        es.take_dir = smpdir::dir();
        if (g_prefs.pkg_font && s.font_index >= 0 && s.font_index < (int)s.fonts.size()) es.font = s.fonts[(size_t)s.font_index];
        if (!g_pkg.start_export(es, m)) ui_toast(m, true);
        else { g_pkg_open_popup = true;  g_sample_copy_busy = true; }
    } else if (kind == SAVE_PRESET) {                              // a channel / mixer preset file: a copy of it
        std::error_code ec;
        fs::copy_file(g_preset_export_src, p, fs::copy_options::overwrite_existing, ec);
        g_eq_io_dir = p.parent_path();
        ui_toast(ec ? "Can't write " + p.filename().string() : "Exported preset " + p.filename().string(), (bool)ec);
    } else if (kind == SAVE_EQ) {                                  // the equalizer bands as they are now
        FxSettings f;  fx_get(f);
        const bool ok = eqp::write_file(p, g_eq_target < 0 ? f.eq : f.ch_eq[g_eq_target], m);
        g_eq_io_dir = p.parent_path();
        ui_toast(ok ? "Exported equalizer preset " + p.filename().string() : m, !ok);
    } else if (save_project(s, p, m)) {
        s.project_path = p;
        copy_font_after_save(s, p);
        if (quit_after_save) { quit_after_save = false;  quit_save_seen = false;  s.quit_now = true; }
    }
    s.status = m;
}

// Writes the open project to its own file (the soundfont check happens before, in draw_file_dialogs).
static void save_current(Synth& s) {
    std::string m;
    const bool ok = save_project(s, s.project_path, m);
    s.status = m;
    if (ok) copy_font_after_save(s, s.project_path);
    if (ok && save_quit) s.quit_now = true;
    save_quit = false;
}

static void do_new(Synth& s) {
    std::string m;
    new_project(s, m);
    s.status = m;
}

static MidiImportOpts g_imp_opts;          // the last choice in the Import MIDI box
static fs::path       g_imp_file;          // the file picked, while the box is open
static bool           g_imp_open = false, g_imp_discard = false;

static void do_import(Synth& s, const fs::path& p) {
    std::string m;
    const bool ok = import_midi(s, p, m, g_imp_opts);
    s.status = m;
    if (!ok) ui_toast(m, true);
}

static void open_project(Synth& s, const fs::path& p) {
    const int idx = project_font_index(s, p);                      // the file needs another (installed) soundfont: that load is slow
    if (idx >= 0) {                                                // so show the "Loading ..." box first; the main loop opens it afterwards
        s.pending_project = p;
        s.pending_font = idx;
        s.pending_font_shown = false;
        return;
    }
    project_open(s, p);
}

// Adds the extension if the user left it off, and asks before replacing an existing file.
static void request_save(Synth& s, fs::path p, SaveKind kind) {
    static std::string preset_ext;
    if (kind == SAVE_PRESET) preset_ext = g_preset_export_src.extension().string();
    const char* ext = kind == SAVE_PRESET ? preset_ext.c_str() : kind == SAVE_PADS ? padpreset::EXT : kind == SAVE_PACKAGE ? ".zip" : kind == SAVE_MIDI ? ".mid" : kind == SAVE_WAV ? audio_ext() : kind == SAVE_EQ ? eqp::EXT : ".asproj";
    if (kind == SAVE_WAV && (p.extension() == ".wav" || p.extension() == ".flac" || p.extension() == ".mp3" || p.extension() == ".ogg")) { /* the name decides */ }
    else if (p.extension() != ext) p += ext;
    std::error_code ec;
    if (fs::exists(p, ec)) {
        pending_path = p;
        pending_kind = kind;
        ImGui::OpenPopup("Replace file?");
    } else {
        do_save(s, p, kind);
    }
}

// ---- toast: a small message in the bottom-right corner that fades out ----
static std::string g_toast_text;
static bool        g_toast_error = false;
static double      g_toast_until = 0.0;
static constexpr double TOAST_SECONDS = 4.5;

void ui_toast(const std::string& text, bool error) {
    if (text.empty()) return;
    g_toast_text = text;
    g_toast_error = error;
    g_toast_until = ImGui::GetTime() + (error ? TOAST_SECONDS + 2.0 : TOAST_SECONDS);
}

bool ui_toast_active() { return !g_toast_text.empty() && ImGui::GetTime() < g_toast_until; }

// The status messages the program writes (s.status) are shown as notifications, not in the footer. A message that is only the transport state, which
// the Play / Rec buttons already show, is left out; a refusal or a failure is red and stays a little longer.
void status_to_toast(const Synth& s) {
    static std::string last = s.status;                    // the first frame: what is there already is not news
    if (s.status == last) return;
    last = s.status;
    if (last.empty() || last == "Playing..." || last == "Recording..." || last == "Finished playing") return;
    static const char* PROBLEM[] = { "Failed", "Could not", "Too many", "That is too", "Nothing", "Move the playhead", "This kit has no sound", "Recording:" };
    bool problem = false;
    for (const char* p : PROBLEM) if (last.compare(0, std::strlen(p), p) == 0) problem = true;
    if (g_toast_text == last && ui_toast_active()) return;   // the code that set the status already raised this one (with its own colour)
    ui_toast(last, problem);
    if (!problem) g_toast_until = ImGui::GetTime() + 2.5;   // short ones (a volume step, an octave) go quickly
}

void draw_toast() {
    if (!ui_toast_active()) return;
    const double left = g_toast_until - ImGui::GetTime();
    const float alpha = (float)std::clamp(left / 0.6, 0.0, 1.0);          // fades during the last 0.6 s
    const ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();                       // above every window, the footer included
    const float wrap = io.DisplaySize.x * 0.6f;
    const ImVec2 ts = ImGui::CalcTextSize(g_toast_text.c_str(), nullptr, false, wrap);
    const ImVec2 sz(ts.x + 24.0f, ts.y + 16.0f);
    const ImVec2 p1(io.DisplaySize.x - 14.0f, io.DisplaySize.y - 44.0f), p0(p1.x - sz.x, p1.y - sz.y);
    auto a8 = [&](float f) { return (int)(255.0f * f * alpha); };
    dl->AddRectFilled(p0, p1, TCA(TOAST_BG, a8(0.95f)));
    dl->AddRect(p0, p1, g_toast_error ? TCA(TOAST_ERR, a8(1)) : TCA(TOAST_OK, a8(1)));
    dl->AddText(nullptr, 0.0f, ImVec2(p0.x + 12.0f, p0.y + 8.0f), g_toast_error ? TCA(TOAST_ERR_TEXT, a8(1)) : TCA(TOAST_OK_TEXT, a8(1)),
                g_toast_text.c_str(), nullptr, wrap);
}

// ---- audio export: picks up the result, and shows the progress box while it renders ----
static void draw_export_modal(Synth& s) {
    std::string msg;
    bool ok = false;
    if (audio_export_poll(msg, ok)) { s.status = msg; ui_toast(msg, !ok); }
    if (project_copy_font_poll(msg, ok)) ui_toast(msg, !ok);
    static bool shown = false;
    if (audio_export_running() && !shown) { ImGui::OpenPopup("Exporting audio"); shown = true; }
    center_next_window();
    if (ImGui::BeginPopupModal("Exporting audio", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        if (!audio_export_running()) {
            ImGui::CloseCurrentPopup();
            shown = false;
        } else {
            ImGui::Text("Rendering %s", audio_export_file().c_str());
            ImGui::Spacing();
            const float p = audio_export_progress();
            char label[16];
            std::snprintf(label, sizeof label, "%.0f%%", p * 100.0f);
            ImGui::ProgressBar(p, ImVec2(ImGui::GetFontSize() * 22.0f, 0.0f), label);
            ImGui::Spacing();
            ImGui::TextDisabled("It renders much faster than the song plays.");
            if (ImGui::Button("Cancel", ImVec2(100, 0))) audio_export_cancel();
        }
        ImGui::EndPopup();
    }
}

// Call once per frame at the top level of the window (not inside a child).
void ui_font_browser_open() {
    std::error_code ec;
    open_browser(fb_font, "Add a font (.ttf)", ".ttf", fs::is_directory("/usr/share/fonts", ec) ? fs::path("/usr/share/fonts") : project_dir());
    fb_font.SetTypeFilters({ ".ttf", ".TTF" });
}

void draw_file_dialogs(Synth& s) {
    fb_open.Display();
    fb_import.Display();
    fb_font.Display();
    fb_save.Display();
    fb_midi.Display();
    fb_wav.Display();
    fb_eq_import.Display();
    fb_eq_export.Display();
    fb_preset_import.Display();
    fb_preset_export.Display();
    fb_theme_import.Display();
    fb_theme_export.Display();
    fb_pkg_save.Display();
    fb_pkg_open.Display();
    fb_pads_save.Display();
    fb_pads_open.Display();
    fb_addtake.Display();
    if (fb_addtake.HasSelected()) {                                // Audio tab: a sound file as a take, at the start position
        const fs::path p = fb_addtake.GetSelected();
        fb_addtake.ClearSelected();
        if (!sample_extension_ok(p)) ui_toast("Use a WAV, FLAC or MP3 file", true);
        else {
            const int64_t at = s.paused() ? ticks_to_frames(s.paused_tick) : ticks_to_frames(s.play_from);
            const std::string err = arec::add_take(g_addtake_ch, p, at);
            if (!err.empty()) ui_toast(err, true);
        }
    }
    fb_relink.Display();
    fb_sfdir.Display();
    if (fb_sfdir.HasSelected()) {                                  // Settings > SoundFonts: a folder to search too
        const std::string d = fb_sfdir.GetSelected().string();
        fb_sfdir.ClearSelected();
        soundfont_dirs_edit_begin();
        if (std::find(g_prefs.sf_dirs.begin(), g_prefs.sf_dirs.end(), d) == g_prefs.sf_dirs.end()) g_prefs.sf_dirs.push_back(d);
        soundfonts_rescan(s);
    }
    if (fb_relink.HasSelected()) {                                 // Audio tab: a file for a take that lost its own
        const fs::path p = fb_relink.GetSelected();
        fb_relink.ClearSelected();
        if (!sample_extension_ok(p)) ui_toast("Use a WAV, FLAC or MP3 file", true);
        else {
            const std::string err = arec::relink_take(g_relink_ch, g_relink_idx, p);
            if (!err.empty()) ui_toast(err, true);
        }
    }
    fb_sample.Display();
    if (fb_sample.HasSelected()) {
        const fs::path p = fb_sample.GetSelected();
        fb_sample.ClearSelected();
        if (sample_extension_ok(p)) set_pad_sample(s, g_sample_bank, g_sample_idx, p);
        else ui_toast("Use a WAV, FLAC or MP3 file", true);
    }
    sampler_browser_poll(s);
    sample_copy_poll(s);
    package_poll(s);

    if (fb_pads_save.HasSelected()) {
        const fs::path p = fb_pads_save.GetSelected();
        fb_pads_save.ClearSelected();
        request_save(s, p, SAVE_PADS);
    }
    if (fb_pads_open.HasSelected()) {                              // a .pads file: kept in the presets and loaded
        const fs::path p = fb_pads_open.GetSelected();
        fb_pads_open.ClearSelected();
        PadSet np;  int missing = 0;  std::string err;
        const std::string name = padpreset::import_file(p, np, missing, err);
        if (name.empty()) ui_toast(err, true);
        else {
            apply_pad_set(s, np);
            g_preset_current = name;
            ui_toast("Pads: " + name + (missing ? " (" + std::to_string(missing) + " sample file(s) not found)" : std::string()), missing > 0);
        }
    }
    if (fb_pkg_save.HasSelected()) {
        const fs::path p = fb_pkg_save.GetSelected();
        fb_pkg_save.ClearSelected();
        request_save(s, p, SAVE_PACKAGE);
    }
    if (fb_pkg_open.HasSelected()) {
        const fs::path p = fb_pkg_open.GetSelected();
        fb_pkg_open.ClearSelected();
        project_tick(s, true);
        if (s.dirty) { pending_open = p;  pending_new = false;  pending_midi = false;  pending_pkg = true;  ImGui::OpenPopup("Discard changes?"); }
        else start_package_import(s, p);
    }

    if (fb_open.HasSelected()) {
        const fs::path p = fb_open.GetSelected();
        fb_open.ClearSelected();
        project_tick(s, true);                                        // are there unsaved changes right now?
        if (s.dirty) { pending_open = p;  pending_new = false;  pending_midi = false;  pending_pkg = false;  ImGui::OpenPopup("Discard changes?"); }
        else open_project(s, p);
    }
    if (fb_font.HasSelected()) {                                  // Settings > Theme > Add font file...
        const std::string p = fb_font.GetSelected().string();
        fb_font.ClearSelected();
        std::string r;
        if (ui_font_install(p, r)) { theme::g_theme.font = r;  theme::touch();  ui_toast("Font added: " + r, false); }
        else ui_toast(r, true);
    }
    if (fb_import.HasSelected()) {
        const fs::path p = fb_import.GetSelected();
        fb_import.ClearSelected();
        project_tick(s, true);
        g_imp_file = p;  g_imp_open = true;                       // Replace or Add: asked in the box below
    }
    if (want_save) {
        want_save = false;
        if (!s.lost_font.empty()) ImGui::OpenPopup("Replace soundfont?");   // the file names a soundfont this computer lacks
        else save_current(s);
    }
    center_next_window();
    if (ImGui::BeginPopupModal("Replace soundfont?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const std::string now = s.font_index >= 0 ? s.fonts[s.font_index].filename().string() : std::string("the current soundfont");
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextWrapped("This project was made with the soundfont \"%s\", which is not installed.", s.lost_font.c_str());
        ImGui::Spacing();
        ImGui::TextWrapped("Saving will replace it with \"%s\" in %s.", now.c_str(), s.project_path.filename().string().c_str());
        ImGui::TextDisabled("Use Save As to keep the original file as it is.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::Button("Save anyway", ImVec2(110, 0))) { save_current(s);  ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110, 0))) { save_quit = false;  ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
    if (want_new) {
        want_new = false;
        project_tick(s, true);
        if (s.dirty) { pending_new = true;  pending_midi = false;  pending_pkg = false;  ImGui::OpenPopup("Discard changes?"); }
        else do_new(s);
    }
    if (fb_save.HasSelected()) {
        const fs::path p = fb_save.GetSelected();
        fb_save.ClearSelected();
        request_save(s, p, SAVE_PROJECT);
    }
    if (fb_midi.HasSelected()) {
        const fs::path p = fb_midi.GetSelected();
        fb_midi.ClearSelected();
        request_save(s, p, SAVE_MIDI);
    }
    if (fb_wav.HasSelected()) {
        const fs::path p = fb_wav.GetSelected();
        fb_wav.ClearSelected();
        request_save(s, p, SAVE_WAV);
    }
    if (fb_eq_export.HasSelected()) {
        const fs::path p = fb_eq_export.GetSelected();
        fb_eq_export.ClearSelected();
        request_save(s, p, SAVE_EQ);
    }
    if (fb_preset_export.HasSelected()) {
        const fs::path p = fb_preset_export.GetSelected();
        fb_preset_export.ClearSelected();
        request_save(s, p, SAVE_PRESET);
    }
    if (fb_theme_export.HasSelected()) {                           // the working theme (unsaved colour edits included) as one .theme file
        fs::path p = fb_theme_export.GetSelected();
        fb_theme_export.ClearSelected();
        g_eq_io_dir = p.parent_path();
        if (p.extension() != theme::EXT) p += theme::EXT;
        ui_toast(theme::write_file(p, theme::g_theme) ? "Theme exported: " + p.filename().string() : "Could not write " + p.filename().string(), !fs::exists(p));
    }
    if (fb_theme_import.HasSelected()) {                           // a .theme file: a copy goes to the saved themes (never over an old one) and is loaded
        const fs::path p = fb_theme_import.GetSelected();
        fb_theme_import.ClearSelected();
        g_eq_io_dir = p.parent_path();
        std::string text, base;
        theme::Theme probe;
        if (!theme::read_file(p, text)) ui_toast("Can't read " + p.filename().string() + " (a theme file is plain text, under 64 KB)", true);
        else if (!theme::from_text(text, probe, &base)) ui_toast(p.filename().string() + " is not a theme file", true);
        else {
            theme::Theme t;  theme::builtin(base == "light" ? "Light" : "Dark", t);
            theme::from_text(text, t);
            std::string nm = theme::clean_name(p.stem().string());  if (nm.empty()) nm = "Imported";
            if (theme::is_builtin(nm)) nm += " (imported)";
            std::string first = nm;
            for (int i = 2; fs::exists(theme::dir() / (nm + theme::EXT)) && i < 1000; ++i) nm = first + " (" + std::to_string(i) + ")";
            t.name = nm;
            if (theme::write_file(theme::dir() / (nm + theme::EXT), t)) {
                theme::select(nm);  g_prefs.theme = theme::g_current;  g_theme_list_dirty = true;
                ui_toast("Theme imported as \"" + nm + "\"", false);
            } else ui_toast("Could not save the imported theme", true);
        }
    }
    if (fb_preset_import.HasSelected()) {                          // a channel or a mixer preset: the kind is read from the file, a copy goes to the saved presets
        const fs::path p = fb_preset_import.GetSelected();
        fb_preset_import.ClearSelected();
        g_eq_io_dir = p.parent_path();
        std::string m, text;
        {
            std::error_code ec;
            const auto size = fs::file_size(p, ec);
            std::ifstream f(p, std::ios::binary);
            if (ec || !f || size > 1024 * 1024) m = "Can't read " + p.filename().string() + " as a preset";
            else { std::stringstream ss;  ss << f.rdbuf();  text = ss.str(); }
        }
        if (!m.empty()) ui_toast(m, true);
        else {
            std::string stem = p.stem().string();
            mixp::Preset mp;  chp::Preset cp;
            if (mixp::parse(text, mp, m)) {
                std::string nm = mixp::clean_name(stem);  if (nm.empty()) nm = "Imported";
                std::string base = nm;  for (int i = 2; mixp::exists(nm) && i < 1000; ++i) nm = base + " (" + std::to_string(i) + ")";
                std::string m2;
                ui_toast(mixp::save(nm, mp, m2) ? "Imported mixer preset as \"" + nm + "\"" : m2, !m2.empty());
            } else if (chp::parse(text, cp, m)) {
                std::string nm = chp::clean_name(stem);  if (nm.empty()) nm = "Imported";
                std::string base = nm;  for (int i = 2; chp::exists(nm) && i < 1000; ++i) nm = base + " (" + std::to_string(i) + ")";
                std::string m2;
                ui_toast(chp::save(nm, cp, m2) ? "Imported channel preset as \"" + nm + "\"" : m2, !m2.empty());
            } else ui_toast(p.filename().string() + " is not a channel or mixer preset", true);
        }
    }
    if (fb_eq_import.HasSelected()) {                              // the file's bands go into the equalizer (it is switched on) and are kept in the preset list
        const fs::path p = fb_eq_import.GetSelected();
        fb_eq_import.ClearSelected();
        g_eq_io_dir = p.parent_path();
        FxSettings f;  fx_get(f);
        std::string m;
        fx::EqParams& tgt = g_eq_target < 0 ? f.eq : f.ch_eq[g_eq_target];
        if (eqp::read_file(p, tgt, m)) {
            tgt.on = true;  fx_set(f);
            std::string nm = eqp::clean_name(p.stem().string());
            if (nm.empty()) nm = "Imported";
            nm = eqp::free_name(nm);
            std::string m2;
            ui_toast(eqp::save(nm, tgt, m2) ? "Imported equalizer preset as \"" + nm + "\"" : "Imported the equalizer preset, but could not keep a copy: " + m2, false);
        } else ui_toast(m, true);
    }
    draw_export_modal(s);

    // quit dialog's "Save" on a never-saved project: forget the quit if the Save As was cancelled
    if (quit_after_save) {
        if (fb_save.IsOpened()) quit_save_seen = true;
        else if (quit_save_seen && !ImGui::IsPopupOpen("Replace file?")) { quit_after_save = false;  quit_save_seen = false; }
    }

    // a soundfont change would lose wished instruments: list them, then Apply (the nearest / the default sounds, the wish is kept) or Cancel
    if (s.font_ask >= 0 && !ImGui::IsPopupOpen("Instruments missing")) ImGui::OpenPopup("Instruments missing");
    center_next_window();
    if (ImGui::BeginPopupModal("Instruments missing", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) { s.font_ask = -1;  ImGui::CloseCurrentPopup(); }
        const std::string name = s.font_ask >= 0 && s.font_ask < (int)s.fonts.size() ? s.fonts[s.font_ask].filename().string() : std::string("The soundfont");
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
        ImGui::TextWrapped("\"%s\" does not have %d of the instruments in use:", name.c_str(), (int)s.font_ask_list.size());
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::BeginTable("##missing", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY,
                              ImVec2(0, std::min(10.0f, (float)s.font_ask_list.size() + 1.0f) * ImGui::GetFrameHeightWithSpacing()))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Channel", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Channel 16 (empty)").x + 12.0f);
            ImGui::TableSetupColumn("Instrument now", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 14.0f);
            ImGui::TableSetupColumn("Will sound like", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 14.0f);
            ImGui::TableHeadersRow();
            for (const Synth::InstrMiss& m : s.font_ask_list) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%s%s", ch_text(s, m.channel).c_str(), s.tracks[m.channel].notes.empty() ? " (empty)" : "");
                ImGui::TableNextColumn();
                if (m.want_name.empty()) ImGui::Text("%s %d", m.bank == 128 ? "Drum kit" : "Program", m.prog);
                else                     ImGui::TextUnformatted(m.want_name.c_str());
                ImGui::TableNextColumn();
                const char* kind = m.substituted ? "nearest: " : "default: ";
                if (m.to_name.empty()) ImGui::Text("%sthe first instrument", kind);
                else                   ImGui::Text("%s%s", kind, m.to_name.c_str());
            }
            ImGui::EndTable();
        }
        ImGui::Spacing();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
        ImGui::TextDisabled("Apply loads the soundfont and gives those channels the instrument shown. Your choices are kept: switching back to "
                            "a soundfont that has them brings them back. Cancel leaves everything as it is.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::Button("Apply", ImVec2(110, 0))) {
            const int next = s.font_ask;
            s.font_ask = -1;
            s.request_soundfont(next, true);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110, 0))) { s.font_ask = -1;  ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }

    // a project asked for a soundfont that is not installed: it was opened with the current one instead
    static std::string font_notice;
    if (!s.missing_font.empty()) { font_notice = s.missing_font;  s.missing_font.clear();  ImGui::OpenPopup("Soundfont missing"); }
    center_next_window();
    if (ImGui::BeginPopupModal("Soundfont missing", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const std::string now = s.font_index >= 0 ? s.fonts[s.font_index].filename().string() : std::string("the current soundfont");
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextWrapped("This project uses the soundfont \"%s\", which is not installed on this computer.", font_notice.c_str());
        ImGui::Spacing();
        ImGui::TextWrapped("It was opened with \"%s\" instead, so the instruments may sound different.", now.c_str());
        ImGui::Spacing();
        ImGui::TextDisabled("The project is marked as having unsaved changes. Install the soundfont and open the project again to hear it as it was made.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::Button("OK", ImVec2(110, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // window closed (or Esc) with unsaved changes
    if (s.ask_quit) { s.ask_quit = false;  ImGui::OpenPopup("Unsaved changes"); }
    center_next_window();
    if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const bool running = g_transport_running.load();
        ImGui::Text("%s has changes that are not saved.", s.project_path.empty() ? "This project" : s.project_path.filename().string().c_str());
        if (running) ImGui::TextDisabled("Stop playing or recording to save.");
        ImGui::Spacing();
        ImGui::BeginDisabled(running);
        if (ImGui::Button("Save", ImVec2(110, 0))) {
            if (!s.project_path.empty()) {
                want_save = true;  save_quit = true;                      // saved (and quit) at the top level, after the soundfont check
            } else {
                quit_after_save = true;  quit_save_seen = false;
                open_browser(fb_save, "Save project", ".asproj", project_dir(), "untitled.asproj");
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Don't save", ImVec2(110, 0))) { s.quit_now = true;  ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // Import .mid: replace the song, or add the file to it
    if (g_imp_open) { ImGui::OpenPopup("Import MIDI##opts");  g_imp_open = false; }
    if (g_imp_discard) { ImGui::OpenPopup("Discard changes?");  g_imp_discard = false; }
    center_next_window();
    if (ImGui::BeginPopupModal("Import MIDI##opts", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s", g_imp_file.filename().string().c_str());
        ImGui::Spacing();
        int mode = g_imp_opts.add ? 1 : 0;
        ImGui::RadioButton("Replace the song", &mode, 0);
        ImGui::RadioButton("Add to the song", &mode, 1);
        g_imp_opts.add = mode == 1;
        if (g_imp_opts.add) {
            ImGui::Indent(ImGui::GetFrameHeight() * 1.4f);
            int tgt = g_imp_opts.channel + 1;                         // 0 = each on its own channel
            char cur[48];
            if (tgt == 0) snprintf(cur, sizeof cur, "Their own channels");
            else          snprintf(cur, sizeof cur, "Channel %d", tgt);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
            if (ImGui::BeginCombo("Put notes on", cur)) {
                if (ImGui::Selectable("Their own channels", tgt == 0)) g_imp_opts.channel = -1;
                for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
                    char lb[64];
                    const std::string& nm = s.ch[c].name;
                    if (nm.empty()) snprintf(lb, sizeof lb, "Channel %d", c + 1);
                    else            snprintf(lb, sizeof lb, "Channel %d  %s", c + 1, nm.c_str());
                    if (ImGui::Selectable(lb, tgt == c + 1)) g_imp_opts.channel = c;
                }
                ImGui::EndCombo();
            }
            CheckBox("Start at the play position", &g_imp_opts.at_play_from);
            ImGui::TextDisabled("Tempo, time signature and loop stay. A channel that already has notes keeps its instrument.");
            ImGui::Unindent(ImGui::GetFrameHeight() * 1.4f);
        } else {
            ImGui::TextDisabled("Everything comes from the file: notes, tempo, time signature, instruments.");
        }
        ImGui::Spacing();
        if (ImGui::Button("Import", ImVec2(110, 0))) {
            if (!g_imp_opts.add && s.dirty) { pending_open = g_imp_file;  pending_new = false;  pending_midi = true;  pending_pkg = false;  g_imp_discard = true;  ImGui::CloseCurrentPopup(); }
            else { do_import(s, g_imp_file);  ImGui::CloseCurrentPopup(); }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // Open... while the current project has unsaved changes
    center_next_window();
    if (ImGui::BeginPopupModal("Discard changes?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("The current project has changes that are not saved.");
        if (pending_new) ImGui::Text("Start a new project anyway?");
        else             ImGui::Text(pending_midi ? "Import %s anyway?" : "Open %s anyway?", pending_open.filename().string().c_str());
        if (pending_pkg && !pending_new) ImGui::TextDisabled("Its pads replace yours.");
        ImGui::Spacing();
        if (ImGui::Button(pending_new ? "Start new" : pending_midi ? "Import anyway" : "Open anyway", ImVec2(110, 0))) {
            if (pending_new)       do_new(s);
            else if (pending_midi) do_import(s, pending_open);
            else if (pending_pkg)  start_package_import(s, pending_open);
            else                   open_project(s, pending_open);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // an autosave was left behind by a run that did not end normally
    if (!s.recover_file.empty() && !recover_shown) { recover_shown = true;  ImGui::OpenPopup("Recover work?"); }
    center_next_window();
    if (ImGui::BeginPopupModal("Recover work?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("The last session did not close normally.");
        ImGui::Text("Recover the unsaved work from %s ?", s.recover_file.filename().string().c_str());
        ImGui::Spacing();
        if (ImGui::Button("Recover", ImVec2(110, 0))) {
            std::string m;
            project_recover(s, s.recover_file, m);
            s.status = m;
            s.recover_file.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard", ImVec2(110, 0))) {
            std::error_code ec;
            fs::remove(s.recover_file, ec);
            s.recover_file.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    center_next_window();
    if (ImGui::BeginPopupModal("Replace file?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s already exists.", pending_path.filename().string().c_str());
        ImGui::Text("Replace it?");
        ImGui::Spacing();
        if (ImGui::Button("Replace", ImVec2(100, 0))) { do_save(s, pending_path, pending_kind); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void draw_project_tab(Synth& s) {
    static const fs::path default_dir = project_dir();         // ~/AverageSynthSoftware, created once
    const bool locked = g_transport_running.load();
    const fs::path dir = s.project_path.empty() ? default_dir : s.project_path.parent_path();
    const std::string stem = s.project_path.empty() ? "untitled" : s.project_path.stem().string();

    ImGui::Text("Project: %s%s", s.project_path.empty() ? "(not saved yet)" : s.project_path.filename().string().c_str(),
                s.dirty ? "  *  unsaved changes" : "");
    ImGui::Spacing();
    ImGui::SeparatorText("Project");
    ImGui::BeginDisabled(locked);
    if (IconLabelButton(IC_PROJECT_FILE, "New")) want_new = true;
    if (IconLabelButton(IC_PROJECT_FILE, "Open..."))
        open_browser(fb_open, "Open project", ".asproj", dir);
    if (IconLabelButton(IC_PROJECT_FILE, "Save")) {
        if (!s.project_path.empty()) want_save = true;
        else open_browser(fb_save, "Save project", ".asproj", dir, stem + ".asproj");
    }
    if (IconLabelButton(IC_PROJECT_FILE, "Save As..."))
        open_browser(fb_save, "Save project as", ".asproj", dir, stem + ".asproj");
    ImGui::Indent(ImGui::GetFrameHeight() * 1.4f);
    CheckBox("with soundfont##proj", &g_prefs.project_font);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("When saving, also copy the soundfont (.sf2) next to the project file (a big file is copied in the background;\n"
        "nothing is copied when it is already there). Opening a project whose soundfont is not installed\n"
        "looks next to the project first, so the project plays the same on another computer.");
    ImGui::Unindent(ImGui::GetFrameHeight() * 1.4f);
    if (IconLabelButton(IC_PROJECT_FILE, "Export package..."))
        open_browser(fb_pkg_save, "Export package", ".zip", dir, stem + ".zip");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("One .zip with the project, the pad layout and every sample the pads use (and the soundfont, when ticked),\nto move the song to another computer. Import package puts it all back.");
    ImGui::Indent(ImGui::GetFrameHeight() * 1.4f);
    CheckBox("with soundfont##pkg", &g_prefs.pkg_font);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Put the soundfont (.sf2) into the package too. It can be hundreds of MB, so it is off by default;\nwithout it the project opens with an installed soundfont (or asks for one).");
    ImGui::Unindent(ImGui::GetFrameHeight() * 1.4f);
    if (IconLabelButton(IC_PROJECT_FILE, "Import package..."))
        open_browser(fb_pkg_open, "Import package", ".zip", dir);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Opens a package made by Export package: its samples go into the samples folder (a file that is already there is reused),\nits pads replace your pads, and the project opens from <projects>/packages/<name>/ (with its soundfont, if it has one).");
    ImGui::EndDisabled();

    ImGui::Spacing();
    ImGui::SeparatorText("MIDI");
    ImGui::BeginDisabled(locked);
    if (IconLabelButton(IC_MID_FILE, "Import .mid...")) {
        open_browser(fb_import, "Import MIDI", ".mid", dir);
        fb_import.SetTypeFilters({ ".mid", ".midi", ".MID", ".MIDI" });
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Replaces the song with a MIDI file (or adds it to the song, your choice): notes, tempo changes, time signature, instruments, volume, pan, bend,\nmodulation, sustain, reverb / chorus send (CC91 / CC93), tuning and loop markers. Drums (MIDI channel 10) go to a drum kit channel.\nThe effect settings stay as they are. Things this synth cannot play (filter, aftertouch, ...) are listed in the message.\nAsks first when there are unsaved changes.");
    if (IconLabelButton(IC_MID_FILE, "Export .mid..."))
        open_browser(fb_midi, "Export MIDI", ".mid", dir, stem + ".mid");
    ImGui::Indent(ImGui::GetFrameHeight() * 1.4f);
    {   // which MIDI file format
        static const char* const MID_FORMATS[] = { "Format 0 (one track)", "Format 1 (a track per channel)" };
        g_prefs.mid_format = g_prefs.mid_format == 0 ? 0 : 1;
        ImGui::SetNextItemWidth(ImGui::CalcTextSize(MID_FORMATS[1]).x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);
        if (ImGui::BeginCombo("##midfmt", MID_FORMATS[g_prefs.mid_format])) {
            for (int i = 1; i >= 0; --i)
                if (ImGui::Selectable(MID_FORMATS[i], i == g_prefs.mid_format)) g_prefs.mid_format = i;
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Format 1: a tempo track and one track per channel, with names and instruments. What DAWs and editors write\n"
            "and expect: best for editing and for sharing with other software.\n"
            "Format 0: everything in a single track. The most compatible: pick it when a player or hardware\n"
            "(some keyboards, ringtone and karaoke players, game engines) will not play format 1.");
    }
    CheckBox("with soundfont", &g_prefs.copy_font);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Also copy the soundfont (.sf2) next to the .mid.\n"
        "A .mid can't contain the sounds, so another player needs this file to sound the same.\n"
        "A .mid has no master volume: players apply their own gain, and some are much quieter than this program\n"
        "(fluidsynth starts at 0.2, about 14 dB lower; run it with -g 1 to match).");
    ImGui::Unindent(ImGui::GetFrameHeight() * 1.4f);
    ImGui::EndDisabled();

    ImGui::Spacing();
    ImGui::SeparatorText("Audio");
    ImGui::BeginDisabled(audio_export_running());
    const char* const aext = audio_ext();
    const bool lossy_on = g_prefs.audio_lossy != 0;
    if (IconLabelButton(IC_WAV_FILE, (std::string("Export ") + aext + "...").c_str()))
        open_browser(fb_wav, "Export audio", aext, dir, stem + aext);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Renders the whole song to an audio file, faster than playing it.\n"
        "It sounds like playback: channel settings, mute and solo, master volume and the limiter.\n"
        "The metronome is not included.");
    ImGui::Indent(ImGui::GetFrameHeight() * 1.4f);
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("32-bit float").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);
    {   // file type: .wav, .flac (lossless, smaller), .mp3 or .ogg (lossy; the encoder comes from the system)
        static const char* const FILE_TYPES[] = { ".wav", ".flac", ".mp3", ".ogg" };
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("32-bit float").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);
        if (ImGui::BeginCombo("##audtype", FILE_TYPES[audio_type()])) {
            for (int i = 0; i < 4; ++i) {
                std::string why;
                const bool ok = i < 2 || lossy::available(i - 1, &why);
                ImGui::BeginDisabled(!ok);
                if (ImGui::Selectable(FILE_TYPES[i], i == audio_type())) { g_prefs.audio_lossy = i >= 2 ? i - 1 : 0;  g_prefs.audio_flac = i == 1; }
                ImGui::EndDisabled();
                if (!ok && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", why.c_str());
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("File type of the exported audio.\n.wav: uncompressed, opens everywhere. .flac: lossless, about half the size (16 or 24 bit).\n.mp3 / .ogg: much smaller, lossy (pick the bit rate); they need libmp3lame / libvorbis on the system.\nTyping .wav, .flac, .mp3 or .ogg at the end of the file name in the save box picks the type too.");
    }
    if (lossy_on) {   // lossy: a bit rate instead of a sample format
        static const int KBPS[] = { 96, 128, 160, 192, 256, 320 };
        char cur[24];  std::snprintf(cur, sizeof cur, "%d kbps", g_prefs.audio_kbps);
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("32-bit float").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);
        if (ImGui::BeginCombo("##audkbps", cur)) {
            for (int v : KBPS) {
                char b[24];  std::snprintf(b, sizeof b, "%d kbps", v);
                if (ImGui::Selectable(b, v == g_prefs.audio_kbps)) g_prefs.audio_kbps = v;
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bit rate of the .mp3 / .ogg: higher is closer to the original and bigger.\n192 kbps is good for most music, 320 kbps is the most an .mp3 can have.");
    }
    static const char* const WAV_FORMATS[] = { "16-bit", "24-bit", "32-bit float" };
    g_prefs.wav_format = std::clamp(g_prefs.wav_format, 0, 2);
    if (g_prefs.audio_flac && g_prefs.wav_format == 2) g_prefs.wav_format = 1;       // FLAC has no float format: 24-bit
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("32-bit float").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);
    if (lossy_on) {}
    else if (ImGui::BeginCombo("##wavfmt", WAV_FORMATS[g_prefs.wav_format])) {
        for (int i = 0; i < (g_prefs.audio_flac ? 2 : 3); ++i)
            if (ImGui::Selectable(WAV_FORMATS[i], i == g_prefs.wav_format)) g_prefs.wav_format = i;
        ImGui::EndCombo();
    }
    if (!lossy_on && ImGui::IsItemHovered()) ImGui::SetTooltip("Sample format of the file (stereo).\n16-bit gets a little dither; 32-bit float (.wav only) keeps everything.");
    {   // sample rate of the file: the song is rendered at 44.1 kHz and converted when it is written
        static const int   RATES[]      = { 44100, 48000, 88200, 96000 };
        static const char* const RATE_NAMES[] = { "44.1 kHz", "48 kHz", "88.2 kHz", "96 kHz" };
        int ri = 0;
        const int nrates = g_prefs.audio_lossy ? 2 : 4;                             // .mp3 / .ogg: at most 48 kHz
        for (int i = 0; i < 4; ++i) if (g_prefs.wav_rate == RATES[i]) ri = i;
        if (ri >= nrates) ri = nrates - 1;
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("32-bit float").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);   // as wide as the format box above
        if (ImGui::BeginCombo("##wavrate", RATE_NAMES[ri])) {
            for (int i = 0; i < nrates; ++i)
                if (ImGui::Selectable(RATE_NAMES[i], i == ri)) g_prefs.wav_rate = RATES[i];
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sample rate of the .wav file. The song is always rendered at 44.1 kHz; for the other rates the\nfile is converted when it is written (a high-quality filter, nothing is shifted).\nUse 48 kHz for video or when your sound card runs at 48 kHz.");
    }
    CheckBox("normalize", &g_prefs.wav_normalize);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Scale the file so its loudest sample is at -1 dB (it renders twice, so it takes longer).");
    {   // song speed of the file: slower or faster than the song is written (the .mid is not affected)
        static const int SPEEDS[] = { 25, 50, 75, 90, 100, 125, 150, 200 };
        char cur[16];  std::snprintf(cur, sizeof cur, "%d%%", g_prefs.export_speed);
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("32-bit float").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFontSize() * 1.5f);
        if (g_prefs.export_speed != 100) ImGui::PushStyleColor(ImGuiCol_Text, TC(ON_ORANGE));
        const bool open_sp = ImGui::BeginCombo("##expspeed", cur);
        if (g_prefs.export_speed != 100) ImGui::PopStyleColor();
        if (open_sp) {
            for (int v : SPEEDS) {
                char b[16];  std::snprintf(b, sizeof b, "%d%%", v);
                if (ImGui::Selectable(b, v == g_prefs.export_speed)) g_prefs.export_speed = v;
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("song speed");
        if (ImGui::IsItemHovered() || ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Song speed of the exported audio file: 50%% is twice as long, 200%% half as long. The tempo in the song is not changed,\nthe notes keep their pitch (like Playback speed next to the BPM, which this does not follow). Not used by the .mid export.");
    }
    {   // silence the export adds around the song (saved in the project; playing is not affected)
        const float w = ImGui::CalcTextSize("Delay start").x + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::GetFontSize() * 7.0f;
        float ds = g_export_delay_start.load(), de = g_export_delay_end.load();
        ImGui::SetNextItemWidth(w - ImGui::CalcTextSize("Delay start").x);
        if (ImGui::DragFloat("Delay start", &ds, 0.05f, 0.0f, EXPORT_DELAY_MAX, "%.1f s", ImGuiSliderFlags_AlwaysClamp)) g_export_delay_start = std::clamp(ds, 0.0f, EXPORT_DELAY_MAX);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Silence at the start of the exported .wav, before the first note (0 = none).\nDrag, or double-click to type. Saved in the project.");
        ImGui::SetNextItemWidth(w - ImGui::CalcTextSize("Delay start").x);
        if (ImGui::DragFloat("Delay end", &de, 0.05f, 0.0f, EXPORT_DELAY_MAX, "%.1f s", ImGuiSliderFlags_AlwaysClamp)) g_export_delay_end = std::clamp(de, 0.0f, EXPORT_DELAY_MAX);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Silence at the end of the exported .wav, after the last note and its reverb tail (0 = none).\nThe exported .mid ends that long after the last note too, so a player keeps the reverb tail.\nDrag, or double-click to type. Saved in the project.");
    }
    ImGui::Unindent(ImGui::GetFrameHeight() * 1.4f);
    ImGui::EndDisabled();

    ImGui::Spacing();
    if (locked) ImGui::TextDisabled("Stop playing or recording to save or open.");
    else        ImGui::TextDisabled("Save writes to the current project. The result shows in the status line below.");
}
