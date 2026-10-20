// A one-line hint for whatever the mouse is over. Widgets call ui_hint("...") while they are hovered; the footer shows
// the text in place of the status line, and the status line comes back when the mouse leaves. Header-only.
#pragma once

inline const char*& ui_hint_slot() { static const char* h = nullptr; return h; }
inline void ui_hint(const char* text) { ui_hint_slot() = text; }     // the text must outlive the frame (use string literals)
