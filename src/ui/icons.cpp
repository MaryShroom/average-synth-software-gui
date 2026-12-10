#include "icons.h"
#include "prefs.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include <SDL.h>

#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvg.h"
#include "nanosvgrast.h"

ImTextureID g_icon_tex = 0;
ImTextureID g_knob_tex = 0;
IconAtlas   g_icons;

namespace {

struct Name { Icon ic; const char* file; };
const Name NAMES[] = {
    { IC_CLEAR_LOOP, "clear_loop" }, { IC_COPY, "copy" }, { IC_CURSOR, "cursor" }, { IC_CUT, "cut" }, { IC_DELETE, "delete" },
    { IC_DRUM_GRID, "drum_grid" }, { IC_LOOP, "loop" }, { IC_MARK_END, "mark_loop_end" }, { IC_MARK_START, "mark_loop_start" },
    { IC_METRONOME, "metronome" },
    { IC_MUTE, "master_mute" }, { IC_MUTE, "mute" }, { IC_UNMUTE, "master_unmute" }, { IC_UNMUTE, "unmute" },
    { IC_OCT_DOWN, "octave_down" }, { IC_OCT_UP, "octave_up" },
    { IC_PIANO, "piano" }, { IC_PIANO, "paino" },                    // (the file was first saved as paino.svg)
    { IC_PANIC, "panic" }, { IC_PASTE, "paste" }, { IC_PENCIL, "pencil" }, { IC_PLAY, "play" }, { IC_PAUSE, "pause" }, { IC_REC, "rec" },
    { IC_REC_STOP, "rec_stop" }, { IC_REDO, "redo" }, { IC_STOP, "stop" }, { IC_UNDO, "undo" },
    { IC_CH_MUTE, "channel_mute" }, { IC_CH_SOLO, "channel_solo" }, { IC_CONTROL, "control" }, { IC_DESELECT, "deselect" },
    { IC_SELECT_ALL, "select_all" }, { IC_DRUM, "drum" }, { IC_GHOST, "ghost_note" }, { IC_QUANTIZE, "quantize" }, { IC_REPEAT, "repeat" },
    { IC_LOOP_IT, "loop_it" },
    { IC_FOLLOW_OFF, "follow_off" }, { IC_FOLLOW_PAGE, "follow_page" }, { IC_FOLLOW_PAUSE, "follow_pause" }, { IC_FOLLOW_SMOOTH, "follow_smooth" },
    { IC_HIDE_SETTINGS, "hide_channel_settings" }, { IC_SHOW_SETTINGS, "show_channel_settings" },
    { IC_TIME_SIG, "time_signature" }, 
    { IC_PROJECT_FILE, "project_file" }, { IC_PROJECT_FILE, "asproj_file" }, { IC_MID_FILE, "mid_file" }, { IC_NEXT, "next" }, { IC_PREV, "prev" }, { IC_SUSTAIN, "sustain" }, { IC_MONO, "mono" }, { IC_PORTA, "porta" }, { IC_LEGATO, "legato" }, { IC_CLEAR, "clear" }, { IC_WAV_FILE, "wav_file" },
    { IC_BANK_A, "bank_a" }, { IC_BANK_B, "bank_b" }, { IC_BANK_C, "bank_c" }, { IC_CLOSE, "close" }, { IC_DOWN, "down" }, { IC_UP, "up" }, { IC_HELP, "help" },
    { IC_LINE, "line" }, { IC_MAXIMIZE, "maximize" }, { IC_MINIMIZE, "minimize" }, { IC_RESTORE, "restore" }, { IC_RAMP, "ramp" }, { IC_RANDOM, "random" },
    { IC_RESET_PADS, "reset_pads" }, { IC_SAW, "saw" }, { IC_SINE, "sine" }, { IC_SQUARE, "square" }, { IC_TRIANGLE, "triangle" },
    { IC_HEIGHT, "height" }, { IC_ZOOM, "zoom" }, { IC_SNAP, "snap" }, { IC_SNAP, "grid_snap" }, { IC_RESOLUTION, "resolution" },
    { IC_ADD, "add" }, { IC_REMOVE, "remove" }, { IC_TEMPO_POINTS, "tempo_points" }, { IC_NUMPAD, "numpad" }, { IC_KEYBOARD, "keyboard" }, { IC_VELOCITY, "velocity" }, { IC_ARM1, "r1" }, { IC_ARM2, "r2" }, { IC_CHECK, "checkmark" },
    { IC_TAB_CHANNELS, "tab_channels" }, { IC_TAB_MIXER, "tab_mixer" }, { IC_TAB_EFFECTS, "tab_effects" }, { IC_TAB_EQ, "tab_eq" }, { IC_TAB_RACK, "tab_rack" }, { IC_TAB_PIANOROLL, "tab_pianoroll" },
    { IC_TAB_CONTROL, "tab_control" }, { IC_TAB_AUDIO, "tab_audio" }, { IC_TAB_SAMPLER, "tab_sampler" }, { IC_TAB_NOTES, "tab_notes" }, { IC_TAB_PADS, "tab_pads" },
    { IC_TAB_PROJECT, "tab_project" }, { IC_TAB_SETTINGS, "tab_settings" }, { IC_TAB_VISUAL, "tab_visual" },
};

SDL_Texture* g_tex = nullptr;
SDL_Texture* g_knob = nullptr;
int g_knob_px = 0;

}  // namespace

bool icons_rasterize(float scale, IconAtlas& out) {
    out = IconAtlas();
    const int cell = std::max(8, (int)std::lround((float)ICON_LOGICAL_PX * scale));
    const int stride = cell + 2;
    out.cell = cell;
    out.cols = 8;
    const int rows = (IC_COUNT + out.cols - 1) / out.cols;
    out.w = out.cols * stride;
    out.h = rows * stride;
    out.rgba.assign((size_t)out.w * out.h * 4, 0);

    NSVGrasterizer* rast = nsvgCreateRasterizer();
    if (!rast) return false;
    std::vector<unsigned char> px((size_t)cell * cell * 4);
    bool any = false;
    for (const Name& nm : NAMES) {
        if (out.ok[nm.ic]) continue;                                 // the first file that exists wins
        const char* src = nullptr;
        for (const IconSource* s = ICON_SOURCES; s->name; ++s) if (std::strcmp(s->name, nm.file) == 0) { src = s->svg; break; }
        if (!src) continue;
        std::string text(src);                                       // nanosvg edits the text it parses
        NSVGimage* im = nsvgParse(&text[0], "px", 96.0f);
        if (!im) continue;
        if (im->shapes && im->width > 0.0f && im->height > 0.0f) {
            const float sc = (float)cell / std::max(im->width, im->height);       // fit the icon's own canvas into the cell
            const float tx = ((float)cell - im->width * sc) * 0.5f, ty = ((float)cell - im->height * sc) * 0.5f;
            std::fill(px.begin(), px.end(), 0);
            nsvgRasterize(rast, im, tx, ty, sc, px.data(), cell, cell, cell * 4);
            const int ox = (int)(nm.ic % out.cols) * stride + 1, oy = (int)(nm.ic / out.cols) * stride + 1;
            bool drew = false;
            for (int y = 0; y < cell; ++y)
                for (int x = 0; x < cell; ++x) {
                    const unsigned char a = px[((size_t)y * cell + x) * 4 + 3];
                    unsigned char* d = &out.rgba[((size_t)(oy + y) * out.w + ox + x) * 4];
                    d[0] = d[1] = d[2] = 255;                        // white: the UI tints it
                    d[3] = a;
                    drew = drew || a > 8;
                }
            out.ok[nm.ic] = drew;
            any = any || drew;
        }
        nsvgDelete(im);
    }
    nsvgDeleteRasterizer(rast);
    {                                                                // say which icons the program could not use (their buttons show text), once
        static bool said = false;
        if (!said) {
            said = true;
            int n_src = 0;  for (const IconSource* s = ICON_SOURCES; s->name; ++s) ++n_src;
            std::string miss;
            for (const Name& nm : NAMES) if (!out.ok[nm.ic] && miss.find(std::string(nm.file) + " ") == std::string::npos) miss += std::string(nm.file) + " ";
            if (!miss.empty()) std::fprintf(stderr, "icons: %d svg files compiled in; no usable icon for: %s\n", n_src, miss.c_str());
        }
    }
    return any;
}

bool icon_available(Icon ic) { return g_icon_tex != 0 && ic >= 0 && ic < IC_COUNT && g_icons.ok[ic]; }

void icon_uv(Icon ic, ImVec2& uv0, ImVec2& uv1) {
    const int stride = g_icons.cell + 2;
    const float x = (float)(ic % g_icons.cols * stride + 1), y = (float)(ic / g_icons.cols * stride + 1);
    uv0 = ImVec2(x / (float)g_icons.w, y / (float)g_icons.h);
    uv1 = ImVec2((x + (float)g_icons.cell) / (float)g_icons.w, (y + (float)g_icons.cell) / (float)g_icons.h);
}

bool icons_upload(SDL_Renderer* r, float scale) {
    icons_shutdown();
    icons_knob_upload(r, scale, g_prefs.knob_scale);                 // (independent of the atlas: no knob.svg, or no other icon, leaves the other alone)
    if (!icons_rasterize(scale, g_icons)) return false;
    g_tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, g_icons.w, g_icons.h);   // bytes R, G, B, A in memory
    if (!g_tex) return false;
    SDL_UpdateTexture(g_tex, nullptr, g_icons.rgba.data(), g_icons.w * 4);
    SDL_SetTextureBlendMode(g_tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(g_tex, SDL_ScaleModeLinear);
    g_icon_tex = (ImTextureID)(intptr_t)g_tex;
    return true;
}

bool icons_knob_upload(SDL_Renderer* r, float ui_scale, int knob_scale_percent) {
    const int px = std::clamp((int)std::lround(2.2f * 36.0f * (float)knob_scale_percent / 100.0f * ui_scale), 64, 512);
    if (g_knob && px == g_knob_px) return true;
    if (g_knob) { SDL_DestroyTexture(g_knob);  g_knob = nullptr; }
    g_knob_tex = 0;  g_knob_px = 0;
    const char* src = nullptr;
    for (const IconSource* s = ICON_SOURCES; s->name; ++s) if (std::strcmp(s->name, "knob") == 0) { src = s->svg; break; }
    if (!src || !r) return false;
    std::string text(src);
    NSVGimage* im = nsvgParse(&text[0], "px", 96.0f);
    if (!im) return false;
    bool drew = false;
    std::vector<unsigned char> px_rgba((size_t)px * px * 4, 0);
    if (im->shapes && im->width > 0.0f && im->height > 0.0f) {
        NSVGrasterizer* rast = nsvgCreateRasterizer();
        if (rast) {
            const float sc = (float)px / std::max(im->width, im->height);
            nsvgRasterize(rast, im, ((float)px - im->width * sc) * 0.5f, ((float)px - im->height * sc) * 0.5f, sc, px_rgba.data(), px, px, px * 4);
            nsvgDeleteRasterizer(rast);
            for (size_t i = 0; i < (size_t)px * px; ++i) {
                unsigned char* d = &px_rgba[i * 4];
                drew = drew || d[3] > 8;
                d[0] = d[1] = d[2] = 255;                           // white: the theme tints it
            }
        }
    }
    nsvgDelete(im);
    if (!drew) return false;
    g_knob = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, px, px);
    if (!g_knob) return false;
    SDL_UpdateTexture(g_knob, nullptr, px_rgba.data(), px * 4);
    SDL_SetTextureBlendMode(g_knob, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(g_knob, SDL_ScaleModeLinear);
    g_knob_tex = (ImTextureID)(intptr_t)g_knob;
    g_knob_px = px;
    return true;
}

void icons_shutdown() {
    if (g_knob) { SDL_DestroyTexture(g_knob);  g_knob = nullptr; }
    g_knob_tex = 0;  g_knob_px = 0;
    g_icon_tex = 0;
    if (g_tex) { SDL_DestroyTexture(g_tex);  g_tex = nullptr; }
}

bool icons_app_rgba(int px, std::vector<unsigned char>& rgba) {
    const char* src = nullptr;
    for (const IconSource* s = ICON_SOURCES; s->name; ++s) if (std::strcmp(s->name, "app") == 0) { src = s->svg; break; }
    if (!src || px < 8) return false;
    std::string text(src);
    NSVGimage* im = nsvgParse(&text[0], "px", 96.0f);
    if (!im) return false;
    bool ok = false;
    if (im->shapes && im->width > 0.0f && im->height > 0.0f) {
        NSVGrasterizer* rast = nsvgCreateRasterizer();
        if (rast) {
            const float sc = (float)px / std::max(im->width, im->height);
            rgba.assign((size_t)px * px * 4, 0);
            nsvgRasterize(rast, im, ((float)px - im->width * sc) * 0.5f, ((float)px - im->height * sc) * 0.5f, sc, rgba.data(), px, px, px * 4);
            ok = true;
            nsvgDeleteRasterizer(rast);
        }
    }
    nsvgDelete(im);
    return ok;
}

bool icons_set_window_icon(SDL_Window* w) {
    std::vector<unsigned char> px;
    const int N = 128;                                               // the window manager scales it down as it needs
    if (!w || !icons_app_rgba(N, px)) return false;
    SDL_Surface* sf = SDL_CreateRGBSurfaceWithFormatFrom(px.data(), N, N, 32, N * 4, SDL_PIXELFORMAT_ABGR8888);   // bytes R, G, B, A
    if (!sf) return false;
    SDL_SetWindowIcon(w, sf);                                        // SDL copies the pixels
    SDL_FreeSurface(sf);
    return true;
}
