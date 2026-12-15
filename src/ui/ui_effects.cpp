#include <sstream>
#include "ui_internal.h"
#include "audiorec.h"
#include "clap_host.h"
#include "midi_in.h"
#include "plugpreset.h"
#include "sidechain.h"
#include "imgui_internal.h"                 // ImGui::ClearActiveID

// ---- Effects tab (the aux buses) and Equalizer tab (graph + live spectrum) ----
static ImU32 eq_band_color(int i, int alpha = 255) {
    ImU32 v = theme::col((theme::Id)(theme::FXEQ_B0 + std::clamp(i, 0, (int)fx::EQ_MAX_BANDS - 1)));
    return (v & 0x00FFFFFFu) | ((ImU32)alpha << 24);
}

static void draw_eq_graph(fx::EqParams& eq, float width, float height, int spectrum_src, int& sel) {      // spectrum_src: -2 none, -1 final output, 0..15 one channel
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float sr = (float)g_sample_rate;
    const float lh = ImGui::GetTextLineHeight();
    const float left = ImGui::CalcTextSize("+18").x + 8.0f, bottom = lh + 6.0f;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const ImVec2 p0(o.x + left, o.y + 4.0f), p1(o.x + width - 6.0f, o.y + height - bottom);
    const float W = std::max(1.0f, p1.x - p0.x), H = std::max(1.0f, p1.y - p0.y), mid = p0.y + H * 0.5f;
    const float alpha = eq.on ? 1.0f : 0.45f;
    auto fx_to_x = [&](float f) { return p0.x + W * std::log10(std::max(f, 1.0f) / fx::EQ_FMIN) / 3.0f; };            // 20 Hz .. 20 kHz = 3 decades
    auto x_to_f  = [&](float x) { return fx::EQ_FMIN * std::pow(10.0f, 3.0f * std::clamp((x - p0.x) / W, 0.0f, 1.0f)); };
    auto g_to_y  = [&](float g) { return mid - g / fx::EQ_GAIN_MAX * (H * 0.5f); };
    auto y_to_g  = [&](float y) { return std::clamp((mid - y) / (H * 0.5f) * fx::EQ_GAIN_MAX, -fx::EQ_GAIN_MAX, fx::EQ_GAIN_MAX); };

    dl->AddRectFilled(p0, p1, TC(FXEQ_BG));
    dl->PushClipRect(p0, p1, true);

    // spectrum of the final output (or of the chosen channel, after its equalizer), behind everything (floor -80 dB, a full-scale sine reaches the top)
    if (spectrum_src >= -1) {
        static float raw[fx::SPECTRUM_N], db[fx::SPECTRUM_N / 2], sm[fx::SPECTRUM_N / 2];
        static bool first = true;
        static int last_src = -2;
        if (spectrum_src != last_src) { first = true;  last_src = spectrum_src; }          // another source: start the bars afresh
        if (spectrum_src >= AUDIO_CHANNELS) spectrum_get(raw, TAKE_SRC0 + (spectrum_src - AUDIO_CHANNELS));         // Rec 1 / Rec 2: the takes and the monitored input, after this equalizer
        else spectrum_get(raw, spectrum_src);
        fx::spectrum_db(raw, db);
        const float fall = 45.0f * io.DeltaTime;                                  // dB per frame the bars fall
        for (int k = 0; k < fx::SPECTRUM_N / 2; ++k) { sm[k] = first ? db[k] : std::max(db[k], sm[k] - fall);  }
        first = false;
        const int cols = (int)W;
        const float bin_hz = sr / (float)fx::SPECTRUM_N;
        for (int i = 0; i < cols; ++i) {
            const float f0 = fx::EQ_FMIN * std::pow(10.0f, 3.0f * (float)i / (float)cols);
            const float f1 = fx::EQ_FMIN * std::pow(10.0f, 3.0f * (float)(i + 1) / (float)cols);
            const float k0 = f0 / bin_hz, k1 = f1 / bin_hz;
            float v;
            if (k1 - k0 < 1.0f) {                                                    // narrower than a bin: interpolate
                const float kc = 0.5f * (k0 + k1);
                const int a = std::clamp((int)kc, 0, fx::SPECTRUM_N / 2 - 2);
                const float t = kc - (float)a;
                v = sm[a] * (1.0f - t) + sm[a + 1] * t;
            } else {
                v = -200.0f;
                for (int k = std::max(0, (int)k0); k <= std::min(fx::SPECTRUM_N / 2 - 1, (int)k1); ++k) v = std::max(v, sm[k]);
            }
            const float h = std::clamp((v + 80.0f) / 80.0f, 0.0f, 1.0f) * H;
            if (h > 0.5f) dl->AddRectFilled(ImVec2(p0.x + (float)i, p1.y - h), ImVec2(p0.x + (float)i + 1.0f, p1.y), TC(FXEQ_SPEC));
        }
    }

    // grid
    static const float fgrid[] = { 50, 100, 200, 500, 1000, 2000, 5000, 10000 };
    for (float f : fgrid) dl->AddLine(ImVec2(fx_to_x(f), p0.y), ImVec2(fx_to_x(f), p1.y), TCA(FXEQ_GRID, 18));
    for (int g = -18; g <= 18; g += 6) dl->AddLine(ImVec2(p0.x, g_to_y((float)g)), ImVec2(p1.x, g_to_y((float)g)), g == 0 ? TCA(FXEQ_GRID, 70) : TCA(FXEQ_GRID, 18));

    // the curve (sum of all bands), filled towards 0 dB
    constexpr int NPTS = 256;
    ImVec2 pts[NPTS];
    for (int i = 0; i < NPTS; ++i) {
        const float f = fx::EQ_FMIN * std::pow(10.0f, 3.0f * (float)i / (float)(NPTS - 1));
        float g = 0.0f;
        for (int b = 0; b < eq.bands; ++b) g += fx::eq_band_db(eq.b[b], f, sr);
        pts[i] = ImVec2(p0.x + W * (float)i / (float)(NPTS - 1), g_to_y(std::clamp(g, -fx::EQ_GAIN_MAX * 1.5f, fx::EQ_GAIN_MAX * 1.5f)));
    }
    const int curve_mode = std::clamp(g_prefs.eq_curve, 0, 2);                      // 0 total, 1 each band, 2 both
    if (curve_mode != 0) {                                                          // every band's own curve, in the band's colour
        for (int b = 0; b < eq.bands; ++b) {
            ImVec2 bp[NPTS];
            for (int i = 0; i < NPTS; ++i) {
                const float f = fx::EQ_FMIN * std::pow(10.0f, 3.0f * (float)i / (float)(NPTS - 1));
                const float g = fx::eq_band_db(eq.b[b], f, sr);
                bp[i] = ImVec2(p0.x + W * (float)i / (float)(NPTS - 1), g_to_y(std::clamp(g, -fx::EQ_GAIN_MAX * 1.5f, fx::EQ_GAIN_MAX * 1.5f)));
            }
            const bool is_sel = b == sel;
            if (curve_mode == 1)
                for (int i = 0; i + 1 < NPTS; ++i)
                    dl->AddQuadFilled(ImVec2(bp[i].x, mid), bp[i], bp[i + 1], ImVec2(bp[i + 1].x, mid), eq_band_color(b, (int)((is_sel ? 55 : 28) * alpha)));
            dl->AddPolyline(bp, NPTS, eq_band_color(b, (int)((is_sel ? 255 : 190) * alpha)), ImDrawFlags_None, is_sel ? 2.2f : 1.4f);
        }
    }
    if (curve_mode != 1) {                                                          // the sum of all bands, filled towards 0 dB
        for (int i = 0; i + 1 < NPTS; ++i) {
            const ImVec2 a = pts[i], b = pts[i + 1];
            dl->AddQuadFilled(ImVec2(a.x, mid), a, b, ImVec2(b.x, mid), TCA(FXEQ_CURVE_FILL, (int)(40 * alpha)));
        }
        dl->AddPolyline(pts, NPTS, TCA(FXEQ_CURVE, (int)(255 * alpha)), ImDrawFlags_None, 2.0f);
    }
    dl->PopClipRect();
    dl->AddRect(p0, p1, TCA(FXEQ_GRID, 40));

    // labels
    static const struct { float f; const char* t; } fl[] = { {50,"50"}, {100,"100"}, {200,"200"}, {500,"500"}, {1000,"1k"}, {2000,"2k"}, {5000,"5k"}, {10000,"10k"} };
    for (auto& e : fl) {
        const float tw = ImGui::CalcTextSize(e.t).x, x = fx_to_x(e.f) - tw * 0.5f;
        if (x > p0.x && x + tw < p1.x) dl->AddText(ImVec2(x, p1.y + 3.0f), TC(FXEQ_LABEL), e.t);
    }
    for (int g = -18; g <= 18; g += 6) {
        char t[8];  std::snprintf(t, sizeof t, g == 0 ? "0" : "%+d", g);
        dl->AddText(ImVec2(p0.x - 4.0f - ImGui::CalcTextSize(t).x, g_to_y((float)g) - lh * 0.5f), TC(FXEQ_LABEL), t);
    }

    // interaction: drag a dot (frequency + gain), wheel over a dot = Q, double-click a dot = gain back to 0
    ImGui::InvisibleButton("##eqplot", ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    static int drag = -1;
    int hot = -1;
    if (hovered || drag >= 0) {
        float best = 14.0f * 14.0f;
        for (int b = 0; b < eq.bands; ++b) {
            const float bx = fx_to_x(eq.b[b].freq), by = fx::eq_type_has_gain(eq.b[b].type) ? g_to_y(eq.b[b].gain) : mid;
            const float d = (io.MousePos.x - bx) * (io.MousePos.x - bx) + (io.MousePos.y - by) * (io.MousePos.y - by);
            if (d < best) { best = d;  hot = b; }
        }
    }
    if (hot >= 0) ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);                   // the wheel over a dot changes its Q, it must not scroll the tab
    if (ImGui::IsItemActivated() && hot >= 0) { drag = hot;  sel = hot; }
    if (!ImGui::IsItemActive()) drag = -1;
    if (drag >= 0) {
        fx::EqBand& k = eq.b[drag];
        k.freq = x_to_f(io.MousePos.x);
        if (fx::eq_type_has_gain(k.type)) k.gain = y_to_g(io.MousePos.y);
        eq.on = true;
        hot = drag;
    } else if (hot >= 0 && hovered) {
        fx::EqBand& k = eq.b[hot];
        if (ImGui::IsMouseDoubleClicked(0) && fx::eq_type_has_gain(k.type)) { k.gain = 0.0f; eq.on = true; }
        if (io.MouseWheel != 0.0f) {                                              // keeps the wheel from also scrolling the page
            if (fx::eq_type_has_q(k.type)) k.q = std::clamp(k.q * std::pow(io.KeyShift ? 1.03f : 1.12f, io.MouseWheel), fx::EQ_Q_MIN, fx::EQ_Q_MAX);
            io.MouseWheel = 0.0f;  sel = hot;  eq.on = true;
        }
    }
    if (hovered || drag >= 0) ui_hint("Equalizer: drag a dot = frequency and gain | wheel over a dot = Q (Shift = finer) | double-click a dot = gain back to 0 dB");
    if (hot >= 0) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    // dots, drawn above the curve
    for (int b = 0; b < eq.bands; ++b) {
        const fx::EqBand& k = eq.b[b];
        const float bx = fx_to_x(k.freq), by = fx::eq_type_has_gain(k.type) ? g_to_y(k.gain) : mid;
        const bool on = b == hot || b == sel;
        dl->AddCircleFilled(ImVec2(bx, by), on ? 7.5f : 6.0f, eq_band_color(b, (int)(255 * alpha)));
        dl->AddCircle(ImVec2(bx, by), on ? 7.5f : 6.0f, b == sel ? TC(FXEQ_NODE_SEL) : TC(FXEQ_NODE_EDGE), 0, b == sel ? 2.0f : 1.0f);
        char n[16];  std::snprintf(n, sizeof n, "%d", b + 1);
        const ImVec2 ts = ImGui::CalcTextSize(n);
        dl->AddText(ImVec2(bx - ts.x * 0.5f, by - ts.y * 0.5f), TC(FXEQ_NODE_NUM), n);
    }
    if (hot >= 0) {
        const fx::EqBand& k = eq.b[hot];
        if (fx::eq_type_has_q(k.type)) ImGui::SetTooltip("Band %d: %s\n%.0f Hz   %+.1f dB   Q %.2f", hot + 1, fx::eq_type_name(k.type), k.freq, fx::eq_type_has_gain(k.type) ? k.gain : 0.0f, k.q);
        else ImGui::SetTooltip("Band %d: %s\n%.0f Hz", hot + 1, fx::eq_type_name(k.type), k.freq);
    }
}

// "Presets..." next to the equalizer's Reset button: a popup with the saved presets (click = load, x = delete), a name box to save the
// current bands, and Import / Export of a preset file. Loading a preset switches the equalizer on.
static void eq_presets_button(fx::EqParams& eq, int& sel) {
    static std::vector<std::string> names;
    static char nm[64];
    static std::string del_pending;                                               // the preset whose x was clicked once
    if (ImGui::Button("Presets...##eq")) { names = eqp::list();  del_pending.clear();  ImGui::OpenPopup("##eqpresets"); }
    if (ImGui::IsItemHovered()) ui_hint("Save the bands as a preset, load a saved one, or import / export a preset file");
    if (!ImGui::BeginPopup("##eqpresets")) return;
    const float w = 300.0f;
    ImGui::TextDisabled("Built-in presets");
    if (ImGui::BeginChild("##eqbuiltin", ImVec2(w, 6.0f * ImGui::GetFrameHeightWithSpacing() + 4.0f), ImGuiChildFlags_Borders)) {
        const auto& bl = eqp::builtins();
        for (size_t i = 0; i < bl.size(); ++i) {
            ImGui::PushID(1000 + (int)i);
            if (ImGui::Selectable(bl[i].name)) {
                eq = bl[i].p;  eq.on = true;  sel = 0;
                ui_toast(std::string("Equalizer preset: ") + bl[i].name, false);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Load \"%s\" into the equalizer (%d bands). Change it and use Save to keep your own version.", bl[i].name, bl[i].p.bands);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::TextDisabled("Saved presets");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Kept as plain text files in\n%s", eqp::dir().string().c_str());
    bool began = false;                                                           // BeginChild was called: EndChild is due, even if the list became empty by a delete
    if (names.empty()) ImGui::TextDisabled("(none yet)");
    else if (began = true, ImGui::BeginChild("##eqplist", ImVec2(w, std::min((float)names.size(), 8.0f) * ImGui::GetFrameHeightWithSpacing() + 4.0f), ImGuiChildFlags_Borders)) {
        for (size_t i = 0; i < names.size(); ++i) {
            ImGui::PushID((int)i);
            const std::string name = names[i];
            const float bw = ImGui::CalcTextSize("Delete?").x + 12.0f;
            if (ImGui::Selectable(name.c_str(), false, ImGuiSelectableFlags_None, ImVec2(w - bw - 24.0f, 0))) {
                fx::EqParams q = eq;  std::string m;
                if (eqp::load(name, q, m)) { eq = q;  eq.on = true;  sel = 0;  std::snprintf(nm, sizeof nm, "%s", name.c_str());  ui_toast("Equalizer preset: " + name, false);  ImGui::CloseCurrentPopup(); }
                else ui_toast(m, true);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Load \"%s\" into the equalizer.", name.c_str());
            ImGui::SameLine();
            const bool ask = del_pending == name;
            if (ImGui::SmallButton(ask ? "Delete?" : "x")) {
                if (ask) { eqp::remove(name);  names = eqp::list();  del_pending.clear(); }
                else del_pending = name;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(ask ? "Click again to delete the preset file." : "Delete this preset (asks once more).");
            ImGui::PopID();
            if (i < names.size() && names[i] != name) break;                      // the list changed under us
        }
    }
    if (began) ImGui::EndChild();
    ImGui::Separator();
    ImGui::TextUnformatted("Save the current bands as:");
    ImGui::SetNextItemWidth(w - 60.0f);
    bool save = ImGui::InputTextWithHint("##eqpname", "name", nm, sizeof nm, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Save##eqp")) save = true;
    const std::string clean = eqp::clean_name(nm);
    if (!clean.empty() && eqp::exists(clean)) ImGui::TextDisabled("A preset with this name is replaced.");
    if (save) {
        std::string m;
        if (clean.empty()) ui_toast("Type a name for the preset", true);
        else if (eqp::save(clean, eq, m)) { names = eqp::list();  ui_toast("Saved equalizer preset \"" + clean + "\"", false);  std::snprintf(nm, sizeof nm, "%s", clean.c_str()); }
        else ui_toast(m, true);
    }
    ImGui::Separator();
    auto io_dir = []() { if (g_eq_io_dir.empty()) { const char* h = std::getenv("HOME");  g_eq_io_dir = h && *h ? fs::path(h) : fs::path("."); }  return g_eq_io_dir; };
    if (ImGui::Button("Import...##eqp")) { open_browser(fb_eq_import, "Import equalizer preset", ".*", io_dir());  ImGui::CloseCurrentPopup(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Read a preset file: its bands go into the equalizer, and a copy is kept in the saved presets.");
    ImGui::SameLine();
    if (ImGui::Button("Export...##eqp")) {
        const std::string stem = clean.empty() ? std::string("equalizer") : clean;
        open_browser(fb_eq_export, "Export equalizer preset", eqp::EXT, io_dir(), stem + eqp::EXT);
        ImGui::CloseCurrentPopup();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Write the current bands to a preset file you can share.");
    ImGui::EndPopup();
}

// The knobs of one of the effects of fx_more.h, from its table: choices (a list) first as drop-downs, then a knob for every number.
// The vocoder's bands: the voice's level in each band (bars) and what comes out of the same band (the line on top), -60 .. 0 dB, with a quick fall.
static void draw_vocoder_bands(const float* v) {
    const fx::GenFx* gf = audio_vocoder();
    {   // PITCH = Voice / Snap with a Saw / Pulse carrier: the pitch the carrier is following
        const int cm = (int)(v[2] + 0.5f), pm = (int)(v[3] + 0.5f);
        if ((cm == 1 || cm == 2) && pm > 0) {
            const float f0 = gf ? gf->vis_f0 : 0.0f;
            if (f0 > 20.0f) {
                static const char* nn[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
                const float semi = 69.0f + 12.0f * std::log2(f0 / 440.0f);
                const int mn = (int)std::lround(semi);
                const int cents = (int)std::lround((semi - (float)mn) * 100.0f);
                ImGui::TextDisabled("Voice pitch: %.0f Hz  =  %s%d %+d cents%s", f0, nn[((mn % 12) + 12) % 12], mn / 12 - 1, cents, pm == 2 ? "   (carrier snapped to the note)" : "");
            } else ImGui::TextDisabled("Voice pitch: sing or play one clear note into the voice ...");
        }
    }
    static float shown_in[fx::VOC_BANDS], shown_out[fx::VOC_BANDS];
    const int nb = gf ? std::clamp((int)gf->vis_n, 0, fx::VOC_BANDS) : 0;
    const float w = ImGui::GetContentRegionAvail().x, h = std::floor(44.0f * std::max(1.0f, g_prefs.knob_scale / 100.0f));
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##vocbands", ImVec2(w, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), IM_COL32(12, 14, 18, 255));
    auto lvl = [](float a) { return a <= 1e-4f ? 0.0f : std::clamp((20.0f * std::log10(a) + 60.0f) / 60.0f, 0.0f, 1.0f); };
    const int n = nb > 0 ? nb : 0;
    for (int b = 0; b < fx::VOC_BANDS; ++b) {
        const float ti = b < n ? lvl(gf->vis_in[b]) : 0.0f, to = b < n ? lvl(gf->vis_out[b]) : 0.0f;
        float& si = shown_in[b];  float& so = shown_out[b];
        si = ti > si ? ti : si + (ti - si) * 0.25f;  so = to > so ? to : so + (to - so) * 0.25f;
    }
    if (n > 0) {
        const float bw = w / (float)n;
        for (int b = 0; b < n; ++b) {
            const float x0 = p0.x + bw * (float)b + 1.0f, x1 = p0.x + bw * (float)(b + 1) - 1.0f;
            const float yi = p0.y + h - shown_in[b] * (h - 2.0f), yo = p0.y + h - shown_out[b] * (h - 2.0f);
            dl->AddRectFilled(ImVec2(x0, yi), ImVec2(x1, p0.y + h), IM_COL32(60, 130, 200, 255));
            dl->AddRectFilled(ImVec2(x0, yo - 1.0f), ImVec2(x1, yo + 1.0f), IM_COL32(255, 190, 70, 255));
        }
    } else {
        const char* t = "(the voice is not reaching this vocoder)";
        dl->AddText(ImVec2(p0.x + 6.0f, p0.y + (h - ImGui::GetTextLineHeight()) * 0.5f), IM_COL32(120, 120, 130, 255), t);
    }
    dl->AddRect(p0, ImVec2(p0.x + w, p0.y + h), IM_COL32(60, 60, 70, 255));
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The bands, low to high (100 Hz to 8 kHz).\nBlue bars: how loud the voice is in each band.\nOrange line: what comes out of the vocoder in that band.\nIf the bars move and the line does not, the carrier has nothing in that band (hold a chord, or use Whisper).");
}

// The minimize / expand button at the right end of a panel's header: a chevron (up = minimize it, down = expand it). Returns true when it was clicked.
static bool min_button(const char* id, bool minimized, float right_edge_x) {
    const float s = ImGui::GetFrameHeight();
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), right_edge_x - s));
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(s, s));
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    if (hov) dl->AddRectFilled(a, b, IM_COL32(255, 255, 255, 28), 3.0f);
    const ImU32 col = ImGui::GetColorU32(hov ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    const float cx = (a.x + b.x) * 0.5f, cy = (a.y + b.y) * 0.5f, w = s * 0.22f, h = s * 0.12f;
    const float dy = minimized ? h : -h;                                          // the tip: down (expand) or up (minimize)
    const ImVec2 pts[3] = { ImVec2(cx - w, cy - dy), ImVec2(cx, cy + dy), ImVec2(cx + w, cy - dy) };
    dl->AddPolyline(pts, 3, col, 0, 2.0f);
    if (hov) ImGui::SetTooltip(minimized ? "Expand this panel." : "Minimize this panel to its header row (the effect keeps running).");
    return clicked;
}

// The "Plugin" aux type: a CLAP effect (clap_host.h). The list of plugins is made by Scan (the first time the picker opens); a plugin is only loaded when picked.
static std::vector<ClapPluginInfo> g_plug_list;
static std::string g_plug_note;
static bool g_plug_scanned = false;
static void plug_scan() { clap_scan_start();  g_plug_scanned = true; }       // in the background (a helper process reads each file)
static int g_plug_done = 0, g_plug_total = 0;
static bool g_plug_running = false;
static void plug_refresh() {                                                       // the list so far; a toast when a scan has just ended
    const bool was = g_plug_running;
    g_plug_running = clap_scan_snapshot(g_plug_list, g_plug_note, g_plug_done, g_plug_total);
    if (was && !g_plug_running) ui_toast("Plugins: " + g_plug_note, false);
}

// "Presets..." in a plugin's panel: your own saved settings of this plugin (plugpreset.h): click = load, x = delete, a name box to save the current ones.
// A preset is for one plugin and works in every project and on every aux that holds it. Loading starts the plugin again with the preset's state.
static void plug_presets_button(int k) {
    static std::vector<std::string> names;
    static char nm[64];
    static std::string del_pending;
    const std::string pid = clap_slot_plugin_id(k);
    ImGui::PushID(k);
    if (ImGui::SmallButton("Presets...")) { names = plp::list(pid);  del_pending.clear();  ImGui::OpenPopup("##plugpresets"); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save this plugin's settings as a preset, or load one you saved before.\nPresets are kept per plugin and work in every project.");
    if (ImGui::BeginPopup("##plugpresets")) {
        const float w = 300.0f;
        ImGui::TextDisabled("Saved presets of this plugin");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Kept as plain text files in\n%s", plp::dir(pid).string().c_str());
        bool began = false;
        if (names.empty()) ImGui::TextDisabled("(none yet)");
        else if (began = true, ImGui::BeginChild("##pplist", ImVec2(w, std::min((float)names.size(), 8.0f) * ImGui::GetFrameHeightWithSpacing() + 4.0f), ImGuiChildFlags_Borders)) {
            for (size_t i = 0; i < names.size(); ++i) {
                ImGui::PushID((int)i);
                const std::string name = names[i];
                const float bw = ImGui::CalcTextSize("Delete?").x + 12.0f;
                if (ImGui::Selectable(name.c_str(), false, ImGuiSelectableFlags_None, ImVec2(w - bw - 24.0f, 0))) {
                    ClapSlotSave p = clap_slot_save(k);  std::string m;
                    if (plp::load(pid, name, p, m)) {
                        std::string err;
                        clap_slot_load_saved(k, p, (double)g_sample_rate, err);
                        if (err.empty()) { std::snprintf(nm, sizeof nm, "%s", name.c_str());  ui_toast("Plugin preset: " + name, false); }
                        else ui_toast("Could not load the preset: " + err, true);
                        ImGui::CloseCurrentPopup();
                    } else ui_toast(m, true);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Load \"%s\" into the plugin (it starts again with these settings).", name.c_str());
                ImGui::SameLine();
                const bool ask = del_pending == name;
                if (ImGui::SmallButton(ask ? "Delete?" : "x")) {
                    if (ask) { plp::remove(pid, name);  names = plp::list(pid);  del_pending.clear(); }
                    else del_pending = name;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(ask ? "Click again to delete the preset file." : "Delete this preset (asks once more).");
                ImGui::PopID();
                if (i < names.size() && names[i] != name) break;
            }
        }
        if (began) ImGui::EndChild();
        ImGui::Separator();
        ImGui::TextUnformatted("Save the current settings as:");
        ImGui::SetNextItemWidth(w - 60.0f);
        bool save = ImGui::InputTextWithHint("##ppname", "name", nm, sizeof nm, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if (ImGui::Button("Save##pp")) save = true;
        const std::string clean = plp::clean_name(nm);
        if (!clean.empty() && plp::exists(pid, clean)) ImGui::TextDisabled("A preset with this name is replaced.");
        if (save) {
            std::string m;
            if (clean.empty()) ui_toast("Type a name for the preset", true);
            else if (plp::save(pid, clean, clap_slot_save(k), m)) { names = plp::list(pid);  ui_toast("Saved plugin preset \"" + clean + "\"", false);  std::snprintf(nm, sizeof nm, "%s", clean.c_str()); }
            else ui_toast(m, true);
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

static void draw_plugin_panel(int k, AuxCfg& a) {
    if (g_plug_running) plug_refresh();                                              // (a scan that was started: the toast when it ends)
    const ImGuiStyle& gs = ImGui::GetStyle();
    const bool loaded = clap_slot_loaded(k);
    const std::string nm = clap_slot_name(k), er = clap_slot_error(k);
    ImGui::AlignTextToFramePadding();
    if (loaded) ImGui::TextUnformatted(nm.c_str());
    else if (!nm.empty()) ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "%s (not loaded)", nm.c_str());
    else ImGui::TextDisabled("No plugin");
    ImGui::SameLine();
    const bool has_win = loaded && clap_slot_gui_possible(k);                  // the plugin has a window of its own
    const bool win_open = has_win && clap_slot_gui_is_open(k);
    const char* win_lbl = win_open ? "Close" : "Window";
    const float win_w = has_win ? ImGui::CalcTextSize(win_lbl).x + gs.FramePadding.x * 2.0f + gs.ItemSpacing.x : 0.0f;
    ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("Scan").x - ImGui::CalcTextSize("Remove").x - gs.FramePadding.x * 4.0f - gs.ItemSpacing.x * 3.0f - 8.0f - win_w));
    if (ImGui::BeginCombo("##plugpick", "Pick a plugin...", ImGuiComboFlags_HeightLarge)) {
        if (!g_plug_scanned) plug_scan();
        plug_refresh();
        static char filt[64] = "";
        if (ImGui::IsWindowAppearing()) { filt[0] = 0;  ImGui::SetKeyboardFocusHere(); }
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##plugfilt", "Search (name, vendor; several words all must match)", filt, sizeof filt);
        auto lower = [](std::string t) { for (char& c : t) c = (char)std::tolower((unsigned char)c);  return t; };
        std::vector<std::string> words;
        { std::istringstream is(lower(filt));  std::string w;  while (is >> w) words.push_back(w); }
        if (g_plug_running) ImGui::TextDisabled("Scanning... %d of %d files, %d found", g_plug_done, g_plug_total, (int)g_plug_list.size());
        else if (g_plug_list.empty()) ImGui::TextDisabled("No CLAP effects found");
        int shown = 0;
        for (size_t i = 0; i < g_plug_list.size(); ++i) {
            const ClapPluginInfo& p = g_plug_list[i];
            if (!words.empty()) {
                const std::string hay = lower(p.name + " " + p.vendor + " " + p.id);
                bool all = true;
                for (const std::string& w : words) if (hay.find(w) == std::string::npos) { all = false;  break; }
                if (!all) continue;
            }
            ++shown;
            ImGui::PushID((int)i);
            const std::string label = p.vendor.empty() ? p.name : p.name + "  -  " + p.vendor;
            if (ImGui::Selectable(label.c_str())) {
                std::string err;
                if (clap_slot_load(k, p.path, p.id, (double)g_sample_rate, err)) ui_toast("Loaded " + p.name, false);
                else ui_toast("Could not load " + p.name + ": " + err, true);
            }
            if (ImGui::IsItemHovered() && !p.description.empty()) ImGui::SetTooltip("%s\n%s", p.description.c_str(), p.path.c_str());
            ImGui::PopID();
        }
        if (!g_plug_running && !g_plug_list.empty() && shown == 0) ImGui::TextDisabled("Nothing matches");
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The CLAP effects found in ~/.clap, /usr/lib/clap, /usr/local/lib/clap and the folders of CLAP_PATH.\nPicking one loads it here (the old one is replaced).");
    ImGui::SameLine();
    if (ImGui::SmallButton("Scan")) plug_scan();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Look for plugins again (in the background; the list fills in while it runs).\nA plugin that crashes while it is read only costs its own file.");
    ImGui::SameLine();
    ImGui::BeginDisabled(nm.empty());
    if (ImGui::SmallButton("Remove")) clap_slot_unload(k);
    ImGui::EndDisabled();
    if (has_win) {
        ImGui::SameLine();
        if (ImGui::SmallButton(win_lbl)) {
            if (win_open) clap_slot_gui_close(k);
            else { std::string err;  if (!clap_slot_gui_open(k, err)) ui_toast("Plugin window: " + err, true); }
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The plugin's own window (a separate, floating one).\nIt changes the same values as the sliders here.");
    }
    if (!er.empty()) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "%s", er.c_str());
    if (!loaded) { ImGui::TextDisabled("Pick a plugin. Set its own dry / wet to 100 %% wet: the aux return adds it to the mix."); return; }
    const double lat = clap_slot_latency_ms(k);
    if (clap_slot_has_sidechain(k)) {                                                  // a second audio input: what listens to it (a compressor ducking, a gate keyed from a kick)
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Side-chain");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
        if (ImGui::BeginCombo("##sidechain", sc::name(a.sidechain).c_str())) {
            for (int s = 0; s < sc::COUNT; ++s) {
                if (s == sc::AUX0 + k) continue;                                          // (its own input is what it already gets)
                ImGui::PushID(s);
                if (ImGui::Selectable(sc::name(s).c_str(), a.sidechain == s)) a.sidechain = s;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("What the plugin hears on its side-chain input (a compressor that ducks when this is loud, a gate keyed by it).\nThe source stays in the mix as it is: this only lets the plugin listen to it.\nNone = silence. Set the plugin's own side-chain switch on as well (many plugins have one).");
        ImGui::SameLine();
    }
    plug_presets_button(k);
    if (lat > 0.05) {
        ImGui::SameLine();
        bool pdc = g_plugin_pdc.load();
        ImGui::TextDisabled("Latency %.1f ms%s", lat, pdc ? " (compensated)" : " (not compensated)");
        ImGui::SameLine();
        if (ImGui::Checkbox("Compensate##pdc", &pdc)) g_plugin_pdc = pdc;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("On: the rest of the mix (the dry sound and the other effects, also in the export) waits as long as the plugin needs, so everything lines up.\nThe sound you play is heard that much later while a plugin with latency is on.\nOff: the plugin's sound comes late.\nFor all plugins (the longest latency counts).");
    }
    const std::vector<ClapParamInfo>* ps = clap_slot_params(k);
    if (!ps || ps->empty()) { ImGui::TextDisabled("This plugin has no parameters to show."); return; }
    const std::string plug_id = clap_slot_plugin_id(k);
    if (midi_plug_learning()) {
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "MIDI learn: move a knob or slider for the parameter (Esc cancels).");
        ImGui::SameLine();
        if (ImGui::SmallButton("Cancel##plearn") || ImGui::IsKeyPressed(ImGuiKey_Escape)) midi_learn_cancel();
    }
    ImGui::BeginChild("##plugparams", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    const float lw = std::min(230.0f, ImGui::GetContentRegionAvail().x * 0.42f);
    for (size_t i = 0; i < ps->size(); ++i) {
        const ClapParamInfo& p = (*ps)[i];
        if (p.hidden) continue;
        if (p.name.find_first_not_of("- ") == std::string::npos) { ImGui::Dummy(ImVec2(0.0f, ImGui::GetFrameHeight()));  continue; }     // an unused slot (a plugin names it "-"): an empty row, so the others stay where they are when the plugin changes it
        ImGui::PushID((int)i);
        ImGui::AlignTextToFramePadding();
        {   // the name stops at the slider (a long one is cut, and shown whole in the tooltip)
            const std::string lbl = p.module.empty() ? p.name : p.module + "/" + p.name;
            const ImVec2 a = ImGui::GetCursorScreenPos();
            ImGui::PushClipRect(a, ImVec2(a.x + lw - 8.0f, a.y + ImGui::GetFrameHeight()), true);
            ImGui::TextUnformatted(lbl.c_str());
            ImGui::PopClipRect();
            if (ImGui::IsItemHovered() && ImGui::CalcTextSize(lbl.c_str()).x > lw - 8.0f) ImGui::SetTooltip("%s", lbl.c_str());
        }
        ImGui::SameLine(lw);
        ImGui::SetNextItemWidth(-1.0f);
        float v = (float)clap_slot_param_get(k, i);
        ImGui::BeginDisabled(p.readonly);
        std::string tx = clap_slot_param_text(k, i);
        for (size_t q = tx.find('%'); q != std::string::npos; q = tx.find('%', q + 2)) tx.insert(q, "%");     // (a "%" in the text is not a format)
        if (p.stepped && p.max - p.min >= 1.0 && p.max - p.min <= 1000.0) {
            int iv = (int)std::lround(v);
            if (ImGui::SliderInt("##v", &iv, (int)std::lround(p.min), (int)std::lround(p.max), tx.c_str())) clap_slot_param_set(k, i, (double)iv);
        } else if (ImGui::SliderFloat("##v", &v, (float)p.min, (float)p.max, tx.c_str(), ImGuiSliderFlags_AlwaysClamp)) clap_slot_param_set(k, i, (double)v);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && ImGui::IsMouseDoubleClicked(0) && !p.readonly) {
            clap_slot_param_set(k, i, p.def);
            ImGui::ClearActiveID();                                     // (the second click of the double-click must not drag the slider to the mouse)
        }
        ImGui::EndDisabled();
        {
            const int msrc = midi_plug_source(plug_id, p.id);
            const bool learning = midi_plug_learning_for(plug_id, p.id);
            if (learning) ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), IM_COL32(255, 215, 80, 255), 3.0f, 0, 2.0f);
            else if (msrc >= 0) ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), IM_COL32(110, 190, 255, 200), 3.0f);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s\nDouble-click: back to the default (%s).\nRight-click: MIDI learn.%s%s", p.name.c_str(), clap_slot_param_default_text(k, i).c_str(),
                                  msrc >= 0 ? "\nMoved by: " : "", msrc >= 0 ? midi_source_name(msrc).c_str() : "");
            if (!p.readonly && ImGui::BeginPopupContextItem("##plugmidi")) {
                const std::string lbl = p.module.empty() ? p.name : p.module + "/" + p.name;
                ImGui::TextDisabled("%s", lbl.c_str());
                if (msrc >= 0) ImGui::TextDisabled("Moved by: %s", midi_source_name(msrc).c_str());
                if (ImGui::MenuItem("MIDI learn")) midi_plug_learn_start(plug_id, p.id, lbl);
                if (ImGui::MenuItem("Clear MIDI mapping", nullptr, false, msrc >= 0)) midi_plug_clear(plug_id, p.id);
                ImGui::EndPopup();
            }
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

static void draw_gen_params(int g, float* v, float kd) {
    const fx::GenDesc& d = fx::gen_desc(g);
    bool any_choice = false;
    // The room for one line: what is left of the panel from the start of the line, and never past what can be seen (the window's clip), so a narrow window can not push a box out of sight.
    const float line_x0 = ImGui::GetCursorScreenPos().x;
    const float line_w = std::max(1.0f, std::min(ImGui::GetContentRegionAvail().x, ImGui::GetWindowDrawList()->GetClipRectMax().x - line_x0));
    float line_used = 0.0f;                                                         // how much of the line the choices drawn so far take
    for (int i = 0; i < d.n; ++i) {
        const fx::GenParam& pr = d.p[i];
        if (!pr.choices) continue;
        {                                                                           // wrap to the next line when the next choice (label + box) would not fit the panel (a narrow window)
            const float sp = ImGui::GetStyle().ItemSpacing.x;
            const float w = ImGui::CalcTextSize(pr.label).x + sp + 96.0f;
            if (any_choice && line_used + sp + w <= line_w) { ImGui::SameLine();  line_used += sp + w; }
            else line_used = w;
        }
        any_choice = true;
        ImGui::PushID(i);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", pr.label);
        ImGui::SameLine();
        const int cnt = (int)(pr.hi - pr.lo) + 1;
        int cur = std::clamp((int)(v[i] + 0.5f), 0, cnt - 1);
        const char* nm = pr.choices;  const char* curname = nm;
        for (int j = 0; j < cur; ++j) { curname += std::strlen(curname) + 1; }
        const bool grey = g == fx::GEN_VOCODER && !std::strcmp(pr.key, "plays") && v[3] > 0.5f && (int)(v[2] + 0.5f) >= 1 && (int)(v[2] + 0.5f) <= 2;     // PLAYS is not used while the carrier follows the voice's pitch
        const bool snap_off = g == fx::GEN_VOCODER && (!std::strcmp(pr.key, "scale") || !std::strcmp(pr.key, "key")) && ((int)(v[3] + 0.5f) != 2 || (!std::strcmp(pr.key, "key") && (int)(v[14] + 0.5f) == 0));     // SCALE / KEY: only for PITCH = Snap (and KEY: not for Chromatic)
        if (grey || snap_off) ImGui::BeginDisabled();
        ImGui::SetNextItemWidth(96.0f);
        if (ImGui::BeginCombo("##choice", curname)) {
            const char* it = pr.choices;
            for (int j = 0; j < cnt; ++j, it += std::strlen(it) + 1) if (ImGui::Selectable(it, j == cur)) v[i] = (float)j;
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", pr.tip);
        if (grey || snap_off) ImGui::EndDisabled();
        ImGui::PopID();
    }
    if (any_choice) ImGui::Dummy(ImVec2(0.0f, 0.0f));                               // (the knobs below start on a line of their own)
    bool synced = false;                                                            // SYNC on: the speed knob is not used (the note length sets it)
    for (int i = 0; i < d.n; ++i) if (!std::strcmp(d.p[i].key, "sync") && v[i] > 0.5f) synced = true;
    bool first = true;
    float knob_used = 0.0f;                                                         // how much of the line the knobs drawn so far take
    for (int i = 0; i < d.n; ++i) {
        const fx::GenParam& pr = d.p[i];
        if (pr.choices) continue;
        {                                                                           // wrap to the next line when the knob would not fit the panel (an effect with many knobs)
            const float sp = ImGui::GetStyle().ItemSpacing.x;
            const float w = std::max((float)kd, ImGui::CalcTextSize(pr.label).x);
            if (!first && knob_used + sp + w <= line_w) { ImGui::SameLine();  knob_used += sp + w; }
            else knob_used = w;
        }
        first = false;
        const bool rate_knob = (synced && (!std::strcmp(pr.key, "rate") || !std::strcmp(pr.key, "lforate")))
                            || (g == fx::GEN_VOCODER && !std::strcmp(pr.key, "pw") && (int)(v[2] + 0.5f) != 2);     // PULSE W: only for CARRIER = Pulse
        if (rate_knob) ImGui::BeginDisabled();
        char id[16], tx[24];
        std::snprintf(id, sizeof id, "##gk%d", i);
        const float x = v[i];
        if (!std::strcmp(pr.unit, "%")) std::snprintf(tx, sizeof tx, "%.0f", x * 100.0f);
        else if (!std::strcmp(pr.unit, "Hz")) std::snprintf(tx, sizeof tx, x < 10.0f ? "%.2f" : x < 100.0f ? "%.1f" : x < 1000.0f ? "%.0f" : "%.0f", x);
        else if (!std::strcmp(pr.unit, "ms")) std::snprintf(tx, sizeof tx, x < 10.0f ? "%.1f" : "%.0f", x);
        else if (!std::strcmp(pr.unit, "dB")) std::snprintf(tx, sizeof tx, "%.0f", x);
        else std::snprintf(tx, sizeof tx, "%.1f", x);
        bool changed;
        if (pr.log) {                                                               // the knob turns in steps of the ratio: a 40 .. 16000 Hz knob is not all in its last corner
            const float lr = std::log(pr.hi / pr.lo);
            float nv = std::log(std::clamp(x, pr.lo, pr.hi) / pr.lo) / lr;
            changed = Knob(id, pr.label, &nv, 0.0f, 1.0f, std::log(pr.def / pr.lo) / lr, tx, kd);
            if (changed) v[i] = pr.lo * std::exp(nv * lr);
        } else {
            changed = Knob(id, pr.label, &v[i], pr.lo, pr.hi, pr.def, tx, kd);
        }
        (void)changed;
        if (rate_knob) ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s%s%s\nDouble-click to reset.", pr.tip, *pr.unit && std::strcmp(pr.unit, "%") ? "  (" : "", *pr.unit && std::strcmp(pr.unit, "%") ? (std::string(pr.unit) + ")").c_str() : "");
    }
    if (g == fx::GEN_VOCODER) draw_vocoder_bands(v);
}

static const FxSettings* g_eq_names_fx = nullptr;        // the settings of this frame (the names of the aux returns follow their effect)
static std::string eq_aux_text(int k) { return "Aux " + std::to_string(k + 1) + " return" + (g_eq_names_fx ? std::string(" (") + aux_type_name(g_eq_names_fx->aux[k].type) + ")" : std::string()); }
static std::string eq_slot_item(const Synth& s, int c) { return c < AUDIO_CHANNELS ? ch_item(s, c, "") : c < AUDIO_CHANNELS + 2 ? "Rec " + std::to_string(c - AUDIO_CHANNELS + 1) + "  (audio channel)" : eq_aux_text(c - AUDIO_CHANNELS - 2); }
static std::string eq_slot_text(const Synth& s, int c) { return c < AUDIO_CHANNELS ? ch_text(s, c) : c < AUDIO_CHANNELS + 2 ? "Rec " + std::to_string(c - AUDIO_CHANNELS + 1) : eq_aux_text(c - AUDIO_CHANNELS - 2); }

static void effects_body(Synth& s, bool eq_part) {           // the Effects tab (the aux buses) or the Equalizer tab: one function, they share the settings copy
    static bool show_spectrum = true;
    static int sel = 0;
    static int last_target = -1;
    FxSettings f;  fx_get(f);
    const FxSettings before = f;
    g_eq_target = std::clamp(g_eq_target, -1, EQ_SLOTS - 1);
    g_eq_names_fx = &f;
    if (g_eq_target != last_target) { sel = 0;  last_target = g_eq_target; }
    fx::EqParams& eq = g_eq_target < 0 ? f.eq : f.ch_eq[g_eq_target];
    sel = std::clamp(sel, 0, eq.bands - 1);

    // ---- Aux 1..4: send effects. Each channel decides how much it sends to each one (the send bars on its Mixer strip; right-click = pre / post fader). ----
    if (!eq_part) {
        const ImGuiStyle& gs = ImGui::GetStyle();
        const float W = ImGui::GetContentRegionAvail().x, gapx = gs.ItemSpacing.x;
        const float kd = std::floor(40.0f * g_prefs.knob_scale / 100.0f);
        // Two panels side by side (2 x 2) while the header row (name, effect, Mute, balance, EQ) and six knobs fit in one panel; in a narrower window
        // the four panels go one under the other at the full width. Every panel has the same height, whatever effect it runs.
        const float wpad = gs.WindowPadding.x * 2.0f + 4.0f;
        const float hdr_nat = (ImGui::GetFrameHeight() + gs.ItemInnerSpacing.x + ImGui::CalcTextSize("Aux 4").x) + 112.0f + (ImGui::GetFrameHeight() + gs.ItemInnerSpacing.x + ImGui::CalcTextSize("Mute").x)
                              + 72.0f + (ImGui::CalcTextSize("EQ").x + gs.FramePadding.x * 2.0f) + ImGui::GetFrameHeight() + 5.0f * gapx + 8.0f;
        const float knobs6 = 6.0f * std::max(kd, ImGui::CalcTextSize("FEEDBACK").x) + 5.0f * gapx;
        const float half = std::floor((W - gapx) * 0.5f);
        const bool two_col = half - wpad >= std::max(hdr_nat, knobs6);
        const float pw = two_col ? half : W;
        // The content height each effect needed the last time its panel was drawn (kept per effect type, so a panel that is minimized or scrolled out of view still counts). The panels are
        // as tall as the tallest effect that is in one of the four buses, whichever of them are open or in view: the height does not change when a panel is opened or scrolled into view.
        static float need_t[AUXT_COUNT + 1] = {};
        float need_max = 0.0f;
        for (int k = 0; k < NUM_AUX; ++k) { const int ty = f.aux[k].type;  if (ty >= 0 && ty < AUXT_COUNT) need_max = std::max(need_max, need_t[ty]); }
        bool any_plugin = false;
        for (int k = 0; k < NUM_AUX; ++k) any_plugin = any_plugin || f.aux[k].type == AUXT_PLUGIN;
        const float panel_h = std::max({ gs.WindowPadding.y * 2.0f + ImGui::GetFrameHeight() * 2.0f + gs.ItemSpacing.y * 2.0f + kd + ImGui::GetTextLineHeight() + 3.0f + 2.0f, need_max, any_plugin ? ImGui::GetFrameHeight() * 11.0f : 0.0f });     // (a plugin's list of parameters needs room)
        ImGui::PushStyleColor(ImGuiCol_ChildBg, TC(FX_PANEL));
        for (int k = 0; k < NUM_AUX; ++k) {
            AuxCfg& a = f.aux[k];
            if (two_col && k % 2 == 1) ImGui::SameLine();
            ImGui::PushID(k);
            char cid[16];  std::snprintf(cid, sizeof cid, "##aux%d", k);
            const bool amin = (g_prefs.fx_min >> k) & 1;                                  // minimized: only the header row
            const float hdr_h = gs.WindowPadding.y * 2.0f + ImGui::GetFrameHeight();
            if (ImGui::BeginChild(cid, ImVec2(pw, amin ? hdr_h : panel_h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
                char tx[16];
                char nm[16];  std::snprintf(nm, sizeof nm, "Aux %d", k + 1);
                CheckBox(nm, &a.on);
                if (ImGui::IsItemHovered()) ui_hint("Aux bus: channels send some of themselves here (the send bars on the Mixer strips); the effect's result is added to the output. Off = nothing is sent, nothing is returned");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(112.0f);
                if (ImGui::BeginCombo("##auxtype", aux_type_name(a.type))) {
                    for (int t = 0; t < AUXT_COUNT; ++t) { if (t == AUXT_GEN0 + fx::GEN_VOCODER) continue;  if (ImGui::Selectable(aux_type_name(t), a.type == t)) a.type = t; }       // (the vocoder is its own panel below)
                    if (ImGui::Selectable(aux_type_name(AUXT_PLUGIN), a.type == AUXT_PLUGIN)) a.type = AUXT_PLUGIN;
                    ImGui::EndCombo();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Which effect this aux bus runs. The settings of the other effects are kept,\nso you can switch back without losing them.%s%s", aux_gen(a.type) >= 0 ? "\n\n" : "", aux_gen(a.type) >= 0 ? fx::gen_desc(aux_gen(a.type)).tip : "");
                ImGui::BeginDisabled(a.type == AUXT_OFF);
                ImGui::SameLine();
                CheckBox("Mute##ret", &a.mute);
                if (ImGui::IsItemHovered()) ui_hint("Mute the return: the effect is not heard (it keeps running, so its tail is not cut when you unmute)");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(72.0f);
                float bp = a.bal * 100.0f;
                char bt[16];
                if (std::fabs(bp) < 0.5f) std::snprintf(bt, sizeof bt, "C"); else std::snprintf(bt, sizeof bt, "%c%.0f", bp < 0 ? 'L' : 'R', std::fabs(bp));
                if (ImGui::SliderFloat("##retbal", &bp, -100.0f, 100.0f, bt, ImGuiSliderFlags_AlwaysClamp)) a.bal = bp / 100.0f;
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && ImGui::IsMouseDoubleClicked(0)) a.bal = 0.0f;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Balance of the return: L = left only, C = centre, R = right only.\nDouble-click to centre. The return's level is the effect's MIX knob.");
                ImGui::EndDisabled();
                ImGui::SameLine();
                {   // the return's own equalizer: this button opens it in the Equalizer tab
                    const bool eq_on = f.ch_eq[AUDIO_CHANNELS + 2 + k].on;
                    if (eq_on) ImGui::PushStyleColor(ImGuiCol_Button, TC(FX_EQ_ON));
                    if (ImGui::SmallButton("EQ")) { g_eq_target = AUDIO_CHANNELS + 2 + k;  g_goto_eq = true; }
                    if (eq_on) ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Equalizer of this return (lit = on): opens it in the Equalizer tab.\nIt works on the effect's sound only, before the return's mute and balance.");
                }
                if (min_button("##min", amin, ImGui::GetWindowContentRegionMax().x)) g_prefs.fx_min ^= 1 << k;
                if (amin) { ImGui::EndChild();  ImGui::PopID();  continue; }
                ImGui::BeginDisabled(!a.on || a.type == AUXT_OFF);
                if (a.type == AUXT_REVERB) {
                    fx::ReverbParams& r = a.rev;
                    const fx::ReverbParams d;
                    ImGui::TextDisabled("Tail: about %.1f s", fx::reverb_tail_seconds(r));
                    std::snprintf(tx, sizeof tx, "%.0f", r.size * 100.0f);
                    Knob("##rsize", "SIZE", &r.size, 0.0f, 1.0f, d.size, tx, kd);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Room size: how long the tail rings (0 = a small booth, 100 = a hall).\nDouble-click to reset.");
                    ImGui::SameLine();
                    std::snprintf(tx, sizeof tx, "%.0f", r.damp * 100.0f);
                    Knob("##rdamp", "DAMP", &r.damp, 0.0f, 1.0f, d.damp, tx, kd);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Damping: how fast the highs die away in the tail (more = darker, softer).\nDouble-click to reset.");
                    ImGui::SameLine();
                    std::snprintf(tx, sizeof tx, "%.0f", r.width * 100.0f);
                    Knob("##rwidth", "WIDTH", &r.width, 0.0f, 1.0f, d.width, tx, kd);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Stereo width of the tail (0 = mono, 100 = full stereo).\nDouble-click to reset.");
                    ImGui::SameLine();
                    std::snprintf(tx, sizeof tx, "%.0f", r.predelay_ms);
                    Knob("##rpre", "PRE", &r.predelay_ms, 0.0f, 100.0f, d.predelay_ms, tx, kd, false, 1.0f);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Pre-delay in milliseconds: a gap before the reverb starts, which keeps the dry sound clear.\nDouble-click to reset.");
                    ImGui::SameLine();
                    std::snprintf(tx, sizeof tx, "%.0f", r.mix * 100.0f);
                    Knob("##rmix", "MIX", &r.mix, 0.0f, 1.0f, d.mix, tx, kd);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("How loud the reverb is in the output (on top of each channel's send).\nDouble-click to reset.");
                } else if (a.type == AUXT_CHORUS) {
                    fx::ChorusParams& ch = a.cho;
                    const fx::ChorusParams d;
                    std::snprintf(tx, sizeof tx, "%.1f", ch.rate);
                    Knob("##crate", "RATE", &ch.rate, 0.1f, 5.0f, d.rate, tx, kd);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Speed of the wobble in Hz (0.1 - 5).\nDouble-click to reset.");
                    ImGui::SameLine();
                    std::snprintf(tx, sizeof tx, "%.0f", ch.depth * 100.0f);
                    Knob("##cdepth", "DEPTH", &ch.depth, 0.0f, 1.0f, d.depth, tx, kd);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("How much the pitch wobbles (more = stronger, more seasick).\nDouble-click to reset.");
                    ImGui::SameLine();
                    std::snprintf(tx, sizeof tx, "%.0f", ch.mix * 100.0f);
                    Knob("##cmix", "MIX", &ch.mix, 0.0f, 1.0f, d.mix, tx, kd);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("How loud the chorus is in the output (on top of each channel's send).\nDouble-click to reset.");
                } else if (a.type == AUXT_DELAY) {
                    fx::DelayParams& dl = a.dly;
                    const fx::DelayParams d;
                    {   // one SYNC list like the other effects: Free (milliseconds) or a note length at the song's tempo
                        ImGui::AlignTextToFramePadding();
                        ImGui::TextDisabled("SYNC");
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(112.0f);
                        if (ImGui::BeginCombo("##dsync", dl.sync ? fx::delay_div_name(dl.div) : "Free")) {
                            if (ImGui::Selectable("Free", !dl.sync)) dl.sync = false;
                            for (int i = 0; i < fx::DELAY_DIV_COUNT; ++i) if (ImGui::Selectable(fx::delay_div_name(i), dl.sync && dl.div == i)) { dl.sync = true;  dl.div = i; }
                            ImGui::EndCombo();
                        }
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Free: the TIME knob sets the echo time in milliseconds. A note length: one echo lasts that long at the song's tempo (it follows tempo changes).");
                        ImGui::SameLine();
                        CheckBox("Ping-pong", &dl.pingpong);
                        if (ImGui::IsItemHovered()) ui_hint("The echoes bounce between left and right");
                    }
                    std::snprintf(tx, sizeof tx, "%.0f", dl.time_ms);
                    if (dl.sync) ImGui::BeginDisabled();
                    Knob("##dtime", "TIME", &dl.time_ms, 10.0f, 2000.0f, d.time_ms, tx, kd, false, 1.0f);
                    if (dl.sync) ImGui::EndDisabled();
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Time between the echoes in milliseconds (10 - 2000), used when SYNC is Free.\nDouble-click to reset.");
                    ImGui::SameLine();
                    std::snprintf(tx, sizeof tx, "%.0f", dl.feedback * 100.0f);
                    Knob("##dfb", "FEEDBACK", &dl.feedback, 0.0f, 0.95f, d.feedback, tx, kd);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("How much of each echo is fed back: more = more repeats.\nDouble-click to reset.");
                    ImGui::SameLine();
                    std::snprintf(tx, sizeof tx, "%.0f", dl.damp * 100.0f);
                    Knob("##ddamp", "DAMP", &dl.damp, 0.0f, 1.0f, d.damp, tx, kd);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Darkens each repeat a little more (the highs fade first, like a tape echo).\nDouble-click to reset.");
                    ImGui::SameLine();
                    std::snprintf(tx, sizeof tx, "%.0f", dl.mix * 100.0f);
                    Knob("##dmix", "MIX", &dl.mix, 0.0f, 1.0f, d.mix, tx, kd);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("How loud the echoes are in the output (on top of each channel's send).\nDouble-click to reset.");
                } else if (a.type == AUXT_PLUGIN) {
                    draw_plugin_panel(k, a);
                } else if (aux_gen(a.type) >= 0) {
                    draw_gen_params(aux_gen(a.type), a.gen.v[aux_gen(a.type)], kd);
                } else {
                    ImGui::TextDisabled("Pick an effect to use this aux bus.");
                }
                ImGui::EndDisabled();
                if (a.type >= 0 && a.type < AUXT_COUNT) need_t[a.type] = ImGui::GetCursorPosY() + gs.WindowPadding.y;
            }
            ImGui::EndChild();
            ImGui::PopID();
        }
        {   // The vocoder: its own unit under the aux buses (it takes the voice from Rec 1 / Rec 2 and the carrier from the channels, so it has no sends)
            AuxCfg& a = f.voc;
            a.type = AUXT_GEN0 + fx::GEN_VOCODER;
            ImGui::PushID("vocunit");
            if (ImGui::BeginChild("##vocunit", ImVec2(W, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
                const bool vmin = (g_prefs.fx_min >> 4) & 1;
                CheckBox("Vocoder", &a.on);
                if (ImGui::IsItemHovered()) ui_hint("The vocoder is its own unit, not one of the aux buses: the voice of Rec 1 or Rec 2 shapes a carrier (a built-in synth, noise, or the sound of channels). Off = nothing runs");
                ImGui::SameLine();
                CheckBox("Mute##vret", &a.mute);
                if (ImGui::IsItemHovered()) ui_hint("Mute the vocoder's output (it keeps running). The voice and the carrier channels are then heard on their own again, even with DRY SOUND = Mute");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(72.0f);
                float bp = a.bal * 100.0f;
                char bt[16];
                if (std::fabs(bp) < 0.5f) std::snprintf(bt, sizeof bt, "C"); else std::snprintf(bt, sizeof bt, "%c%.0f", bp < 0 ? 'L' : 'R', std::fabs(bp));
                if (ImGui::SliderFloat("##vbal", &bp, -100.0f, 100.0f, bt, ImGuiSliderFlags_AlwaysClamp)) a.bal = bp / 100.0f;
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && ImGui::IsMouseDoubleClicked(0)) a.bal = 0.0f;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Balance of the vocoder's output: L = left only, C = centre, R = right only.\nDouble-click to centre. The level is the MIX knob.");
                ImGui::SameLine();
                ImGui::TextDisabled("(own unit: voice from Rec 1 / Rec 2)");
                if (min_button("##vmin", vmin, ImGui::GetWindowContentRegionMax().x)) g_prefs.fx_min ^= 1 << 4;
                if (!vmin) {
                ImGui::BeginDisabled(!a.on);
                draw_gen_params(fx::GEN_VOCODER, a.gen.v[fx::GEN_VOCODER], kd);
                ImGui::EndDisabled();
                }
            }
            ImGui::EndChild();
            ImGui::PopID();
        }
        ImGui::PopStyleColor();
    }

    if (!eq_part) { if (!(f == before)) { f.eq.clamp();  for (auto& e : f.ch_eq) e.clamp();  fx_set(f); }  return; }

    {   // which equalizer: the master (the whole output) or one channel's own
        std::string cur = g_eq_target < 0 ? std::string("Master (whole output)") : eq_slot_item(s, g_eq_target);
        if (g_eq_target >= 0 && f.ch_eq[g_eq_target].on) cur += "  [on]";
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Equalizer for");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(260.0f);
        if (ImGui::BeginCombo("##eqtarget", cur.c_str())) {
            if (ImGui::Selectable("Master (whole output)", g_eq_target < 0)) g_eq_target = -1;
            for (int c = 0; c < EQ_SLOTS; ++c) {
                std::string t = eq_slot_item(s, c);
                if (f.ch_eq[c].on) t += "  [on]";
                ImGui::PushID(c);
                if (ImGui::Selectable(t.c_str(), g_eq_target == c)) g_eq_target = c;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (g_eq_target >= AUDIO_CHANNELS + 2) {
            ImGui::SameLine();
            ImGui::TextDisabled("No spectrum for a return");
        } else if (g_eq_target >= AUDIO_CHANNELS) {
            ImGui::SameLine();
            ImGui::TextDisabled(arec::g_chan[g_eq_target - AUDIO_CHANNELS].armed && !g_rec_mon[g_eq_target - AUDIO_CHANNELS].load() ? "Spectrum: switch Mon on (Mixer) to see the input" : "Spectrum: the takes and the Mon input");
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The master equalizer works on the whole output. A channel's own equalizer works on that channel alone,\nbefore its aux sends (use it to fix one instrument). Channel equalizers are off until you switch them on.");
    }
    CheckBox("On##eq", &eq.on);
    if (ImGui::IsItemHovered()) ui_hint(g_eq_target < 0 ? "Equalizer on the whole output, before the master volume. Off = the sound goes through untouched"
                                                       : g_eq_target >= AUDIO_CHANNELS + 2 ? "This aux return's own equalizer: it works on the effect's sound only, before the return's mute and balance (off = untouched)"
                                                       : "This channel's own equalizer (off = the channel goes through untouched)");
    ImGui::SameLine(0.0f, 16.0f);
    CheckBox("Spectrum", &show_spectrum);
    ImGui::SameLine();
    {
        static const char* CURVES[] = { "Total curve", "Each band", "Total + bands" };
        ImGui::SetNextItemWidth(120.0f);
        ImGui::Combo("##eqcurve", &g_prefs.eq_curve, CURVES, 3);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("What the graph draws: the total response of all bands, the curve of each band on its own (in the band's colour), or both.");
    }
    if (ImGui::IsItemHovered()) ui_hint("Live spectrum behind the curve (20 Hz - 20 kHz, floor -80 dB): the final output for the master, the channel's own sound (after its equalizer) for a channel");
    ImGui::SameLine(0.0f, 16.0f);
    if (ImGui::Button("Reset##eq")) { const bool was = eq.on; eq.reset(); eq.on = was; }
    if (ImGui::IsItemHovered()) ui_hint("Put all bands back to flat (0 dB) at their default frequencies");
    ImGui::SameLine(0.0f, 16.0f);
    eq_presets_button(eq, sel);
    ImGui::SameLine();
    {   // copy the shown equalizer (the master's or a channel's) onto other channels
        static bool pick[EQ_SLOTS];
        if (ImGui::Button("Copy to...##eq")) {
            for (int c = 0; c < EQ_SLOTS; ++c) pick[c] = false;
            ImGui::OpenPopup("##eqcopy");
        }
        if (ImGui::IsItemHovered()) ui_hint("Copy this equalizer (bands and on / off) onto other channels, replacing theirs");
        if (ImGui::BeginPopup("##eqcopy")) {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
            ImGui::TextDisabled("Copy %s to:", g_eq_target < 0 ? "the master equalizer" : eq_slot_text(s, g_eq_target).c_str());
            const float cw = ImGui::CalcTextSize("00  A long channel name").x + ImGui::GetFrameHeight() + 8.0f;
            int picked = 0;
            for (int c = 0; c < EQ_SLOTS; ++c) {
                if (c % 2) ImGui::SameLine(cw + 8.0f);
                ImGui::BeginDisabled(c == g_eq_target);                                 // not onto itself
                ImGui::PushID(c);
                std::string t = eq_slot_item(s, c);
                if (f.ch_eq[c].on) t += " [on]";
                CheckBox(t.c_str(), &pick[c]);
                ImGui::PopID();
                ImGui::EndDisabled();
                if (pick[c] && c != g_eq_target) ++picked;
            }
            if (ImGui::SmallButton("All")) for (int c = 0; c < EQ_SLOTS; ++c) pick[c] = c != g_eq_target;
            ImGui::SameLine();
            if (ImGui::SmallButton("None")) for (int c = 0; c < EQ_SLOTS; ++c) pick[c] = false;
            ImGui::Separator();
            ImGui::BeginDisabled(picked == 0);
            char lab[48];  std::snprintf(lab, sizeof lab, picked == 1 ? "Copy to 1 channel" : "Copy to %d channels", picked);
            if (ImGui::Button(lab)) {
                for (int c = 0; c < EQ_SLOTS; ++c) if (pick[c] && c != g_eq_target) f.ch_eq[c] = eq;
                ui_toast(std::string("Copied the equalizer to ") + std::to_string(picked) + (picked == 1 ? " channel" : " channels"), false);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::BeginDisabled(eq.bands >= fx::EQ_MAX_BANDS);
    if (IconButton("eqadd", IC_ADD, "Add band")) { eq.b[eq.bands] = fx::EqParams::default_band(eq.bands);  sel = eq.bands;  ++eq.bands;  eq.on = true; }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ui_hint("Add a band (up to 8): a flat peak you then drag where you want it");
        if (icon_available(IC_ADD)) ImGui::SetTooltip("Add a band (up to %d).", (int)fx::EQ_MAX_BANDS);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(eq.bands <= fx::EQ_MIN_BANDS);
    if (IconButton("eqrem", IC_REMOVE, "Remove band")) {                            // the selected band goes, the ones above it move down
        for (int i = sel; i + 1 < eq.bands; ++i) eq.b[i] = eq.b[i + 1];
        --eq.bands;  eq.b[eq.bands] = fx::EqParams::default_band(eq.bands);
        sel = std::clamp(sel, 0, eq.bands - 1);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ui_hint("Remove the selected band (click a dot or a row to select one); at least 3 stay");
        if (icon_available(IC_REMOVE)) ImGui::SetTooltip("Remove the selected band (at least %d stay).", (int)fx::EQ_MIN_BANDS);
    }
    ImGui::EndDisabled();

    const float row_h = ImGui::GetFrameHeightWithSpacing();
    const float table_h = row_h * (float)(eq.bands + 1) + 8.0f;
    const float gh = std::clamp(ImGui::GetContentRegionAvail().y - table_h - 12.0f, 160.0f, 460.0f);
    draw_eq_graph(eq, ImGui::GetContentRegionAvail().x, gh, show_spectrum && g_eq_target < AUDIO_CHANNELS + 2 ? g_eq_target : -2, sel);   // (an aux return has no spectrum source)

    if (ImGui::BeginTable("##eqbands", 5, ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Band", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Band 8").x + 20.0f);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupColumn("Frequency", ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn("Gain", ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn("Q", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableHeadersRow();
        for (int b = 0; b < eq.bands; ++b) {
            fx::EqBand& k = eq.b[b];
            ImGui::PushID(b);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            {
                const ImVec2 c = ImGui::GetCursorScreenPos();
                ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(c.x + 6.0f, c.y + ImGui::GetFrameHeight() * 0.5f), 5.0f, eq_band_color(b));
                ImGui::Dummy(ImVec2(16.0f, 0.0f));  ImGui::SameLine(0.0f, 0.0f);
                char lab[16];  std::snprintf(lab, sizeof lab, "Band %d", b + 1);
                if (ImGui::Selectable(lab, sel == b, ImGuiSelectableFlags_None, ImVec2(0, 0))) sel = b;
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##type", fx::eq_type_name(k.type))) {
                for (int t = 0; t < fx::EQ_TYPE_COUNT; ++t)
                {
                    if (ImGui::Selectable(fx::eq_type_name(t), k.type == t)) { k.type = t; if (!fx::eq_type_has_gain(t)) k.gain = 0.0f; eq.on = true; sel = b; }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", fx::eq_type_help(t));
                }
                ImGui::EndCombo();
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::DragFloat("##freq", &k.freq, k.freq * 0.004f + 0.1f, fx::EQ_FMIN, fx::EQ_FMAX, "%.0f Hz", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp)) { eq.on = true; sel = b; }
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!fx::eq_type_has_gain(k.type));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::DragFloat("##gain", &k.gain, 0.1f, -fx::EQ_GAIN_MAX, fx::EQ_GAIN_MAX, "%+.1f dB", ImGuiSliderFlags_AlwaysClamp)) { eq.on = true; sel = b; }
            ImGui::EndDisabled();
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!fx::eq_type_has_q(k.type));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::DragFloat("##q", &k.q, 0.01f, fx::EQ_Q_MIN, fx::EQ_Q_MAX, "%.2f", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp)) { eq.on = true; sel = b; }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (ImGui::IsItemHovered()) ui_hint("Drag a value to change it | double-click or Ctrl+click to type one");

    if (!(f == before)) { f.eq.clamp();  for (auto& e : f.ch_eq) e.clamp();  fx_set(f); }
}

void draw_effects_tab(Synth& s) { effects_body(s, false); }
void draw_eq_tab(Synth& s) { effects_body(s, true); }

// A slider with a - and a + button after it (one step each; held down they repeat), so a value can be set exactly.
// Ctrl+click on the slider types a number. True when the value changed.
bool slider_int_steps(const char* id, int* v, int lo, int hi, const char* fmt, float slider_w) {
    bool changed = false;
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(slider_w);
    if (ImGui::SliderInt("##s", v, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp)) changed = true;
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
    ImGui::SameLine();
    if (IconButton("minus", IC_REMOVE, "-")) { *v = std::max(lo, *v - 1);  changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("One less (hold to repeat)");
    ImGui::SameLine();
    if (IconButton("plus", IC_ADD, "+")) { *v = std::min(hi, *v + 1);  changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("One more (hold to repeat)");
    ImGui::PopItemFlag();
    ImGui::PopID();
    return changed;
}

// The highest voice count lately; it falls by one per frame. Both the Settings tab and the footer show it, so it is updated once per frame.
int voices_recent_peak() {
    static int peak = 0, frame = -1;
    const int now_v = g_voices.load();
    if (frame != ImGui::GetFrameCount()) {
        frame = ImGui::GetFrameCount();
        peak = std::max(now_v, peak - (peak > now_v ? 1 : 0));
    } else peak = std::max(peak, now_v);
    return peak;
}
