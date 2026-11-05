// The Visual tab: what the output looks like (spectrum, oscilloscope, waveform history). A hidden tab: a key sequence on the keyboard shows or hides it.
#include "ui_internal.h"
#include "fx.h"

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
static const ImU32 PANEL_BG = IM_COL32(18, 20, 26, 255), GRID = IM_COL32(60, 64, 76, 160), LABEL = IM_COL32(150, 155, 170, 255);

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
        char b[16];  std::snprintf(b, sizeof b, "-%d dB", 20 * d);
        dl->AddText(ImVec2(p1.x - ImGui::CalcTextSize(b).x - 6.0f, y - ImGui::GetTextLineHeight() - 1.0f), LABEL, b);
    }
    static const float FR[] = { 50, 100, 200, 500, 1000, 2000, 5000, 10000 };       // frequency lines
    for (float f : FR) {
        const float x = p0.x + W * std::log10(f / fx::EQ_FMIN) / 3.0f;
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), GRID);
        char b[16];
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
    for (int i = 0; i < cols; ++i) {
        const float v = std::clamp((level(sm, i) + 80.0f) / 80.0f, 0.0f, 1.0f);
        const float x = p0.x + (float)i + 0.5f;
        const ImU32 c = ImGui::ColorConvertFloat4ToU32(ImVec4(0.25f + 0.65f * v, 0.75f - 0.35f * v, 0.95f - 0.6f * v, 0.85f));     // blue when low, warmer when loud
        if (v > 0.002f) dl->AddRectFilled(ImVec2(x - 0.5f, p1.y - v * H), ImVec2(x + 0.5f, p1.y), c);
        const float pv = std::clamp((level(pk, i) + 80.0f) / 80.0f, 0.0f, 1.0f), py = p1.y - pv * H;
        if (i > 0) dl->AddLine(prev, ImVec2(x, py), IM_COL32(255, 190, 90, 200));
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
    dl->AddLine(ImVec2(p0.x, mid - H * 0.25f), ImVec2(p1.x, mid - H * 0.25f), IM_COL32(60, 64, 76, 70));
    dl->AddLine(ImVec2(p0.x, mid + H * 0.25f), ImVec2(p1.x, mid + H * 0.25f), IM_COL32(60, 64, 76, 70));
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
        if (win > cols * 2) dl->AddLine(ImVec2(x, mid - std::clamp(hi, -1.0f, 1.0f) * H * 0.5f), ImVec2(x, mid - std::clamp(lo, -1.0f, 1.0f) * H * 0.5f), IM_COL32(120, 230, 170, 255));
        else pts.push_back(ImVec2(x, mid - std::clamp(0.5f * (lo + hi), -1.0f, 1.0f) * H * 0.5f));
    }
    if (pts.size() > 1) dl->AddPolyline(pts.data(), (int)pts.size(), IM_COL32(120, 230, 170, 255), 0, 1.5f);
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
        const ImU32 col = peak > 0.9f ? IM_COL32(230, 90, 80, 255) : peak > 0.7f ? IM_COL32(230, 200, 70, 255) : IM_COL32(90, 170, 240, 255);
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

static void sg_colour(int db, unsigned char* out) {                          // black -> purple -> red -> orange -> yellow -> white
    static const float ST[][3] = { { 0, 0, 4 }, { 40, 11, 84 }, { 101, 21, 110 }, { 159, 42, 99 }, { 212, 72, 66 }, { 245, 125, 21 }, { 250, 193, 39 }, { 252, 255, 164 } };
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
    const float W = p1.x - p0.x, H = p1.y - p0.y;
    dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 4, 255), 4.0f);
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
        dl->AddLine(ImVec2(p0.x, y), ImVec2(p1.x, y), IM_COL32(255, 255, 255, 40));
        char b[16];
        if (f >= 1000.0f) std::snprintf(b, sizeof b, "%g kHz", f / 1000.0f); else std::snprintf(b, sizeof b, "%g Hz", f);
        const ImVec2 ts = ImGui::CalcTextSize(b);
        dl->AddRectFilled(ImVec2(p0.x + 3.0f, y - ts.y - 1.0f), ImVec2(p0.x + 9.0f + ts.x, y + 1.0f), IM_COL32(0, 0, 0, 120), 2.0f);
        dl->AddText(ImVec2(p0.x + 6.0f, y - ts.y), IM_COL32(220, 222, 232, 255), b);
    }
    const int ticks = sg_span >= 40.0f ? 8 : sg_span >= 20.0f ? 4 : 5;     // time lines: -span .. now
    for (int i = 1; i < ticks; ++i) {
        const float x = p0.x + W * (float)i / (float)ticks;
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), IM_COL32(255, 255, 255, 25));
        char b[16];  std::snprintf(b, sizeof b, "-%g s", sg_span * (float)(ticks - i) / (float)ticks);
        dl->AddText(ImVec2(x + 3.0f, p0.y + 2.0f), IM_COL32(220, 222, 232, 220), b);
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

void draw_visual_tab(Synth& s) {
    static int src = -1;                                                    // -1 = the final output, 0..15 = a channel (after its equalizer)
    static float win_ms = 15.0f;                                            // the oscilloscope's window
    static int last_src = -2;
    static int view = 0;                                                    // 0 = Overview (spectrum, oscilloscope, waveform), 1 = Spectrogram
    static bool sg_ready = false;
    if (!sg_ready) { sg_clear();  sg_ready = true; }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Source");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220.0f);
    const std::string cur = src < 0 ? "Master (the final output)" : ch_text(s, src);
    if (ImGui::BeginCombo("##vsrc", cur.c_str())) {
        if (ImGui::Selectable("Master (the final output)", src < 0)) src = -1;
        for (int c = 0; c < Synth::NUM_CHANNELS; ++c) {
            ImGui::PushID(c);
            if (ImGui::Selectable(ch_text(s, c).c_str(), src == c)) src = c;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine(0.0f, 20.0f);
    if (TextButton("Overview", view == 0)) view = 0;
    ImGui::SameLine();
    if (TextButton("Spectrogram", view == 1)) view = 1;
    ImGui::SameLine(0.0f, 20.0f);
    if (view == 0) {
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

    static float raw[fx::SPECTRUM_N], db[fx::SPECTRUM_N / 2];
    spectrum_get(raw, src);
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
