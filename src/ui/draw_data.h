// Draws ImGui's draw data with the SDL renderer: the same as ImGui_ImplSDLRenderer2_RenderDrawData, with one change that matters for speed.
//
// The stock function gives SDL_RenderGeometryRaw every vertex that is left in the draw list (VtxBuffer.Size - VtxOffset) for every command,
// although a command uses a small part of them. SDL 2 only looks at the indices, but SDL 3's SDL 2 compatibility layer (sdl2-compat: CachyOS, Arch,
// Fedora ...) converts the colour of every vertex it is given on every call: 244 commands x 6500 vertices = 1.6 million conversions and a malloc per
// command in the Mixer tab, about 8 ms a frame. Here each command gets only the vertex range its indices use.
#pragma once

#include <vector>
#include <cstddef>
#include <SDL.h>
#include "imgui.h"

// Where the time of one frame's draw goes (ASS_DEBUG_BUSY prints it): milliseconds summed over the frames of a second, the ImGui commands and the SDL geometry calls.
struct RenderSplit { double setup = 0, clip = 0, geom = 0, scan = 0;  int cmds = 0, calls = 0, clipped = 0, texbreak = 0; };
inline RenderSplit g_render_split;

// The second change (batching): a command whose vertices all lie inside its clip rectangle does not need the clip at all, so runs of such commands
// that use the same texture are sent to SDL as ONE geometry call, in the same order (the picture is the same). Only a command that really is cut
// by its clip rectangle gets its own clip + call. A Mixer tab is about 380 commands; every SDL call costs about 0.1 ms in SDL 3's Vulkan renderer
// (through sdl2-compat), 1 us in OpenGL: this takes the Mixer from about 60 ms to a few ms a frame there, and spares every other driver a little too.
inline void ui_render_draw_data(ImDrawData* dd, SDL_Renderer* renderer) {
    const double tick = 1000.0 / (double)SDL_GetPerformanceFrequency();
    Uint64 t0 = SDL_GetPerformanceCounter(), t1;
    float rsx = 1.0f, rsy = 1.0f;
    SDL_RenderGetScale(renderer, &rsx, &rsy);                       // a scale set on the renderer is applied by SDL: not twice
    const ImVec2 scale((rsx == 1.0f) ? dd->FramebufferScale.x : 1.0f, (rsy == 1.0f) ? dd->FramebufferScale.y : 1.0f);
    const int fb_w = (int)(dd->DisplaySize.x * scale.x), fb_h = (int)(dd->DisplaySize.y * scale.y);
    if (fb_w == 0 || fb_h == 0) return;

    SDL_Rect old_view, old_clip;
    const bool old_clip_on = SDL_RenderIsClipEnabled(renderer) == SDL_TRUE;
    SDL_RenderGetViewport(renderer, &old_view);
    SDL_RenderGetClipRect(renderer, &old_clip);
    SDL_RenderSetViewport(renderer, nullptr);
    SDL_RenderSetClipRect(renderer, nullptr);
    bool clip_set = false;                                          // a clip rectangle is set on the renderer now

    // The batches wait in the order they will be drawn. A command joins the LAST batch of its texture when it overlaps nothing in the batches after it
    // (then drawing it earlier changes no pixel); otherwise it starts a new batch at the end. So the knob images (one texture) and the text and boxes
    // (another) of a Mixer tab become a few calls instead of one per switch.
    struct Batch { SDL_Texture* tex = nullptr;  std::vector<ImDrawVert> v;  std::vector<ImDrawIdx> i;  float x0 = 0, y0 = 0, x1 = 0, y1 = 0; };
    static std::vector<Batch> bat;
    static std::vector<ImDrawIdx> rebased;
    if (bat.empty()) bat.resize(24);
    int nb = 0;                                                     // batches in use: bat[0 .. nb-1]
    auto geometry = [&](SDL_Texture* tex, const ImDrawVert* base, int nv, const ImDrawIdx* ix, int ni) {
        const char* b = (const char*)base;
        const Uint64 a = SDL_GetPerformanceCounter();
        SDL_RenderGeometryRaw(renderer, tex,
                              (const float*)(const void*)(b + offsetof(ImDrawVert, pos)), (int)sizeof(ImDrawVert),
                              (const SDL_Color*)(const void*)(b + offsetof(ImDrawVert, col)), (int)sizeof(ImDrawVert),
                              (const float*)(const void*)(b + offsetof(ImDrawVert, uv)), (int)sizeof(ImDrawVert),
                              nv, ix, ni, (int)sizeof(ImDrawIdx));
        g_render_split.geom += (double)(SDL_GetPerformanceCounter() - a) * tick;  ++g_render_split.calls;
    };
    auto flush = [&]() {
        if (nb == 0) return;
        if (clip_set) { SDL_RenderSetClipRect(renderer, nullptr);  clip_set = false; }
        for (int k = 0; k < nb; ++k) { geometry(bat[k].tex, bat[k].v.data(), (int)bat[k].v.size(), bat[k].i.data(), (int)bat[k].i.size());  bat[k].v.clear();  bat[k].i.clear(); }
        nb = 0;
    };
    t1 = SDL_GetPerformanceCounter();  g_render_split.setup += (double)(t1 - t0) * tick;

    const ImVec2 off = dd->DisplayPos;
    for (int n = 0; n < dd->CmdListsCount; ++n) {
        const ImDrawList* dl = dd->CmdLists[n];
        const ImDrawVert* vtx = dl->VtxBuffer.Data;
        const ImDrawIdx*  idx = dl->IdxBuffer.Data;
        for (int ci = 0; ci < dl->CmdBuffer.Size; ++ci) {
            const ImDrawCmd* pc = &dl->CmdBuffer[ci];
            if (pc->UserCallback) {
                flush();
                if (pc->UserCallback == ImDrawCallback_ResetRenderState) { SDL_RenderSetViewport(renderer, nullptr);  SDL_RenderSetClipRect(renderer, nullptr);  clip_set = false; }
                else pc->UserCallback(dl, pc);
                continue;
            }
            ImVec2 cmin((pc->ClipRect.x - off.x) * scale.x, (pc->ClipRect.y - off.y) * scale.y);
            ImVec2 cmax((pc->ClipRect.z - off.x) * scale.x, (pc->ClipRect.w - off.y) * scale.y);
            if (cmin.x < 0.0f) cmin.x = 0.0f;
            if (cmin.y < 0.0f) cmin.y = 0.0f;
            if (cmax.x > (float)fb_w) cmax.x = (float)fb_w;
            if (cmax.y > (float)fb_h) cmax.y = (float)fb_h;
            if (cmax.x <= cmin.x || cmax.y <= cmin.y || pc->ElemCount == 0) continue;
            ++g_render_split.cmds;

            const Uint64 ts = SDL_GetPerformanceCounter();
            const ImDrawIdx* ix = idx + pc->IdxOffset;
            ImDrawIdx lo = ix[0], hi = ix[0];
            for (unsigned i = 1; i < pc->ElemCount; ++i) { const ImDrawIdx v = ix[i]; if (v < lo) lo = v; else if (v > hi) hi = v; }
            const ImDrawVert* base = vtx + pc->VtxOffset + lo;
            const int nv = (int)(hi - lo) + 1;
            float x0 = base[0].pos.x, y0 = base[0].pos.y, x1 = x0, y1 = y0;            // where the command's vertices are (are they all inside the clip?)
            for (int v = 1; v < nv; ++v) {
                const float x = base[v].pos.x, y = base[v].pos.y;
                if (x < x0) x0 = x; else if (x > x1) x1 = x;
                if (y < y0) y0 = y; else if (y > y1) y1 = y;
            }
            const bool inside = x0 * scale.x >= cmin.x && y0 * scale.y >= cmin.y && x1 * scale.x <= cmax.x && y1 * scale.y <= cmax.y;
            g_render_split.scan += (double)(SDL_GetPerformanceCounter() - ts) * tick;
            SDL_Texture* tex = (SDL_Texture*)pc->GetTexID();

            if (inside) {                                                              // no clip needed: join a batch of the same texture, or start one
                int k = -1;
                for (int j = nb - 1; j >= 0; --j) {
                    if (bat[j].tex == tex && bat[j].v.size() + (size_t)nv <= 60000) { k = j;  break; }
                    if (x0 < bat[j].x1 && x1 > bat[j].x0 && y0 < bat[j].y1 && y1 > bat[j].y0) break;     // overlaps this batch: it must stay after it
                }
                if (k < 0) {
                    if (nb == (int)bat.size()) { ++g_render_split.texbreak;  flush(); }
                    k = nb++;
                    bat[k].tex = tex;  bat[k].x0 = x0;  bat[k].y0 = y0;  bat[k].x1 = x1;  bat[k].y1 = y1;
                } else {
                    if (x0 < bat[k].x0) bat[k].x0 = x0;  if (y0 < bat[k].y0) bat[k].y0 = y0;
                    if (x1 > bat[k].x1) bat[k].x1 = x1;  if (y1 > bat[k].y1) bat[k].y1 = y1;
                }
                Batch& bt = bat[k];
                const ImDrawIdx add = (ImDrawIdx)bt.v.size();
                bt.v.insert(bt.v.end(), base, base + nv);
                const size_t at = bt.i.size();
                bt.i.resize(at + pc->ElemCount);
                for (unsigned i = 0; i < pc->ElemCount; ++i) bt.i[at + i] = (ImDrawIdx)(ix[i] - lo + add);
            } else {                                                                   // cut by its clip rectangle: draw it alone, with the clip
                ++g_render_split.clipped;  flush();
                const SDL_Rect r = { (int)cmin.x, (int)cmin.y, (int)(cmax.x - cmin.x), (int)(cmax.y - cmin.y) };
                const Uint64 tc = SDL_GetPerformanceCounter();
                SDL_RenderSetClipRect(renderer, &r);  clip_set = true;
                g_render_split.clip += (double)(SDL_GetPerformanceCounter() - tc) * tick;
                if (lo > 0) {
                    if (rebased.size() < pc->ElemCount) rebased.resize(pc->ElemCount);
                    for (unsigned i = 0; i < pc->ElemCount; ++i) rebased[i] = (ImDrawIdx)(ix[i] - lo);
                    ix = rebased.data();
                }
                geometry(tex, base, nv, ix, (int)pc->ElemCount);
            }
        }
    }
    flush();
    SDL_RenderSetViewport(renderer, &old_view);
    SDL_RenderSetClipRect(renderer, old_clip_on ? &old_clip : nullptr);
}
