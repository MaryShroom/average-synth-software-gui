#include "uifont.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#include "imgui.h"
#include "prefs.h"

namespace fs = std::filesystem;

namespace {

// Size of the text in pixels at 100% UI scale: the built-in font is 13 px, and the same line height keeps every row and button of the layout as it is.
constexpr float UI_FONT_PX = 13.0f;
constexpr float UI_BIG_RATIO = 21.0f / 13.0f;     // the large font (the time readout beside the Play / Rec pill) stays this much larger than the text
ImFont* g_big = nullptr;

struct Candidate { const char* file; const char* name; };
// In order of preference. Plain TrueType files only: the rasteriser that comes with ImGui reads those.
const Candidate CANDIDATES[] = {
    { "DejaVuSans.ttf",           "DejaVu Sans"     },
    { "NotoSans-Regular.ttf",     "Noto Sans"       },
    { "LiberationSans-Regular.ttf", "Liberation Sans" },
    { "Ubuntu-R.ttf",             "Ubuntu"          },
};

std::vector<unsigned char> g_data;     // the font file (the atlas reads it while it is built, so it stays here)
std::string g_found;                   // the name of the font in g_data
std::string g_in_use;                  // the name of the font the atlas was built with ("" = built-in)
bool        g_searched = false;
std::vector<unsigned char> g_main;     // the font the theme asked for (when it is not the automatic one)
std::string g_main_name;
bool        g_want_missing = false;
std::vector<UiFontEntry> g_list;
bool        g_listed = false;

uint32_t be32(const unsigned char* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
uint16_t be16(const unsigned char* p) { return (uint16_t)((p[0] << 8) | p[1]); }

// A cheap sanity check, so a damaged or odd file never reaches the font loader (which stops the program on a bad font):
// TrueType header, a sane table directory inside the file, and the tables a glyph needs.
bool valid_ttf(const std::vector<unsigned char>& d) {
    if (d.size() < 12 + 16) return false;
    const uint32_t tag = be32(d.data());
    if (tag != 0x00010000u && tag != 0x74727565u) return false;                 // 0x00010000 or "true"
    const int n = be16(d.data() + 4);
    if (n < 8 || n > 64 || (size_t)(12 + 16 * n) > d.size()) return false;
    bool have_glyf = false, have_loca = false, have_head = false, have_hhea = false, have_hmtx = false, have_maxp = false, have_cmap = false;
    for (int i = 0; i < n; ++i) {
        const unsigned char* e = d.data() + 12 + 16 * i;
        const uint32_t off = be32(e + 8), len = be32(e + 12);
        if ((uint64_t)off + len > d.size()) return false;
        if      (!std::memcmp(e, "glyf", 4)) have_glyf = true;
        else if (!std::memcmp(e, "loca", 4)) have_loca = true;
        else if (!std::memcmp(e, "head", 4)) have_head = true;
        else if (!std::memcmp(e, "hhea", 4)) have_hhea = true;
        else if (!std::memcmp(e, "hmtx", 4)) have_hmtx = true;
        else if (!std::memcmp(e, "maxp", 4)) have_maxp = true;
        else if (!std::memcmp(e, "cmap", 4)) have_cmap = true;
    }
    return have_glyf && have_loca && have_head && have_hhea && have_hmtx && have_maxp && have_cmap;
}

bool read_font(const fs::path& p, std::vector<unsigned char>& out) {
    std::error_code ec;
    const auto size = fs::file_size(p, ec);
    if (ec || size < 4096 || size > 16u * 1024u * 1024u) return false;
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.resize((size_t)size);
    f.read(reinterpret_cast<char*>(out.data()), (std::streamsize)size);
    if (!f || !valid_ttf(out)) { out.clear();  return false; }
    return true;
}

// Looks through the font folders once for the preferred files and keeps the data of the best one that loads.
void search() {
    if (g_searched) return;
    g_searched = true;
    std::vector<fs::path> roots = { "/usr/share/fonts", "/usr/local/share/fonts" };
    if (const char* h = std::getenv("HOME")) { roots.push_back(fs::path(h) / ".local/share/fonts");  roots.push_back(fs::path(h) / ".fonts"); }
    if (const char* x = std::getenv("XDG_DATA_HOME")) roots.push_back(fs::path(x) / "fonts");

    struct Hit { int rank; fs::path path; };
    std::vector<Hit> hits;
    for (const fs::path& root : roots) {
        std::error_code ec;
        if (!fs::is_directory(root, ec)) continue;
        fs::recursive_directory_iterator it(root, fs::directory_options::follow_directory_symlink | fs::directory_options::skip_permission_denied, ec);
        const fs::recursive_directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            if (it.depth() > 6) { it.disable_recursion_pending();  continue; }      // also guards against symlink loops
            const std::string fn = it->path().filename().string();
            for (int r = 0; r < (int)(sizeof CANDIDATES / sizeof CANDIDATES[0]); ++r) {
                if (fn != CANDIDATES[r].file) continue;
                std::error_code e2;
                if (it->is_regular_file(e2)) hits.push_back({ r, it->path() });
                break;
            }
        }
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.rank < b.rank; });
    for (const Hit& h : hits)
        if (read_font(h.path, g_data)) { g_found = CANDIDATES[h.rank].name;  return; }
    g_data.clear();
}

// The glyphs the automatic font adds when the chosen font has none of its own: Latin (with accents), general punctuation, arrows.
const ImWchar FALLBACK_RANGES[] = { 0x0020, 0x017F, 0x2010, 0x2027, 0x2190, 0x21FF, 0 };

bool is_ttf_name(const std::string& fn) {
    if (fn.size() < 5) return false;
    std::string e = fn.substr(fn.size() - 4);
    for (char& c : e) c = (char)std::tolower((unsigned char)c);
    return e == ".ttf";
}

fs::path fonts_dir() { return prefs_config_dir() / "fonts"; }

void list_fonts() {
    g_list.clear();  g_listed = true;
    std::vector<fs::path> roots = { fonts_dir(), "/usr/share/fonts", "/usr/local/share/fonts" };
    if (const char* h = std::getenv("HOME")) { roots.push_back(fs::path(h) / ".local/share/fonts");  roots.push_back(fs::path(h) / ".fonts"); }
    if (const char* x = std::getenv("XDG_DATA_HOME")) roots.push_back(fs::path(x) / "fonts");
    for (size_t r = 0; r < roots.size(); ++r) {
        std::error_code ec;
        if (!fs::is_directory(roots[r], ec)) continue;
        fs::recursive_directory_iterator it(roots[r], fs::directory_options::follow_directory_symlink | fs::directory_options::skip_permission_denied, ec);
        const fs::recursive_directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            if (it.depth() > 6) { it.disable_recursion_pending();  continue; }
            const std::string fn = it->path().filename().string();
            if (!is_ttf_name(fn) || fn.size() > 120) continue;
            std::error_code e2;
            if (!it->is_regular_file(e2)) continue;
            bool dup = false;
            for (const UiFontEntry& e : g_list) if (e.file == fn) { dup = true;  break; }
            if (dup || g_list.size() >= 6000) continue;
            g_list.push_back({ it->path().stem().string(), fn, it->path().string(), r == 0 });
        }
    }
    std::stable_sort(g_list.begin(), g_list.end(), [](const UiFontEntry& a, const UiFontEntry& b) {
        auto low = [](std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c);  return s; };
        return low(a.label) < low(b.label);
    });
}

// The wanted font: the program's own folder first, then whatever the system has under that file name.
bool load_wanted(const std::string& file) {
    g_main.clear();  g_main_name.clear();
    if (file.empty()) return false;
    if (!g_listed) list_fonts();
    for (const UiFontEntry& e : g_list)
        if (e.file == file && read_font(e.path, g_main)) { g_main_name = e.label;  return true; }
    return false;
}

} // namespace

const std::vector<UiFontEntry>& ui_font_list() { if (!g_listed) list_fonts();  return g_list; }
void ui_font_rescan() { list_fonts(); }
std::string ui_fonts_dir() { return fonts_dir().string(); }
bool ui_font_want_missing() { return g_want_missing; }

bool ui_font_install(const std::string& src_path, std::string& out) {
    std::vector<unsigned char> d;
    const fs::path src(src_path);
    if (!read_font(src, d)) { out = "That is not a TrueType font (.ttf) this program can read.";  return false; }
    std::string fn = src.filename().string();
    for (char& c : fn) if (c == '/' || c == '\\' || (unsigned char)c < 32) c = '_';
    if (!is_ttf_name(fn) || fn.size() > 120) { out = "The file name must end in .ttf (at most 120 characters).";  return false; }
    std::error_code ec;
    fs::create_directories(fonts_dir(), ec);
    fs::copy_file(src, fonts_dir() / fn, fs::copy_options::overwrite_existing, ec);
    if (ec) { out = "Could not copy the font: " + ec.message();  return false; }
    list_fonts();
    out = fn;
    return true;
}

ImFont* ui_font_big() { return g_big; }
bool ui_font_available() { search();  return !g_data.empty(); }
const std::string& ui_font_found_name()  { search();  return g_found; }
const std::string& ui_font_in_use_name() { return g_in_use; }

bool ui_fonts_build(ImFontAtlas* atlas, float scale, bool smooth, const std::string& want, float px) {
    atlas->Clear();
    g_big = nullptr;
    g_want_missing = false;
    search();
    px = std::clamp(px, 9.0f, 22.0f);
    if (smooth) {
        const std::vector<unsigned char>* data = nullptr;
        std::string name;
        if (!want.empty()) {
            if (load_wanted(want)) { data = &g_main;  name = g_main_name; } else g_want_missing = true;
        }
        if (!data && !g_data.empty()) { data = &g_data;  name = g_found; }
        if (data) {
            auto add = [&](float size) -> ImFont* {
                ImFontConfig cfg;
                cfg.FontDataOwnedByAtlas = false;                 // the data stays ours
                cfg.OversampleH = 2;  cfg.OversampleV = 1;
                cfg.PixelSnapH = false;
                std::snprintf(cfg.Name, sizeof cfg.Name, "%s", name.c_str());
                ImFont* f = atlas->AddFontFromMemoryTTF(const_cast<unsigned char*>(data->data()), (int)data->size(), size, &cfg);
                if (f && data != &g_data && !g_data.empty()) {    // a chosen font: the automatic one supplies what it lacks
                    ImFontConfig m;
                    m.FontDataOwnedByAtlas = false;  m.MergeMode = true;  m.OversampleH = 2;  m.OversampleV = 1;  m.PixelSnapH = false;
                    m.GlyphRanges = FALLBACK_RANGES;
                    atlas->AddFontFromMemoryTTF(g_data.data(), (int)g_data.size(), size, &m);
                }
                return f;
            };
            if (add(px * scale)) {
                g_in_use = name;
                g_big = add(px * UI_BIG_RATIO * scale);           // (the first font stays the default)
                return true;
            }
            atlas->Clear();
        }
    }
    ImFontConfig cfg;                                      // the built-in font, at the scaled size
    cfg.SizePixels = UI_FONT_PX * scale;
    cfg.OversampleH = cfg.OversampleV = 1;
    cfg.PixelSnapH = true;
    atlas->AddFontDefault(&cfg);
    ImFontConfig big;
    big.SizePixels = UI_FONT_PX * UI_BIG_RATIO * scale;
    big.OversampleH = big.OversampleV = 1;
    big.PixelSnapH = true;
    g_big = atlas->AddFontDefault(&big);
    g_in_use.clear();
    return false;
}
