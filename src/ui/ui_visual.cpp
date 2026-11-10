// The Visual tab: what the output looks like (spectrum, oscilloscope, waveform history). A hidden tab: a key sequence on the keyboard shows or hides it.
#include "ui_internal.h"
#include "fx.h"
#include "loudness.h"
#include "audiorec.h"

// The sources of the Visual tab: -1 = the final output, 0..15 = a channel (after its equalizer), 16 / 17 = the live input of Rec 1 / Rec 2.
constexpr int VIS_REC0 = 16;
constexpr int VIS_TAKE0 = VIS_REC0 + arec::CHANNELS;        // 18, 19: the takes of Rec 1 / Rec 2 as they play (the audio thread taps them)
static bool vis_is_take(int src) { return src >= VIS_TAKE0 && src < VIS_TAKE0 + arec::CHANNELS; }
static bool vis_is_rec(int src) { return src >= VIS_REC0 && src < VIS_REC0 + arec::CHANNELS; }
static void vis_spectrum_get(float* raw, int src) {
    if (!vis_is_rec(src)) { spectrum_get(raw, src);  return; }
    static float l[fx::SPECTRUM_N], r[fx::SPECTRUM_N];
    arec::tap_get(src - VIS_REC0, l, r, fx::SPECTRUM_N);
    for (int i = 0; i < fx::SPECTRUM_N; ++i) raw[i] = 0.5f * (l[i] + r[i]);
}
static void vis_stereo_get(float* l, float* r, int n, int src) {
    if (vis_is_rec(src)) arec::tap_get(src - VIS_REC0, l, r, n);
    else stereo_get(l, r, n, src);
}
static void vis_loudness_poll(uint32_t& cursor, std::vector<LoudBlock>& out, int src) {
    if (vis_is_rec(src)) arec::tap_loudness(src - VIS_REC0, out);
    else loudness_poll(cursor, out, src);
}

SDL_Renderer* g_ui_renderer = nullptr;          // set by the start-up code: the Visual tab's spectrogram is a texture

// ---- the key sequence ----
// Called for every key press the program sees (not while a text box or a popup has the keyboard). Returns true when the key belongs to the sequence
// (from its second key on) and must not do its usual job: the arrows would change the instrument, B and A play notes, Enter would start the song.
bool visual_key_sequence(Synth& s, const SDL_KeyboardEvent& k) {
    static const SDL_Scancode SEQ[] = { SDL_SCANCODE_UP, SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT,
                                        SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_B, SDL_SCANCODE_A, SDL_SCANCODE_RETURN };
    constexpr int N = (int)(sizeof SEQ / sizeof SEQ[0]);
    static int pos = 0;
    static Uint32 last = 0;
    if (k.type != SDL_KEYDOWN || k.repeat) return false;
    if (k.keysym.mod & (KMOD_CTRL | KMOD_ALT | KMOD_GUI)) { pos = 0;  return false; }
    const Uint32 now = SDL_GetTicks();
    if (pos > 0 && now - last > 4000) pos = 0;                             // too slow: start again
    last = now;
    const SDL_Scancode sc = k.keysym.scancode == SDL_SCANCODE_KP_ENTER ? SDL_SCANCODE_RETURN : k.keysym.scancode;
    if (sc == SEQ[pos]) ++pos;
    else pos = sc == SEQ[0] ? 1 : 0;
    if (pos == 0) return false;
    if (pos == 1) return false;                                            // the first key may be an ordinary press: it does its normal job (next soundfont)
    if (pos < N) return true;                                              // a key of the sequence: no note, no instrument change
    pos = 0;
    s.change_soundfont(-1);                                                // takes back what the first Up did
    g_prefs.visual_tab = !g_prefs.visual_tab;
    g_goto_visual = g_prefs.visual_tab;
    ui_toast(g_prefs.visual_tab ? "Visual tab unlocked" : "Visual tab hidden");
    return true;
}

// ---- drawing ----
#define PANEL_BG TC(VIS_BG)
#define GRID TC(VIS_GRID)
#define LABEL TC(VIS_LABEL)

static void panel_title(ImDrawList* dl, ImVec2 p0, const char* t) { dl->AddText(ImVec2(p0.x + 8.0f, p0.y + 4.0f), LABEL, t); }

// Spectrum of the output: log frequency 20 Hz .. 20 kHz, floor -80 dB (a full-scale sine reaches the top), bars that fall, a peak line that falls slower.
static void draw_spectrum_panel(ImDrawList* dl, ImVec2 p0, ImVec2 p1, const float* db, int src_changed) {
    static float sm[fx::SPECTRUM_N / 2], pk[fx::SPECTRUM_N / 2];
    static bool first = true;
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
    if (first || src_changed) for (int k = 0; k < fx::SPECTRUM_N / 2; ++k) { sm[k] = pk[k] = db[k]; }
    first = false;
    for (int k = 0; k < fx::SPECTRUM_N / 2; ++k) {
        sm[k] = std::max(db[k], sm[k] - 60.0f * dt);
        pk[k] = std::max(sm[k], pk[k] - 14.0f * dt);
    }
    const float W = p1.x - p0.x, H = p1.y - p0.y;
    dl->AddRectFilled(p0, p1, PANEL_BG, 4.0f);
    dl->PushClipRect(p0, p1, true);
    for (int d = 1; d <= 4; ++d) {                                         // dB lines
        const float y = p1.y - H * (float)(80 - 20 * d) / 80.0f;
        if (d == 4) break;
        dl->AddLine(ImVec2(p0.x, y), ImVec2(p1.x, y), GRID);
        char b[32];  std::snprintf(b, sizeof b, "-%d dB", 20 * d);
        dl->AddText(ImVec2(p1.x - ImGui::CalcTextSize(b).x - 6.0f, y - ImGui::GetTextLineHeight() - 1.0f), LABEL, b);
    }
    static const float FR[] = { 50, 100, 200, 500, 1000, 2000, 5000, 10000 };       // frequency lines
    for (float f : FR) {
        const float x = p0.x + W * std::log10(f / fx::EQ_FMIN) / 3.0f;
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), GRID);
        char b[32];
        if (f >= 1000.0f) std::snprintf(b, sizeof b, "%g k", f / 1000.0f); else std::snprintf(b, sizeof b, "%g", f);
        dl->AddText(ImVec2(x + 3.0f, p1.y - ImGui::GetTextLineHeight() - 2.0f), LABEL, b);
    }
    const int cols = std::max(1, (int)W);
    const float bin_hz = (float)g_sample_rate / (float)fx::SPECTRUM_N;
    auto level = [&](const float* a, int i) {
        const float f0 = fx::EQ_FMIN * std::pow(10.0f, 3.0f * (float)i / (float)cols), f1 = fx::EQ_FMIN * std::pow(10.0f, 3.0f * (float)(i + 1) / (float)cols);
        const float k0 = f0 / bin_hz, k1 = f1 / bin_hz;
        if (k1 - k0 < 1.0f) {
            const float kc = 0.5f * (k0 + k1);
            const int k = std::clamp((int)kc, 0, fx::SPECTRUM_N / 2 - 2);
            const float t = kc - (float)k;
            return a[k] * (1.0f - t) + a[k + 1] * t;
        }
        float v = -200.0f;
        for (int k = std::max(0, (int)k0); k <= std::min(fx::SPECTRUM_N / 2 - 1, (int)k1); ++k) v = std::max(v, a[k]);
        return v;
    };
    ImVec2 prev(0, 0);
    const ImVec4 bar_lo = ImGui::ColorConvertU32ToFloat4(TC(VIS_SPEC_LOW)), bar_hi = ImGui::ColorConvertU32ToFloat4(TC(VIS_SPEC_HIGH));
    for (int i = 0; i < cols; ++i) {
        const float v = std::clamp((level(sm, i) + 80.0f) / 80.0f, 0.0f, 1.0f);
        const float x = p0.x + (float)i + 0.5f;
        const ImU32 c = ImGui::ColorConvertFloat4ToU32(ImVec4(bar_lo.x + (bar_hi.x - bar_lo.x) * v, bar_lo.y + (bar_hi.y - bar_lo.y) * v,
                                                                    bar_lo.z + (bar_hi.z - bar_lo.z) * v, bar_lo.w + (bar_hi.w - bar_lo.w) * v));     // quiet to loud
        if (v > 0.002f) dl->AddRectFilled(ImVec2(x - 0.5f, p1.y - v * H), ImVec2(x + 0.5f, p1.y), c);
        const float pv = std::clamp((level(pk, i) + 80.0f) / 80.0f, 0.0f, 1.0f), py = p1.y - pv * H;
        if (i > 0) dl->AddLine(prev, ImVec2(x, py), TC(VIS_PEAK_LINE));
        prev = ImVec2(x, py);
    }
    dl->PopClipRect();
    panel_title(dl, p0, "Spectrum");
}

// Oscilloscope: a window of the last samples starting at a rising zero crossing, so a steady tone stands still.
static void draw_scope_panel(ImDrawList* dl, ImVec2 p0, ImVec2 p1, const float* raw, int win) {
    const float W = p1.x - p0.x, H = p1.y - p0.y, mid = p0.y + H * 0.5f;
    dl->AddRectFilled(p0, p1, PANEL_BG, 4.0f);
    dl->PushClipRect(p0, p1, true);
    dl->AddLine(ImVec2(p0.x, mid), ImVec2(p1.x, mid), GRID);
    dl->AddLine(ImVec2(p0.x, mid - H * 0.25f), ImVec2(p1.x, mid - H * 0.25f), TCA(VIS_GRID, 70));
    dl->AddLine(ImVec2(p0.x, mid + H * 0.25f), ImVec2(p1.x, mid + H * 0.25f), TCA(VIS_GRID, 70));
    int start = fx::SPECTRUM_N - win;                                       // no crossing found: the newest window
    for (int i = std::max(0, fx::SPECTRUM_N - 2 * win); i < fx::SPECTRUM_N - win; ++i)
        if (raw[i] <= 0.0f && raw[i + 1] > 0.0f) { start = i;  break; }
    const int cols = std::max(2, (int)W);
    static std::vector<ImVec2> pts;
    pts.clear();
    for (int c = 0; c < cols; ++c) {
        const int a = start + (int)((int64_t)c * win / cols), b = std::max(a + 1, start + (int)((int64_t)(c + 1) * win / cols));
        float lo = 1e9f, hi = -1e9f;
        for (int i = a; i < b && i < fx::SPECTRUM_N; ++i) { lo = std::min(lo, raw[i]);  hi = std::max(hi, raw[i]); }
        if (lo > hi) lo = hi = 0.0f;
        const float x = p0.x + (float)c;
        if (win > cols * 2) dl->AddLine(ImVec2(x, mid - std::clamp(hi, -1.0f, 1.0f) * H * 0.5f), ImVec2(x, mid - std::clamp(lo, -1.0f, 1.0f) * H * 0.5f), TC(VIS_GOOD));
        else pts.push_back(ImVec2(x, mid - std::clamp(0.5f * (lo + hi), -1.0f, 1.0f) * H * 0.5f));
    }
    if (pts.size() > 1) dl->AddPolyline(pts.data(), (int)pts.size(), TC(VIS_GOOD), 0, 1.5f);
    dl->PopClipRect();
    panel_title(dl, p0, "Oscilloscope");
    char b[48];  std::snprintf(b, sizeof b, "%.1f ms", 1000.0 * win / g_sample_rate);
    dl->AddText(ImVec2(p1.x - ImGui::CalcTextSize(b).x - 8.0f, p0.y + 4.0f), LABEL, b);
}

// Waveform history: the last 10 seconds as a min / max envelope, newest at the right.
constexpr int HIST_COLS = 1000;
static void draw_history_panel(ImDrawList* dl, ImVec2 p0, ImVec2 p1, const float* raw, bool reset) {
    static float lo[HIST_COLS], hi[HIST_COLS];
    static int head = 0;                                                    // the column being filled
    static float acc = 0.0f, cur_lo = 0.0f, cur_hi = 0.0f;
    const float col_dur = 10.0f / HIST_COLS;
    if (reset) { std::fill(lo, lo + HIST_COLS, 0.0f);  std::fill(hi, hi + HIST_COLS, 0.0f);  head = 0;  acc = 0.0f;  cur_lo = cur_hi = 0.0f; }
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
    const int n = std::clamp((int)(dt * (float)g_sample_rate), 1, fx::SPECTRUM_N);          // the samples that came since the last frame
    float a = 0.0f, b = 0.0f;
    for (int i = fx::SPECTRUM_N - n; i < fx::SPECTRUM_N; ++i) { a = std::min(a, raw[i]);  b = std::max(b, raw[i]); }
    cur_lo = std::min(cur_lo, a);  cur_hi = std::max(cur_hi, b);
    acc += dt;
    while (acc >= col_dur) {                                                // a column is finished
        lo[head] = cur_lo;  hi[head] = cur_hi;
        head = (head + 1) % HIST_COLS;
        acc -= col_dur;  cur_lo = cur_hi = 0.0f;
    }
    const float W = p1.x - p0.x, H = p1.y - p0.y, mid = p0.y + H * 0.5f;
    dl->AddRectFilled(p0, p1, PANEL_BG, 4.0f);
    dl->PushClipRect(p0, p1, true);
    dl->AddLine(ImVec2(p0.x, mid), ImVec2(p1.x, mid), GRID);
    const int cols = std::max(1, (int)W);
    for (int c = 0; c < cols; ++c) {                                        // oldest column at the left
        const int i0 = (int)((int64_t)c * HIST_COLS / cols), i1 = std::max(i0 + 1, (int)((int64_t)(c + 1) * HIST_COLS / cols));
        float l = 0.0f, h = 0.0f;
        for (int i = i0; i < i1 && i < HIST_COLS; ++i) { const int k = (head + i) % HIST_COLS;  l = std::min(l, lo[k]);  h = std::max(h, hi[k]); }
        const float x = p0.x + (float)c + 0.5f;
        const float top = mid - std::clamp(h, -1.0f, 1.0f) * H * 0.5f, bot = mid - std::clamp(l, -1.0f, 1.0f) * H * 0.5f;
        const float peak = std::max(h, -l);
        const ImU32 col = peak > 0.9f ? TC(VIS_HOT) : peak > 0.7f ? TC(VIS_BAR_WARN) : TC(VIS_BAR_OK);
        dl->AddLine(ImVec2(x, top), ImVec2(x, std::max(bot, top + 1.0f)), col);
    }
    dl->PopClipRect();
    panel_title(dl, p0, "Waveform (last 10 s)");
}

// ---- spectrogram: time runs left to right (newest at the right), frequency bottom to top (20 Hz .. 20 kHz), colour = level ----
constexpr int SG_COLS = 512, SG_ROWS = 256;                                 // the picture; stretched to the panel
static unsigned char sg_rgba[SG_ROWS * SG_COLS * 4];
static signed char   sg_db[SG_ROWS][SG_COLS];                                // the level of every pixel (dB, -127 .. 0), kept so the colours can be redone and the mouse can read them
static int  sg_head = 0;                                                     // the column written next (the oldest one)
static float sg_acc = 0.0f;
static int  sg_range = 80;                                                   // dB shown: the bottom of the colour scale is -sg_range
static float sg_span = 10.0f;                                                // seconds across the whole picture
static SDL_Texture* sg_tex = nullptr;
static bool sg_dirty = true;

static float  sg_stops[8][3];                                                // the eight colours of the scale (the theme's), kept as numbers
static ImU32  sg_stops_src[8];
static bool   sg_stops_ready = false;
static void sg_colour(int db, unsigned char* out);
static void sg_recolour();
static void sg_sync_stops() {                                                // the theme may have changed: take the new colours and redo the picture
    bool changed = false;
    for (int i = 0; i < 8; ++i) {
        const ImU32 c = theme::col((theme::Id)(theme::VIS_SG_0 + i));
        if (sg_stops_ready && c == sg_stops_src[i]) continue;
        sg_stops_src[i] = c;  changed = true;
        sg_stops[i][0] = (float)((c >> IM_COL32_R_SHIFT) & 255);  sg_stops[i][1] = (float)((c >> IM_COL32_G_SHIFT) & 255);  sg_stops[i][2] = (float)((c >> IM_COL32_B_SHIFT) & 255);
    }
    sg_stops_ready = true;
    if (changed) sg_recolour();
}
static void sg_colour(int db, unsigned char* out) {                          // black -> purple -> red -> orange -> yellow -> white
    const float (*ST)[3] = sg_stops;
    const float v = std::clamp(((float)db + (float)sg_range) / (float)sg_range, 0.0f, 1.0f) * 7.0f;
    const int i = std::min(6, (int)v);
    const float t = v - (float)i;
    for (int k = 0; k < 3; ++k) out[k] = (unsigned char)(ST[i][k] * (1.0f - t) + ST[i + 1][k] * t + 0.5f);
    out[3] = 255;
}
static void sg_recolour() {
    for (int y = 0; y < SG_ROWS; ++y) for (int x = 0; x < SG_COLS; ++x) sg_colour(sg_db[y][x], &sg_rgba[((size_t)y * SG_COLS + x) * 4]);
    sg_dirty = true;
}
static void sg_clear() {
    sg_sync_stops();
    for (int y = 0; y < SG_ROWS; ++y) for (int x = 0; x < SG_COLS; ++x) sg_db[y][x] = -127;
    sg_recolour();  sg_head = 0;  sg_acc = 0.0f;
}
// one new column from a spectrum (SPECTRUM_N / 2 magnitudes in dB)
static void sg_push(const float* db) {
    const float bin_hz = (float)g_sample_rate / (float)fx::SPECTRUM_N;
    for (int y = 0; y < SG_ROWS; ++y) {
        const float f0 = fx::EQ_FMIN * std::pow(10.0f, 3.0f * (float)(SG_ROWS - 1 - y) / (float)SG_ROWS), f1 = fx::EQ_FMIN * std::pow(10.0f, 3.0f * (float)(SG_ROWS - y) / (float)SG_ROWS);
        const float k0 = f0 / bin_hz, k1 = f1 / bin_hz;
        float v;
        if (k1 - k0 < 1.0f) {                                                // narrower than a bin: interpolate
            const float kc = 0.5f * (k0 + k1);
            const int k = std::clamp((int)kc, 0, fx::SPECTRUM_N / 2 - 2);
            const float t = kc - (float)k;
            v = db[k] * (1.0f - t) + db[k + 1] * t;
        } else {
            v = -200.0f;
            for (int k = std::max(0, (int)k0); k <= std::min(fx::SPECTRUM_N / 2 - 1, (int)k1); ++k) v = std::max(v, db[k]);
        }
        const int d = (int)std::clamp(v, -127.0f, 0.0f);
        sg_db[y][sg_head] = (signed char)d;
        sg_colour(d, &sg_rgba[((size_t)y * SG_COLS + sg_head) * 4]);
    }
    sg_head = (sg_head + 1) % SG_COLS;
    sg_dirty = true;
}
// For a test harness that has no renderer: the picture as RGBA bytes.
const unsigned char* visual_spectrogram_rgba(int& w, int& h) { w = SG_COLS;  h = SG_ROWS;  return sg_rgba; }

static ImTextureID sg_texture() {
    if (!g_ui_renderer) return (ImTextureID)2;                              // (a test harness draws texture 2 itself)
    if (!sg_tex) {
        sg_tex = SDL_CreateTexture(g_ui_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, SG_COLS, SG_ROWS);
        if (!sg_tex) return (ImTextureID)0;
        SDL_SetTextureScaleMode(sg_tex, SDL_ScaleModeLinear);
        SDL_SetTextureBlendMode(sg_tex, SDL_BLENDMODE_BLEND);
        sg_dirty = true;
    }
    if (sg_dirty) { SDL_UpdateTexture(sg_tex, nullptr, sg_rgba, SG_COLS * 4);  sg_dirty = false; }
    return (ImTextureID)sg_tex;
}

static void draw_spectrogram_panel(ImDrawList* dl, ImVec2 p0, ImVec2 p1) {
    sg_sync_stops();
    const float W = p1.x - p0.x, H = p1.y - p0.y;
    dl->AddRectFilled(p0, p1, TC(VIS_SPEC_BG), 4.0f);
    const ImTextureID tex = sg_texture();
    if (tex) {                                                              // the ring of columns: the oldest (at sg_head) goes to the left edge
        const float u = (float)sg_head / (float)SG_COLS, wl = W * (1.0f - u);
        if (sg_head < SG_COLS) dl->AddImage(tex, p0, ImVec2(p0.x + wl, p1.y), ImVec2(u, 0.0f), ImVec2(1.0f, 1.0f));
        if (sg_head > 0)       dl->AddImage(tex, ImVec2(p0.x + wl, p0.y), p1, ImVec2(0.0f, 0.0f), ImVec2(u, 1.0f));
    }
    dl->PushClipRect(p0, p1, true);
    static const float FR[] = { 50, 100, 200, 500, 1000, 2000, 5000, 10000 };
    for (float f : FR) {                                                    // frequency lines and labels
        const float y = p1.y - H * std::log10(f / fx::EQ_FMIN) / 3.0f;
        dl->AddLine(ImVec2(p0.x, y), ImVec2(p1.x, y), TCA(VIS_SPEC_LINE, 40));
        char b[40];
        if (f >= 1000.0f) std::snprintf(b, sizeof b, "%g kHz", f / 1000.0f); else std::snprintf(b, sizeof b, "%g Hz", f);
        const ImVec2 ts = ImGui::CalcTextSize(b);
        dl->AddRectFilled(ImVec2(p0.x + 3.0f, y - ts.y - 1.0f), ImVec2(p0.x + 9.0f + ts.x, y + 1.0f), TC(VIS_SPEC_LABEL_BG), 2.0f);
        dl->AddText(ImVec2(p0.x + 6.0f, y - ts.y), TC(VIS_TEXT), b);
    }
    const int ticks = sg_span >= 40.0f ? 8 : sg_span >= 20.0f ? 4 : 5;     // time lines: -span .. now
    for (int i = 1; i < ticks; ++i) {
        const float x = p0.x + W * (float)i / (float)ticks;
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), TCA(VIS_SPEC_LINE, 25));
        char b[40];  std::snprintf(b, sizeof b, "-%g s", sg_span * (float)(ticks - i) / (float)ticks);
        dl->AddText(ImVec2(x + 3.0f, p0.y + 2.0f), TCA(VIS_TEXT, 220), b);
    }
    dl->PopClipRect();
    if (ImGui::IsMouseHoveringRect(p0, p1)) {                               // what is under the mouse
        const ImVec2 m = ImGui::GetMousePos();
        const float fx_ = (m.x - p0.x) / W, fy_ = (p1.y - m.y) / H;
        const int col = (sg_head + std::clamp((int)(fx_ * SG_COLS), 0, SG_COLS - 1)) % SG_COLS, row = std::clamp((int)((1.0f - fy_) * SG_ROWS), 0, SG_ROWS - 1);
        const float hz = fx::EQ_FMIN * std::pow(10.0f, 3.0f * fy_);
        char hb[24];
        if (hz >= 1000.0f) std::snprintf(hb, sizeof hb, "%.2f kHz", hz / 1000.0f); else std::snprintf(hb, sizeof hb, "%.0f Hz", hz);
        ImGui::SetTooltip("%s\n%.1f s ago\n%d dB", hb, sg_span * (1.0f - fx_), (int)sg_db[row][col]);
    }
}

// ---- loudness history: momentary / short-term / integrated loudness (LUFS) of the final output, and its peak ----
static loud::Meter g_meter;
static float g_loud_span = 180.0f;                                         // seconds across the graph

static void loudness_feed(int src) {
    static uint32_t cursor = 0xFFFFFFFFu;
    static double last = -1.0;
    static int last_src = -2;
    if (src != last_src) { last_src = src;  g_meter.reset();  cursor = 0xFFFFFFFFu;  last = -1.0; }   // another source: the measurement starts afresh
    static std::vector<LoudBlock> got;
    const double now = ImGui::GetTime();
    if (last < 0.0 || now - last > 0.3) {                                  // the view was not open: the audio thread stopped measuring
        if (last >= 0.0) {
            const int gap = std::min(36000, (int)((now - last) * 10.0));  // the time in between counts as silence, so the graph keeps its time axis
            for (int i = 0; i < gap; ++i) g_meter.push(0.0f, 0.0f, 0.0f);
        }
        cursor = 0xFFFFFFFFu;
    }
    last = now;
    got.clear();
    vis_loudness_poll(cursor, got, src);
    for (const LoudBlock& b : got) g_meter.push(b.ms_l, b.ms_r, b.peak, b.tpeak);
}

static void draw_loudness_view(ImVec2 o, float w, float h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();
    const float fs = ImGui::GetFontSize(), big = fs * 1.9f;
    const float side = std::min(260.0f, w * 0.34f), gap = 8.0f;
    // the numbers
    const ImVec2 a0 = o, a1(o.x + side, o.y + h);
    dl->AddRectFilled(a0, a1, PANEL_BG, 4.0f);
    auto lufs_txt = [](double v, char* b, size_t n) { if (v <= -150.0) std::snprintf(b, n, "-inf"); else std::snprintf(b, n, "%.1f", v); };
    const double mom = g_meter.momentary(), st = g_meter.short_term(), integ = g_meter.integrated();
    struct Row { const char* name; double v; const char* unit; ImU32 col; };
    const double pk_db = g_meter.max_tpeak > 1e-6f ? 20.0 * std::log10((double)g_meter.max_tpeak) : -200.0;      // the true peak, since the reset
    const double sp_db = g_meter.max_peak > 1e-6f ? 20.0 * std::log10((double)g_meter.max_peak) : -200.0;
    const Row rows[] = { { "Momentary (400 ms)", mom, "LUFS", TC(VIS_MOMENTARY) }, { "Short-term (3 s)", st, "LUFS", TC(VIS_SHORT) },
                         { "Integrated", integ, "LUFS", TC(VIS_GOOD) }, { "True peak", pk_db, "dBTP", pk_db > -1.0 ? TC(VIS_HOT) : TC(VIS_TEXT) } };
    float y = a0.y + 8.0f;
    for (const Row& r : rows) {
        dl->AddText(ImVec2(a0.x + 10.0f, y), LABEL, r.name);
        char b[24];  lufs_txt(r.v, b, sizeof b);
        dl->AddText(font, big, ImVec2(a0.x + 10.0f, y + fs + 2.0f), r.col, b);
        dl->AddText(ImVec2(a0.x + 18.0f + ImGui::CalcTextSize(b).x * big / fs, y + fs + 2.0f + big - fs - 1.0f), LABEL, r.unit);
        y += fs + big + 14.0f;
    }
    char b[64], b1[16], b2[16];
    lufs_txt(g_meter.max_momentary, b1, sizeof b1);  lufs_txt(g_meter.max_short, b2, sizeof b2);
    std::snprintf(b, sizeof b, "Max momentary %s, max short-term %s", b1, b2);
    const float ly = std::min(y, a1.y - 2.0f * fs - 8.0f);
    dl->AddText(ImVec2(a0.x + 10.0f, ly), LABEL, b);
    { char sp[40];  if (sp_db > -150.0) std::snprintf(sp, sizeof sp, "Sample peak %.1f dBFS", sp_db); else std::snprintf(sp, sizeof sp, "Sample peak -inf");
      dl->AddText(ImVec2(a0.x + 10.0f, ly + fs + 2.0f), LABEL, sp); }

    // the graph
    const ImVec2 p0(o.x + side + gap, o.y), p1(o.x + w, o.y + h);
    const float W = p1.x - p0.x, H = p1.y - p0.y;
    constexpr double TOP = 0.0, BOTTOM = -60.0;
    auto yv = [&](double v) { return p0.y + (float)((TOP - std::clamp(v, BOTTOM, TOP)) / (TOP - BOTTOM)) * H; };
    dl->AddRectFilled(p0, p1, PANEL_BG, 4.0f);
    dl->PushClipRect(p0, p1, true);
    for (int v = -10; v > -60; v -= 10) {
        dl->AddLine(ImVec2(p0.x, yv(v)), ImVec2(p1.x, yv(v)), GRID);
        char t[16];  std::snprintf(t, sizeof t, "%d", v);
        dl->AddText(ImVec2(p0.x + 4.0f, yv(v) - fs - 1.0f), LABEL, t);
    }
    struct Ref { double v; const char* name; };
    static const Ref REFS[] = { { -14.0, "-14 streaming" }, { -23.0, "-23 EBU R128" } };
    for (const Ref& r : REFS) {                                              // the usual targets, dashed
        for (float x = p0.x; x < p1.x; x += 10.0f) dl->AddLine(ImVec2(x, yv(r.v)), ImVec2(std::min(x + 5.0f, p1.x), yv(r.v)), TCA(VIS_TARGET, 110));
        dl->AddText(ImVec2(p1.x - ImGui::CalcTextSize(r.name).x - 6.0f, yv(r.v) - fs - 1.0f), TCA(VIS_TARGET, 200), r.name);
    }
    const int span_blocks = (int)(g_loud_span * 10.0f), nb = (int)g_meter.blocks();
    const int cols = std::max(2, (int)W);
    static std::vector<ImVec2> pm, ps;
    pm.clear();  ps.clear();
    for (int c = 0; c < cols; ++c) {
        const int idx = nb - 1 - (int)((int64_t)(cols - 1 - c) * span_blocks / cols);
        if (idx < 0) continue;
        const float x = p0.x + (float)c * W / (float)cols;
        if (idx >= loud::MOMENTARY_BLOCKS - 1) pm.push_back(ImVec2(x, yv(g_meter.momentary_at(idx))));     // (the first 0.4 s / 3 s have no value yet)
        if (idx >= loud::SHORT_BLOCKS - 1)     ps.push_back(ImVec2(x, yv(g_meter.short_at(idx))));
    }
    if (pm.size() > 1) dl->AddPolyline(pm.data(), (int)pm.size(), TCA(VIS_MOMENTARY, 150), 0, 1.0f);
    if (ps.size() > 1) dl->AddPolyline(ps.data(), (int)ps.size(), TC(VIS_SHORT), 0, 2.0f);
    if (integ > -150.0) {                                                    // the integrated loudness, a line across
        const float yi = yv(integ);
        dl->AddLine(ImVec2(p0.x, yi), ImVec2(p1.x, yi), TCA(VIS_GOOD, 200), 1.0f);
    }
    const int ticks = g_loud_span >= 600.0f ? 10 : g_loud_span >= 180.0f ? 6 : 6;
    for (int i = 1; i < ticks; ++i) {
        const float x = p0.x + W * (float)i / (float)ticks;
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), TCA(VIS_GRID, 90));
        char t[40];  std::snprintf(t, sizeof t, "-%g s", g_loud_span * (float)(ticks - i) / (float)ticks);
        dl->AddText(ImVec2(x + 3.0f, p1.y - fs - 3.0f), LABEL, t);
    }
    dl->PopClipRect();
    dl->AddText(ImVec2(p0.x + 8.0f, p0.y + 4.0f), LABEL, "Loudness (LUFS)");
    if (ImGui::IsMouseHoveringRect(p0, p1) && nb > 0) {
        const ImVec2 m = ImGui::GetMousePos();
        const float f = std::clamp((m.x - p0.x) / W, 0.0f, 1.0f);
        const int idx = nb - 1 - (int)((1.0f - f) * (float)span_blocks);
        if (idx >= 0) {
            dl->AddLine(ImVec2(m.x, p0.y), ImVec2(m.x, p1.y), TCA(VIS_SPEC_LINE, 70));
            char t1[16], t2[16];
            lufs_txt(g_meter.momentary_at(idx), t1, sizeof t1);  lufs_txt(g_meter.short_at(idx), t2, sizeof t2);
            ImGui::SetTooltip("%.1f s ago\nMomentary %s LUFS\nShort-term %s LUFS", (1.0f - f) * g_loud_span, t1, t2);
        }
    }
}

// ---- the phase view: vectorscope, correlation meter, balance ----
static int   g_ph_gain = 0;                                                // 0 = Auto, 1.. = a fixed gain (+0, +6, +12, +18 dB)
static float g_ph_corr = 0.0f, g_ph_min = 1.0f, g_ph_peak = 0.5f, g_ph_bal = 0.0f;
static bool  g_ph_valid = false;                                           // false while the output is silent
static float g_ph_acc = 0.0f;
constexpr int PH_HIST = 600;                                               // 10 samples a second: one minute
static float g_ph_hist[PH_HIST];                                           // NAN = silence
static int   g_ph_hn = 0;
static float g_ph_l[4096], g_ph_r[4096];

static void phase_reset() { g_ph_min = 1.0f;  g_ph_hn = 0; }

// Reads the stereo ring and updates the measurements. The correlation is the Pearson ratio sum(LR) / sqrt(sum(L^2) * sum(R^2)) over the last 4096 samples, smoothed.
static void phase_feed(int src) {
    constexpr int N = 4096;
    static int last_src = -2;
    if (src != last_src) { last_src = src;  phase_reset();  g_ph_corr = 0.0f;  g_ph_bal = 0.0f;  g_ph_peak = 0.5f; }
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
    vis_stereo_get(g_ph_l, g_ph_r, N, src);
    double ll = 0, rr = 0, lr = 0;  float pk = 0.0f;
    for (int i = 0; i < N; ++i) {
        const double l = g_ph_l[i], r = g_ph_r[i];
        ll += l * l;  rr += r * r;  lr += l * r;
        pk = std::max(pk, std::max(std::fabs(g_ph_l[i] + g_ph_r[i]), std::fabs(g_ph_l[i] - g_ph_r[i])) * 0.70710678f);
    }
    const double rms_l = std::sqrt(ll / N), rms_r = std::sqrt(rr / N);
    g_ph_valid = std::max(rms_l, rms_r) > 1e-4;                            // about -80 dB
    const float k = 1.0f - std::exp(-dt / 0.12f);                          // ~0.25 s to settle
    if (g_ph_valid) {
        const float c = (float)std::clamp(lr / std::sqrt(std::max(ll * rr, 1e-30)), -1.0, 1.0);
        g_ph_corr += (c - g_ph_corr) * k;
        g_ph_min = std::min(g_ph_min, g_ph_corr);
        const float bal = (float)std::clamp(20.0 * std::log10((rms_r + 1e-9) / (rms_l + 1e-9)), -12.0, 12.0);
        g_ph_bal += (bal - g_ph_bal) * k;
        g_ph_peak = pk > g_ph_peak ? pk : g_ph_peak + (pk - g_ph_peak) * (1.0f - std::exp(-dt / 1.5f));
    }
    g_ph_acc += dt;
    for (int guard = 0; g_ph_acc >= 0.1f && guard < 8; ++guard, g_ph_acc -= 0.1f) {
        if (g_ph_hn == PH_HIST) { std::memmove(g_ph_hist, g_ph_hist + 1, sizeof(float) * (PH_HIST - 1));  --g_ph_hn; }
        g_ph_hist[g_ph_hn++] = g_ph_valid ? g_ph_corr : NAN;
    }
    if (g_ph_acc > 0.1f) g_ph_acc = 0.0f;
}

static ImU32 corr_colour(float c, int a = 255) {
    if (c >= 0.5f) return TCA(VIS_GOOD, a);
    if (c >= 0.0f) return TCA(VIS_WARN, a);
    return TCA(VIS_HOT, a);
}

static void draw_vectorscope(ImDrawList* dl, ImVec2 p0, ImVec2 p1) {
    ImFont* font = ImGui::GetFont();  (void)font;
    const float fs = ImGui::GetFontSize();
    dl->AddRectFilled(p0, p1, PANEL_BG, 4.0f);
    const ImVec2 c((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f);
    const float R = std::min(p1.x - p0.x, p1.y - p0.y) * 0.5f - fs - 8.0f;
    dl->AddCircle(c, R, GRID, 64);
    dl->AddCircle(c, R * 0.5f, TCA(VIS_GRID, 80), 48);
    dl->AddLine(ImVec2(c.x, c.y - R), ImVec2(c.x, c.y + R), GRID);                         // mid (L = R)
    dl->AddLine(ImVec2(c.x - R, c.y), ImVec2(c.x + R, c.y), GRID);                         // side (L = -R)
    const float d = R * 0.70710678f;
    dl->AddLine(ImVec2(c.x - d, c.y - d), ImVec2(c.x + d, c.y + d), TCA(VIS_GRID, 110));
    dl->AddLine(ImVec2(c.x - d, c.y + d), ImVec2(c.x + d, c.y - d), TCA(VIS_GRID, 110));
    auto lab = [&](const char* t, float x, float y) { const ImVec2 ts = ImGui::CalcTextSize(t);  dl->AddText(ImVec2(x - ts.x * 0.5f, y - ts.y * 0.5f), LABEL, t); };
    lab("M", c.x, c.y - R - fs * 0.6f - 2.0f);   lab("S", c.x + R + fs * 0.6f + 2.0f, c.y);
    lab("L", c.x - d - fs * 0.5f - 2.0f, c.y - d - fs * 0.5f - 2.0f);   lab("R", c.x + d + fs * 0.5f + 2.0f, c.y - d - fs * 0.5f - 2.0f);

    constexpr int N = 2048;                                                // the last ~43 ms, in four tiers of growing brightness
    static const float GAINS[] = { 1.0f, 2.0f, 4.0f, 8.0f };
    const float gain = g_ph_gain == 0 ? std::clamp(0.9f / std::max(g_ph_peak, 0.02f), 1.0f, 40.0f) : GAINS[g_ph_gain - 1];
    dl->PushClipRect(ImVec2(c.x - R - 2, c.y - R - 2), ImVec2(c.x + R + 2, c.y + R + 2), true);
    static std::vector<ImVec2> pts;
    for (int tier = 0; tier < 4; ++tier) {
        pts.clear();
        for (int i = tier * (N / 4); i < (tier + 1) * (N / 4) + (tier < 3 ? 1 : 0); ++i) {
            const float l = g_ph_l[4096 - N + i], r = g_ph_r[4096 - N + i];
            pts.push_back(ImVec2(c.x + (r - l) * 0.70710678f * gain * R, c.y - (l + r) * 0.70710678f * gain * R));
        }
        const int a = 40 + tier * 55;
        dl->AddPolyline(pts.data(), (int)pts.size(), TCA(VIS_SCOPE, a), 0, tier == 3 ? 1.4f : 1.0f);
    }
    dl->PopClipRect();
    char t[48];  std::snprintf(t, sizeof t, g_ph_gain == 0 ? "Auto  x%.1f" : "x%.0f", gain);
    dl->AddText(ImVec2(p0.x + 8.0f, p0.y + 4.0f), LABEL, t);
    if (!g_ph_valid) dl->AddText(ImVec2(c.x - ImGui::CalcTextSize("silent").x * 0.5f, c.y + R * 0.3f), LABEL, "silent");
}

static void draw_phase_view(ImVec2 o, float w, float h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float fs = ImGui::GetFontSize(), gap = 8.0f;
    const float side = std::min(h, w * 0.5f);
    draw_vectorscope(dl, o, ImVec2(o.x + side, o.y + side));
    const float x0 = o.x + side + gap, x1 = o.x + w;
    const float pw = x1 - x0;
    if (pw < 120.0f) return;

    // the correlation meter: -1 .. +1
    const float mh = fs * 2.0f + 46.0f;
    dl->AddRectFilled(ImVec2(x0, o.y), ImVec2(x1, o.y + mh), PANEL_BG, 4.0f);
    dl->AddText(ImVec2(x0 + 10.0f, o.y + 6.0f), LABEL, "Correlation");
    char t[32];
    if (g_ph_valid) std::snprintf(t, sizeof t, "%+.2f", g_ph_corr); else std::snprintf(t, sizeof t, "--");
    const ImVec2 ts = ImGui::CalcTextSize(t);
    dl->AddText(ImVec2(x1 - 10.0f - ts.x, o.y + 6.0f), g_ph_valid ? corr_colour(g_ph_corr) : LABEL, t);
    const float bx0 = x0 + 14.0f, bx1 = x1 - 14.0f, by0 = o.y + fs + 16.0f, by1 = by0 + 14.0f;
    auto xc = [&](float v) { return bx0 + (v + 1.0f) * 0.5f * (bx1 - bx0); };
    dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx1, by1), TC(VIS_METER_BG));
    if (g_ph_valid) dl->AddRectFilled(ImVec2(xc(0.0f), by0), ImVec2(xc(g_ph_corr), by1), corr_colour(g_ph_corr, 230));
    dl->AddLine(ImVec2(xc(0.0f), by0 - 3.0f), ImVec2(xc(0.0f), by1 + 3.0f), TCA(VIS_TEXT, 200));
    if (g_ph_min < 1.0f) dl->AddLine(ImVec2(xc(g_ph_min), by0 - 2.0f), ImVec2(xc(g_ph_min), by1 + 2.0f), TC(VIS_HOT), 2.0f);   // the lowest value held
    const char* ends[] = { "-1", "0", "+1" };
    for (int i = 0; i < 3; ++i) {
        const float x = xc(-1.0f + (float)i);
        const ImVec2 es = ImGui::CalcTextSize(ends[i]);
        dl->AddText(ImVec2(std::clamp(x - es.x * 0.5f, bx0 - 6.0f, bx1 - es.x + 6.0f), by1 + 4.0f), LABEL, ends[i]);
    }
    float y = o.y + mh + gap;

    // the balance
    const float bh = fs * 2.0f + 38.0f;                                    // room for the L / R letters under the bar
    dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + bh), PANEL_BG, 4.0f);
    dl->AddText(ImVec2(x0 + 10.0f, y + 6.0f), LABEL, "Balance");
    if (g_ph_valid) {
        if (std::fabs(g_ph_bal) < 0.1f) std::snprintf(t, sizeof t, "centre"); else std::snprintf(t, sizeof t, "%s %.1f dB", g_ph_bal < 0 ? "L" : "R", std::fabs(g_ph_bal));
    } else std::snprintf(t, sizeof t, "--");
    dl->AddText(ImVec2(x1 - 10.0f - ImGui::CalcTextSize(t).x, y + 6.0f), LABEL, t);
    const float cy0 = y + fs + 16.0f, cy1 = cy0 + 12.0f;
    auto xb = [&](float v) { return bx0 + (v + 12.0f) / 24.0f * (bx1 - bx0); };
    dl->AddRectFilled(ImVec2(bx0, cy0), ImVec2(bx1, cy1), TC(VIS_METER_BG));
    if (g_ph_valid) dl->AddRectFilled(ImVec2(xb(0.0f), cy0), ImVec2(xb(g_ph_bal), cy1), TCA(VIS_MOMENTARY, 220));
    dl->AddLine(ImVec2(xb(0.0f), cy0 - 3.0f), ImVec2(xb(0.0f), cy1 + 3.0f), TCA(VIS_TEXT, 200));
    dl->AddText(ImVec2(bx0, cy1 + 3.0f), LABEL, "L");
    dl->AddText(ImVec2(bx1 - ImGui::CalcTextSize("R").x, cy1 + 3.0f), LABEL, "R");
    y += bh + gap;

    // the history of the correlation, the last minute
    const float hh = std::max(60.0f, o.y + side - y);
    const ImVec2 q0(x0, y), q1(x1, y + hh);
    dl->AddRectFilled(q0, q1, PANEL_BG, 4.0f);
    const float gy0 = q0.y + fs + 8.0f, gy1 = q1.y - 6.0f;
    auto yh = [&](float v) { return gy0 + (1.0f - v) * 0.5f * (gy1 - gy0); };
    dl->AddText(ImVec2(q0.x + 10.0f, q0.y + 4.0f), LABEL, "Correlation, last minute");
    dl->PushClipRect(q0, q1, true);
    for (int v = -1; v <= 1; ++v) dl->AddLine(ImVec2(q0.x, yh((float)v)), ImVec2(q1.x, yh((float)v)), v == 0 ? GRID : TCA(VIS_GRID, 80));
    const float W = q1.x - q0.x - 20.0f;
    static std::vector<ImVec2> seg;
    seg.clear();
    auto flush = [&] { if (seg.size() > 1) dl->AddPolyline(seg.data(), (int)seg.size(), TC(VIS_CORR_LINE), 0, 1.5f);  seg.clear(); };
    for (int i = 0; i < g_ph_hn; ++i) {
        const float x = q1.x - 10.0f - (float)(g_ph_hn - 1 - i) * W / (float)PH_HIST;
        if (std::isnan(g_ph_hist[i])) { flush();  continue; }
        seg.push_back(ImVec2(x, yh(g_ph_hist[i])));
    }
    flush();
    dl->PopClipRect();
    for (int v = -1; v <= 1; ++v) { char b[8];  std::snprintf(b, sizeof b, "%+d", v);  if (v == 0) std::snprintf(b, sizeof b, "0");  dl->AddText(ImVec2(q1.x - 10.0f - ImGui::CalcTextSize(b).x, yh((float)v) - (v == 1 ? 0.0f : v == 0 ? fs * 0.5f : fs)), LABEL, b); }
    if (y + hh + gap + fs < o.y + h) {
        ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + side + 4.0f));
        ImGui::TextDisabled("+1: mono, safe to sum.   0: wide, uncorrelated.   Negative: out of phase, it thins out when summed to mono.");
    }
}

static int g_vis_src = -1;                                                  // the source picked (see VIS_REC0)

void draw_visual_tab(Synth& s) {
    int& src = g_vis_src;                                                    // -1 = the final output, 0..15 = a channel (after its equalizer), 16 / 17 = Rec 1 / Rec 2 input
    static float win_ms = 15.0f;                                            // the oscilloscope's window
    static int last_src = -2;
    static int view = 0;                                                    // 0 = Overview (spectrum, oscilloscope, waveform), 1 = Spectrogram, 2 = Loudness, 3 = Phase
    static bool sg_ready = false;
    if (!sg_ready) { sg_clear();  sg_ready = true; }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Source");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220.0f);
    auto rec_text = [](int c) { return "Rec " + std::to_string(c + 1) + " input" + (arec::is_open(c) ? " (live)" : " (not armed)"); };
    auto take_text = [](int c) { return "Rec " + std::to_string(c + 1) + " takes (playing)"; };
    const std::string cur = src < 0 ? "Master (the final output)" : vis_is_rec(src) ? rec_text(src - VIS_REC0) : vis_is_take(src) ? take_text(src - VIS_TAKE0) : ch_text(s, src);
    if (ImGui::BeginCombo("##vsrc", cur.c_str())) {
        if (ImGui::Selectable("Master (the final output)", src < 0)) src = -1;
        for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
            ImGui::PushID(c);
            if (ImGui::Selectable(ch_text(s, c).c_str(), src == c)) src = c;
            ImGui::PopID();
        }
        ImGui::Separator();
        for (int c = 0; c < arec::CHANNELS; ++c) {
            ImGui::PushID(100 + c);
            if (ImGui::Selectable(rec_text(c).c_str(), src == VIS_REC0 + c)) src = VIS_REC0 + c;
            ImGui::PopID();
        }
        for (int c = 0; c < arec::CHANNELS; ++c) {
            ImGui::PushID(200 + c);
            if (ImGui::Selectable(take_text(c).c_str(), src == VIS_TAKE0 + c)) src = VIS_TAKE0 + c;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine(0.0f, 20.0f);
    if (TextButton("Overview", view == 0)) view = 0;
    ImGui::SameLine();
    if (TextButton("Spectrogram", view == 1)) view = 1;
    ImGui::SameLine();
    if (TextButton("Loudness", view == 2)) view = 2;
    ImGui::SameLine();
    if (TextButton("Phase", view == 3)) view = 3;
    if (view == 3) {                                                        // each view's controls get a row of their own, so a small window reaches them
        static const char* GAIN_NAMES[] = { "Auto", "x1 (0 dB)", "x2 (+6 dB)", "x4 (+12 dB)", "x8 (+18 dB)" };
        ImGui::TextUnformatted("Scope gain");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::Combo("##phgain", &g_ph_gain, GAIN_NAMES, 5);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Auto zooms the picture to the loudness of the music.");
        ImGui::SameLine();
        if (ImGui::Button("Reset")) phase_reset();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Forget the lowest correlation (the red mark) and the history.\nThe source is measured only while this view is open.");
    } else if (view == 2) {
        static const float SPANS[] = { 60.0f, 180.0f, 600.0f };
        static const char* SPAN_NAMES[] = { "1 min", "3 min", "10 min" };
        int si = 1;  for (int i = 0; i < 3; ++i) if (SPANS[i] == g_loud_span) si = i;
        ImGui::TextUnformatted("Time");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f);
        if (ImGui::Combo("##ldspan", &si, SPAN_NAMES, 3)) g_loud_span = SPANS[si];
        ImGui::SameLine();
        if (ImGui::Button("Reset")) g_meter.reset();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Start the integrated loudness, the maximums and the graph afresh.");
        ImGui::SameLine();
        ImGui::TextDisabled(vis_is_rec(src) ? "Measured while this view is open. An input is measured as it comes in, before the level and balance of its strip."
                                                      : vis_is_take(src) ? "Measured while this view is open. The takes are measured as they play, after their level, balance, mute and solo."
                                                      : "Measured while this view is open. A channel is measured after its equalizer, before mute, pan, sends and the master.");
    } else if (view == 0) {
        ImGui::TextUnformatted("Scope window");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160.0f);
        ImGui::SliderFloat("##vwin", &win_ms, 2.0f, 45.0f, "%.1f ms", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How much time the oscilloscope shows (up to 45 ms).");
    } else {
        static const float SPANS[] = { 5.0f, 10.0f, 20.0f, 40.0f };
        static const char* SPAN_NAMES[] = { "5 s", "10 s", "20 s", "40 s" };
        static const int RANGES[] = { 60, 80, 100 };
        static const char* RANGE_NAMES[] = { "60 dB", "80 dB", "100 dB" };
        int si = 1;  for (int i = 0; i < 4; ++i) if (SPANS[i] == sg_span) si = i;
        int ri = 1;  for (int i = 0; i < 3; ++i) if (RANGES[i] == sg_range) ri = i;
        ImGui::TextUnformatted("Time");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(80.0f);
        if (ImGui::Combo("##sgspan", &si, SPAN_NAMES, 4)) sg_span = SPANS[si];
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How much time the picture holds.");
        ImGui::SameLine();
        ImGui::TextUnformatted("Range");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f);
        if (ImGui::Combo("##sgrange", &ri, RANGE_NAMES, 3)) { sg_range = RANGES[ri];  sg_recolour(); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The levels the colours cover: the quietest colour is this many dB below full scale.");
        ImGui::SameLine();
        if (ImGui::Button("Clear")) sg_clear();
    }

    if (vis_is_rec(src)) {                                                  // the live input: what comes in before and while recording
        ImGui::AlignTextToFramePadding();
        if (arec::is_open(src - VIS_REC0)) ImGui::TextDisabled("Live input: %s", arec::input_info(src - VIS_REC0).c_str());
        else ImGui::TextDisabled("Rec %d is not armed: arm it (its R button, or its Mixer strip) to see its input.", src - VIS_REC0 + 1);
    }
    if (vis_is_take(src)) {                                                 // the recorded takes: they sound only while the song plays
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Rec %d takes: shown while the song plays and a take sounds (and the Mon input), after its equalizer.", src - VIS_TAKE0 + 1);
    }
    if (view == 2) {
        loudness_feed(src);
        const ImVec2 o2 = ImGui::GetCursorScreenPos(), av2 = ImGui::GetContentRegionAvail();
        const float w2 = std::max(300.0f, av2.x), h2 = std::max(160.0f, av2.y - 4.0f);
        draw_loudness_view(o2, w2, h2);
        ImGui::Dummy(ImVec2(w2, h2));
        return;
    }
    if (view == 3) {
        phase_feed(src);
        const ImVec2 o3 = ImGui::GetCursorScreenPos(), av3 = ImGui::GetContentRegionAvail();
        const float w3 = std::max(300.0f, av3.x), h3 = std::max(200.0f, av3.y - 24.0f);
        draw_phase_view(o3, w3, h3);
        ImGui::Dummy(ImVec2(w3, h3 + 20.0f));
        return;
    }
    static float raw[fx::SPECTRUM_N], db[fx::SPECTRUM_N / 2];
    vis_spectrum_get(raw, src);
    fx::spectrum_db(raw, db);
    const bool changed = src != last_src;
    last_src = src;
    if (changed) sg_clear();
    sg_acc += std::min(ImGui::GetIO().DeltaTime, 0.1f);                     // the spectrogram's columns: one every span / SG_COLS seconds
    const float col_dur = sg_span / (float)SG_COLS;
    for (int guard = 0; sg_acc >= col_dur && guard < 64; ++guard) { sg_push(db);  sg_acc -= col_dur; }
    if (sg_acc > col_dur) sg_acc = 0.0f;

    const ImVec2 o = ImGui::GetCursorScreenPos(), av = ImGui::GetContentRegionAvail();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float w = std::max(100.0f, av.x);
    if (view == 1) {
        const float h = std::max(80.0f, av.y - 4.0f);
        draw_spectrogram_panel(dl, o, ImVec2(o.x + w, o.y + h));
        ImGui::Dummy(ImVec2(w, h));
        return;
    }
    const float gap = 8.0f, h = std::max(60.0f, (av.y - 2.0f * gap) / 3.0f);
    const int win = std::clamp((int)((double)win_ms * 0.001 * g_sample_rate), 64, fx::SPECTRUM_N / 2);
    draw_spectrum_panel(dl, o, ImVec2(o.x + w, o.y + h), db, changed);
    draw_scope_panel(dl, ImVec2(o.x, o.y + h + gap), ImVec2(o.x + w, o.y + 2.0f * h + gap), raw, win);
    draw_history_panel(dl, ImVec2(o.x, o.y + 2.0f * (h + gap)), ImVec2(o.x + w, o.y + 3.0f * h + 2.0f * gap), raw, changed);
    ImGui::Dummy(ImVec2(w, 3.0f * h + 2.0f * gap));
}
