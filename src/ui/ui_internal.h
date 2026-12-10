// Shared pieces of the user interface, split over the ui_*.cpp files (generated from the old single ui.cpp; the code is unchanged).
#pragma once
#include "ui.h"
#include "theme.h"
#include "midi_in.h"

#include "audio.h"
#include "piano.h"
#include "synth.h"
#include "imgui.h"
#include "imfilebrowser.h"
#include "project.h"
#include "export_audio.h"
#include "lossy.h"
#include "notenames.h"
#include "prefs.h"
#include "uifont.h"
#include "version.h"
#include "knob.h"
#include "toggle.h"
#include "xypad.h"
#include "bendmod.h"
#include "eqpreset.h"
#include "samplefolder.h"
#include "package.h"
#include "padpreset.h"
#include "help.h"
#include "about.h"
#include "ctl_edit.h"
#include "hint.h"
#include "icons.h"
#include "frame.h"
#include "input.h"
#include <SDL.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cassert>
#include <cstdint>
#include <iterator>
#include <string>
#include <cmath>
#include <vector>


constexpr float BAR_W = 6.0f, BAR_GAP = 2.0f;
constexpr float BARS_W = 2 * BAR_W + BAR_GAP;

// Two vertical bars (left, right), top-left corner at p, h tall. Draws only, doesn't move the cursor.
inline bool g_peak_holds_busy = false;                                  // set while any peak line is above the floor (checked once per frame)
inline bool g_sample_copy_busy = false;                                 // a sample is being copied: frames are needed for the progress bar

// ---- playhead follow (Channels previews, piano roll, Control tab) ----
// Page: when the playhead reaches the right edge, the view jumps so it sits at follow_pos % again.
// Smooth: the view scrolls continuously once the playhead is past follow_pos %. Off: the view stays where it is.
// Both start the view over when the playhead is left of it (a restart or a new start position).
// start = first tick shown, width = ticks shown, returns the new first tick.
// Scrolling by hand while the song plays pauses following (until Play / Stop, a click on the ruler or on the Follow button).
inline bool  g_follow_paused = false;
inline float g_follow_expect = -1.0f;          // the scroll position the program set last frame in the roll / Control tab (< 0: none)

// A toolbar that wraps: an item that would not fit on the line starts a new one. Make one where the toolbar starts (the cursor at a line start),
// call next(w) just before each item that would otherwise follow SameLine() (w = the item's width) and sep(w) for a "|" separator with the item
// after it (the "|" is dropped at a line end). Pass `prev` (the right edge of the item before) when a popup or a combo list was submitted in between.
struct TbWrap {
    float right;
    TbWrap() : right(ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x) {}
    bool fits(float w, float prev = -1.0f) const {
        if (prev < 0.0f) prev = ImGui::GetItemRectMax().x;
        return prev + ImGui::GetStyle().ItemSpacing.x + w <= right + 0.5f;
    }
    void next(float w, float prev = -1.0f) const { if (fits(w, prev)) ImGui::SameLine(); }
    void sep(float w, float prev = -1.0f) const {
        if (fits(ImGui::CalcTextSize("|").x + ImGui::GetStyle().ItemSpacing.x + w, prev)) { ImGui::SameLine();  bar();  ImGui::SameLine(); }
    }
    // the "|" between groups: a thin line centred on the row's buttons (a text "|" sits on the text baseline, high above the icons' middle)
    static void bar() {
        const float h = ImGui::GetFrameHeight(), w = ImGui::CalcTextSize("|").x;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(w, h));
        const float x = std::floor(p.x + w * 0.5f) + 0.5f, m = h * 0.22f;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(x, p.y + m), ImVec2(x, p.y + h - m), ImGui::GetColorU32(ImGuiCol_TextDisabled), 1.0f);
    }
    static float btn(const char* l) { return ImGui::CalcTextSize(l, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f; }
    static float chk(const char* l) { return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(l, nullptr, true).x; }
    static float txt(const char* l) { return ImGui::CalcTextSize(l).x; }
};

// ---------------------------------------------------------------- view bar
// An overview strip of the whole song with a box for the part that is on screen (the same bar under the channel previews, the Piano Roll and the
// Control tab). The box is as wide as the view is: a wider window or a lower zoom gives a wider box. Drag the box to scroll, click elsewhere on the
// strip to centre the box there, drag an edge of the box to zoom. The red line is the playhead (grey when stopped), the yellow band the loop.
struct ViewBarInfo {
    int64_t total = 0;                 // length of the strip in ticks (the song, or the scrolling canvas)
    int64_t start = 0, visible = 0;    // the first tick on screen and how many ticks are on screen
    int64_t vmin = 1, vmax = 1;        // the fewest and the most ticks the view may show (zoom limits)
    int64_t cur = -1;                  // playhead tick (< 0: none)
    int64_t loop_s = 0, loop_e = 0;    // the loop (loop_e <= loop_s: none)
    int64_t lead = -1;                 // ticks from the left edge of the box where Follow keeps the playhead (< 0: no marker)
    bool    enabled = true;
};

// ---- the ruler shared by the Channels tab, the Piano Roll and the Control tab (defined further down) ----
constexpr float ROLL_RULER_H = 38.0f;     // bar ruler (stays fixed on top): bar numbers and tempo, a row of markers, the loop strip
inline int64_t g_ts_edit_bar = -1;      // a double-click on a ruler asks the time-signature menu to open at this bar (0-based; -1 = no request)
constexpr int   DRUM_LO = 35, DRUM_HI = 81;   // General MIDI drum map: Kick 2 .. Triangle Open

inline float g_roll_scroll_x = 0.0f;       // horizontal scroll shared by the piano roll and the Control tab (each applies it when it appears)

inline float g_roll_view_w = 0.0f;         // width in pixels of the time area on screen in the roll / Control tab (last frame)
inline float g_view_req_x  = -1.0f;        // the view bar asks the roll / Control tab to scroll here (pixels), applied when their child starts

// ---------------------------------------------------------------- velocity lane (under the piano roll)

constexpr float VEL_LANE_H = 142.0f;       // height of the strip under the roll (nine lane names), border included

// The strip under the roll shows one lane at a time: the velocity of the notes, or a controller lane of the channel (the Control tab's data).
// Its names sit in a column on the left (strip_labels, drawn by whichever lane is on show); a click picks the lane.
constexpr int STRIP_VEL  = -1;             // g_strip_lane: the velocity of the notes (otherwise a CtlType: CTL_BEND ...)
constexpr int STRIP_AUDIO = -2;           // g_strip_lane: the waveforms of the audio takes (Rec 1 / Rec 2)
constexpr int STRIP_MORE = -3;            // a row of the name column (not a lane): opens a list of the other controller lanes (Legato, the custom lanes ...)
constexpr int STRIP_ROWS = CTL_STRIP_N + 4;  // Velocity, the controller lanes, Tempo (lane index CTL_COUNT, as in the Control tab), More, then Audio
inline int  g_strip_lane  = STRIP_VEL;
// the lane of a row of the strip's name column: Velocity, the first CTL_STRIP_N controller lanes, Tempo (index CTL_COUNT), More (STRIP_MORE), Audio
inline int strip_row_lane(int r) { return r == 0 ? STRIP_VEL : r == STRIP_ROWS - 1 ? STRIP_AUDIO : r - 1 < CTL_STRIP_N ? r - 1 : r == CTL_STRIP_N + 1 ? CTL_COUNT : STRIP_MORE; }
inline bool g_strip_hover = false;         // the mouse is over a controller lane of the strip (last frame): Ctrl+Z then undoes controller edits
inline bool g_strip_drag  = false;         // a controller lane of the strip is being drawn on (last frame)

// A thin send bar: a label ("Rev 35") on a bar that fills with the amount (0..1). Drag or click = set, wheel = 5 % (Shift 1 %), double-click = 0.
// p = top-left, w x h = the bar. Returns true when *v changed. It does not move the layout cursor beyond the bar.
// The Effects tab's equalizer edits the master (-1) or one channel's own equalizer (0..15). The EQ bar on a Mixer strip picks the channel and asks for the tab.
inline int  g_eq_target = -1;
inline bool g_goto_effects = false;
inline bool g_goto_eq = false;                // open the Equalizer tab (an EQ button on a mixer strip or an aux panel)
inline ImGui::FileBrowser fb_eq_import(ImGuiFileBrowserFlags_CloseOnEsc);                         // an equalizer preset file to import
inline ImGui::FileBrowser fb_eq_export(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir | ImGuiFileBrowserFlags_CloseOnEsc);
inline ImGui::FileBrowser fb_preset_import(ImGuiFileBrowserFlags_CloseOnEsc);                     // a channel or mixer preset file to import (the kind is detected)
inline ImGui::FileBrowser fb_preset_export(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir | ImGuiFileBrowserFlags_CloseOnEsc);
inline fs::path g_preset_export_src;                                                               // the preset file the export copies
inline ImGui::FileBrowser fb_theme_import(ImGuiFileBrowserFlags_CloseOnEsc);                      // a .theme file to import (Settings > Theme)
inline ImGui::FileBrowser fb_theme_export(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir | ImGuiFileBrowserFlags_CloseOnEsc);
inline bool g_theme_list_dirty = false;                                                            // the saved theme list changed (an import): Settings reads it again
inline fs::path g_eq_io_dir;                                                                       // where those two open (where the last one was)
inline ImGui::FileBrowser fb_pads_save(ImGuiFileBrowserFlags_EnterNewFilename | ImGuiFileBrowserFlags_CreateNewDir | ImGuiFileBrowserFlags_CloseOnEsc);   // Presets: Save as file
inline ImGui::FileBrowser fb_pads_open(ImGuiFileBrowserFlags_CloseOnEsc);                                                                         // Presets: Open file
inline fs::path    g_pads_io_dir;                         // where the preset file browsers open
inline std::string g_preset_current;                      // the preset loaded or saved last (marked in the Presets list)
inline std::string g_pads_export_name;                    // the preset the file browser saves ("" = the pads as they are now)
inline ImGui::FileBrowser fb_sample(ImGuiFileBrowserFlags_CloseOnEsc);       // the sample for a pad
inline int      g_sample_bank = 0, g_sample_idx = 0;                          // the pad it is for
inline ImGui::FileBrowser fb_addtake(ImGuiFileBrowserFlags_CloseOnEsc);     // Audio tab: a sound file to put in as a take
inline int g_addtake_ch = 0;                                                 // ... of this Rec channel
inline ImGui::FileBrowser fb_relink(ImGuiFileBrowserFlags_CloseOnEsc);     // Audio tab: the file for a take that has none
inline ImGui::FileBrowser fb_sfdir(ImGuiFileBrowserFlags_SelectDirectory | ImGuiFileBrowserFlags_CloseOnEsc);   // Settings > SoundFonts: a folder to add
inline int g_relink_ch = -1, g_relink_idx = -1;                                // ... and which take it is for
inline fs::path g_sample_dir;                                                 // where the browser opens (where the last sample came from)
inline std::string g_drop_path;                                               // a file dropped on the window, waiting for the Pads tab
inline int      g_drop_x = 0, g_drop_y = 0;
inline int      g_pads_frame = -1;                                            // the frame the Pads tab was drawn in

// The samples folder: a file for a pad is copied into ~/AverageSynthSoftware/samples/ first (a background copy, with a progress box when it
// takes more than a moment), and the pad uses the copy. A file that already is in the folder, or the setting being off, uses the file as it is.
inline smpdir::Copier g_copy;

// Collect samples (Pads tab): every sample pad whose file is outside the samples folder gets a copy there and uses it. One file at a time through
// g_copy; a file that already has an identical copy in the folder is reused, and so is the copy of an earlier pad with the same file.
struct CollectJob {
    bool on = false, open_popup = false;
    std::vector<std::pair<int, int>> todo;          // (bank, pad) still to do
    int total = 0, copied = 0, reused = 0, missing = 0, failed = 0;
    bool cancelled = false;
};
inline CollectJob g_col;

// ---- functions used by more than one file ----
float meter_pos(float peak);
void draw_level_bars(ImVec2 p, float l, float r, float h);
void item_text(const char* txt, float pad_l = 10.0f);
std::string ch_text(const Synth& s, int c);
std::string ch_item(const Synth& s, int c, const std::string& rest);
std::string inst_label(const Synth& s, int c, bool strip_number = false);        // what channel c plays: the soundfont instrument, or "Sampler: <sound>" when it plays its own sounds
std::string fit_text(const std::string& t, float max_w);                          // t, or its start + "..." when it is wider than max_w
void channel_rename_popup(Synth& s, int c, bool open);
void follow_user_scrolled();
int64_t follow_lead_ticks(float lane_w, float key_w, float tick_px);
int64_t follow_view_start(int64_t start, int64_t width, int64_t cur_tick, int64_t lead);
float playhead_x(float x_tick0, float x_l, float tick_px, int64_t cur_tick, float scroll_x, float visible_w, float key_w);
float view_lane_w(float key_w);
void follow_scroll(float tick_px, float key_w, int64_t cur_tick);
float follow_btn_w();
void follow_button(const char* id, bool page_only = false);
float icon_btn_w(Icon ic, const char* fallback);;
// The coloured text-button fallback (icons off): button and hover colour from one theme colour. Pops 2.
inline void push_btn(ImU32 base) {
    const ImVec4 v = ImGui::ColorConvertU32ToFloat4(base);
    auto k = [&](float f) { return ImVec4(std::min(1.0f, v.x * f), std::min(1.0f, v.y * f), std::min(1.0f, v.z * f), 1.0f); };
    ImGui::PushStyleColor(ImGuiCol_Button, k(0.8f));  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, k(0.95f));
}
bool  IconButton(const char* id, Icon ic, const char* fallback, bool active = false, ImU32 active_col = 0);   // 0 = the theme's "icon button, on" colour
bool IconSized(const char* id, Icon ic, ImVec2 sz, bool active, ImU32 active_col);
// A small arrow from icons/down.svg, up.svg or next.svg (rounded chevron), centred on c, `size` px wide. Without the icon files: a plain triangle.
enum ArrowDir { ARROW_DOWN, ARROW_UP, ARROW_RIGHT };
void draw_arrow(ImDrawList* dl, ArrowDir dir, ImVec2 c, float size, ImU32 col);
// ImGui::Checkbox with the tick drawn from icons/checkmark.svg (colour: the theme's check colour). Plain ImGui tick if the icon file is missing.
bool CheckBox(const char* label, bool* v);
bool IconLabelButton(Icon ic, const char* label);
bool TextButton(const char* label, bool active);
float label_icon_w(Icon ic, const char* text);
void LabelIcon(Icon ic, const char* text, const char* tip);
void WrappedTooltip(const char* fmt, ...) IM_FMTARGS(1);;
float pill_h();
extern float g_icon_btn_scale;                          // 1 = normal; the transport row lowers it to fit a small window (IconButton and IconLabelButton shrink)
bool PillButton(const char* id, Icon ic, const char* fallback, ImVec4 colour, int side);
bool view_bar(const char* id, const ViewBarInfo& v, int64_t& out_start, int64_t& out_vis);
void ruler_hover_tip(int64_t tick, int step);
void instrument_popup(Synth& s, int c);
inline bool g_goto_visual = false;     // the Visual tab was just unlocked: select it
void draw_visual_tab(Synth& s);
const unsigned char* visual_spectrogram_rgba(int& w, int& h);   // the spectrogram picture (for a test harness without a renderer)
void solos_off_button(Synth& s);
void mutes_off_button(Synth& s);
int  ruler_step(int tab_step);         // the step a click on a ruler snaps to: the tab's snap step, or 1 (exact) when Ruler snap is off
int  roll_snap_step();                 // the Piano Roll's snap step (the Snap box), 1 when it is Off
void draw_channel_list(Synth& s);
void fmt_time(char* buf, size_t n, int64_t ticks);;
void fmt_pos(char* buf, size_t n, int64_t ticks);;
void draw_notes_tab(Synth& s);
float roll_key_w();
const char* drum_name(int n);
int64_t snap_floor(int64_t v, int step);
int64_t snap_round(int64_t v, int step);
void draw_beat_lines(ImDrawList* dl, int64_t t_first, int64_t t_last, float tick_px, float x_tick0, float y0, float y1);
void draw_bar_numbers(ImDrawList* dl, int64_t t_first, int64_t t_last, float tick_px, float x_tick0, float y_top, float x_min = -1e30f);   // x_min: skip what starts left of it (for a ruler in a scrolled table, where the clip rectangle is not honoured)
float tempo_label_dx(int64_t tick);;
void draw_grid_lines(ImDrawList* dl, int64_t t_first, int64_t t_last, int grid, float tick_px, float x_tick0, float y0, float y1);
void sort_track(Track& t);
void quantize_track(Track& t, int step);
int64_t canvas_ticks(const Track& t, bool running, int64_t cur_tick, float tick_px);
void roll_view_bar(const Synth& s, float& ppb, int64_t total_ticks, int64_t cur_tick, float key_w);
void loop_ruler_mouse(Synth& s, bool in_ruler, int64_t m_tick);;
void draw_loop_band(ImDrawList* dl, const Synth& s, bool ruler, float x_tick0, float tick_px, float x_l, float x_r, float y0, float y1);;
bool in_marker_row(ImVec2 mp, float ruler_top, float x_l, bool hovered);;
void draw_marker_lines(ImDrawList* dl, const Synth& s, float x_tick0, float tick_px, float x_l, float x_r, float y0, float y1);;
void draw_marker_flags(ImDrawList* dl, const Synth& s, float x_tick0, float tick_px, float x_l, float x_r, float ruler_top, bool whole_only = false);   // whole_only: skip a flag that starts left of x_l (see draw_bar_numbers)
void marker_ruler_ui(Synth& s, bool in_mrow, ImVec2 mp, float x_tick0, float tick_px, int64_t m_tick);;
void center_next_window();
int ctl_draw_step(int snap_ticks, float tick_px);
void draw_piano_roll(Synth& s);
void vol_db_text(float vol01, char* b, size_t n, int decimals);
void strip_labels(ImDrawList* dl, ImVec2 view_min, ImVec2 view_max, float x_l, bool in_label, const Track& t);;
void draw_control_strip(Synth& s, Track& t, bool can_edit, float key_w, float tick_px, float canvas_w, float vbar, int cstep);;
bool begin_fixed_child(const char* id, const ImVec2& size, ImGuiChildFlags cflags = 0, ImGuiWindowFlags wflags = 0);
// The colour of the send bar of an aux bus, by its effect.
inline ImU32 aux_send_color(int type) {
    return type == AUXT_REVERB ? TC(FX_REVERB) : type == AUXT_CHORUS ? TC(FX_CHORUS) : type == AUXT_DELAY ? TC(FX_DELAY) : aux_gen(type) >= 0 ? TC(FX_OTHER) : TC(FX_AUX_OFF);
}
bool send_bar(const char* id, ImVec2 p, float w, float h, float* v, const char* name, ImU32 col, bool enabled);
void draw_mixer_tab(Synth& s);
void draw_audio_tab(Synth& s);
// The cut menu of a take (Audio lane right-click, Audio tab "Edit" button): split, trim, reset trim, move, delete. `at` = the song-clock frame the cut
// is made at, `where` = how to call it ("here", "the start position"). Call it between BeginPopup and EndPopup.
float pad_lane_h(const Synth& s);     // the height under the Rec 1 / Rec 2 lanes kept for the Pads channel's blocks (0 while there are no hits)
void take_lanes_ui(ImDrawList* dl, Synth& syn, float x_tick0, float tick_px, float x_l, float x_r, float top, float h, bool hovered);   // Rec 1 / Rec 2 waveforms + select, drag, right-click menu (the roll's Audio strip and the Audio tab)
void take_cut_menu(int ch, int idx, int64_t at, const char* where, const char* start_pos_label);
struct ImDrawList;
namespace arec { struct Take; }
const arec::Take* draw_take_waves(ImDrawList* dl, int ch, float x_tick0, float tick_px, float x_l, float x_r, float top, float h, ImVec2 mouse);   // the waveforms of audio channel ch; returns the take under `mouse`
inline int g_take_drag_frame = -1;               // the frame a take was last being dragged in the Audio lane (Del cancels the drag: it must not also delete notes)
extern int g_take_ch, g_take_idx;                // the take picked in the Audio tab or the Audio lane (-1 = none)
void draw_rack_tab(Synth& s);
void draw_control_tab(Synth& s);
bool sample_extension_ok(const fs::path& p);
void set_pad_sample(Synth& s, int bank, int idx, const fs::path& p);
void collect_start(Synth& s);
void apply_pad_set(Synth& s, PadSet np);
void open_browser(ImGui::FileBrowser& fb, const char* title, const std::string& ext,
                         const fs::path& dir, const std::string& name = "");
void soundfonts_rescan(Synth& s);                       // the SoundFont list again from the folders (the loaded font stays selected)
void soundfont_dirs_edit_begin();                       // the first edit of the folder list turns the default list into the user's own
void ui_toast(const std::string& text, bool error);
void status_to_toast(const Synth& s);
void draw_toast();
void draw_file_dialogs(Synth& s);
void ui_font_browser_open();             // Settings > Theme > Add font file...: the browser (its result is handled in draw_file_dialogs)
void draw_project_tab(Synth& s);
void settings_note(const char* text);
void draw_pads_tab(Synth& s);
void draw_sampler_tab(Synth& s);                       // Sampler tab: the channel plays one sound on its keys (ui_sampler.cpp)
void sampler_browser_poll(Synth& s);                   // top level, every frame: its file browser
void draw_effects_tab(Synth& s);
void draw_eq_tab(Synth& s);
bool slider_int_steps(const char* id, int* v, int lo, int hi, const char* fmt, float slider_w);
int voices_recent_peak();
void draw_settings_tab(Synth& s);
std::string fit_text(float size, float max_w, std::string text);;
