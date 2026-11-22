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

// Where the time of one frame's draw goes (ASS_DEBUG_BUSY prints it): milliseconds summed over the frames of a second, and the number of SDL calls.
struct RenderSplit { double setup = 0, clip = 0, geom = 0, scan = 0;  int cmds = 0; };
inline RenderSplit g_render_split;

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

    t1 = SDL_GetPerformanceCounter();  g_render_split.setup += (double)(t1 - t0) * tick;
    static std::vector<ImDrawIdx> rebased;                          // the indices of one command, counted from its first vertex
    const ImVec2 off = dd->DisplayPos;
    for (int n = 0; n < dd->CmdListsCount; ++n) {
        const ImDrawList* dl = dd->CmdLists[n];
        const ImDrawVert* vtx = dl->VtxBuffer.Data;
        const ImDrawIdx*  idx = dl->IdxBuffer.Data;
        for (int ci = 0; ci < dl->CmdBuffer.Size; ++ci) {
            const ImDrawCmd* pc = &dl->CmdBuffer[ci];
            if (pc->UserCallback) {
                if (pc->UserCallback == ImDrawCallback_ResetRenderState) { SDL_RenderSetViewport(renderer, nullptr);  SDL_RenderSetClipRect(renderer, nullptr); }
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
            const SDL_Rect r = { (int)cmin.x, (int)cmin.y, (int)(cmax.x - cmin.x), (int)(cmax.y - cmin.y) };
            t0 = SDL_GetPerformanceCounter();
            SDL_RenderSetClipRect(renderer, &r);
            t1 = SDL_GetPerformanceCounter();  g_render_split.clip += (double)(t1 - t0) * tick;

            const ImDrawIdx* ix = idx + pc->IdxOffset;
            ImDrawIdx lo = ix[0], hi = ix[0];
            for (unsigned i = 1; i < pc->ElemCount; ++i) { const ImDrawIdx v = ix[i]; if (v < lo) lo = v; else if (v > hi) hi = v; }
            if (lo > 0) {                                           // the vertices start at lo: count the indices from there
                if (rebased.size() < pc->ElemCount) rebased.resize(pc->ElemCount);
                for (unsigned i = 0; i < pc->ElemCount; ++i) rebased[i] = (ImDrawIdx)(ix[i] - lo);
                ix = rebased.data();
            }
            const char* base = (const char*)(vtx + pc->VtxOffset + lo);
            t0 = SDL_GetPerformanceCounter();  g_render_split.scan += (double)(t0 - t1) * tick;
            SDL_RenderGeometryRaw(renderer, (SDL_Texture*)pc->GetTexID(),
                                  (const float*)(const void*)(base + offsetof(ImDrawVert, pos)), (int)sizeof(ImDrawVert),
                                  (const SDL_Color*)(const void*)(base + offsetof(ImDrawVert, col)), (int)sizeof(ImDrawVert),
                                  (const float*)(const void*)(base + offsetof(ImDrawVert, uv)), (int)sizeof(ImDrawVert),
                                  (int)(hi - lo) + 1, ix, (int)pc->ElemCount, (int)sizeof(ImDrawIdx));
            t1 = SDL_GetPerformanceCounter();  g_render_split.geom += (double)(t1 - t0) * tick;  ++g_render_split.cmds;
        }
    }
    SDL_RenderSetViewport(renderer, &old_view);
    SDL_RenderSetClipRect(renderer, old_clip_on ? &old_clip : nullptr);
}
