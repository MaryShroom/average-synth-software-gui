// How a MIDI note is written everywhere in the program ("C4", "Db5", "Do4", "60"), and the user's own names for single notes.
// Header-only and free of other program code, so it can be tested on its own.
//
// The look of the names is an app setting (naming): the style (letters / solfege / the MIDI number), where middle C is (C3, C4 or C5),
// and sharps / flats (or by the song's key). Custom names ("Kick" for 36) come in two lists: the project's own, and a default list in the
// app settings that is used while the project has none.
#pragma once

#include <algorithm>
#include <map>
#include <string>
#include <utility>

namespace notenames {

enum Style { LETTERS = 0, SOLFEGE = 1, NUMBER = 2 };
enum Accidental { SHARPS = 0, FLATS = 1, BY_KEY = 2 };

struct Naming {
    int style = LETTERS;
    int acc = SHARPS;
    int middle_c = 4;                // MIDI 60 is written C3, C4 or C5
    bool operator==(const Naming& o) const { return style == o.style && acc == o.acc && middle_c == o.middle_c; }
};

using CustomMap = std::map<int, std::string>;
constexpr int MAX_CUSTOM_LEN = 16;       // bytes of one name (it has to fit a key, a roll row, a note)

inline Naming    g_naming;               // the app setting
inline int       g_key_sf = 0;           // sharps (+) / flats (-) of the song's key: set once per frame by the GUI (for BY_KEY)
inline CustomMap g_app;                  // default custom names (app settings)
inline CustomMap g_proj;                 // the project's custom names (saved in the project)
inline unsigned  g_gen = 1;              // bumped by every change of the above, so cached names are rebuilt
inline void touch() { ++g_gen; }

inline const CustomMap& active() { return g_proj.empty() ? g_app : g_proj; }

// A name as it is stored: no control characters, no spaces at the ends, at most MAX_CUSTOM_LEN bytes (never cut inside a UTF-8 character).
inline std::string clean(const std::string& in) {
    std::string t;
    for (unsigned char ch : in) t += (ch < 32 || ch == 127) ? ' ' : (char)ch;
    const size_t a = t.find_first_not_of(' '), b = t.find_last_not_of(' ');
    t = a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
    if ((int)t.size() > MAX_CUSTOM_LEN) {
        size_t n = MAX_CUSTOM_LEN;
        while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) --n;
        t.resize(n);
        while (!t.empty() && t.back() == ' ') t.pop_back();
    }
    return t;
}

inline const std::string* custom(int n) {
    const CustomMap& m = active();
    auto it = m.find(n);
    return it == m.end() ? nullptr : &it->second;
}

// Sets (or, with an empty name, removes) a custom name in a list. Returns false when the pitch is outside 0..127.
inline bool set_custom(CustomMap& m, int n, const std::string& name) {
    if (n < 0 || n > 127) return false;
    const std::string c = clean(name);
    if (c.empty()) m.erase(n);
    else m[n] = c;
    touch();
    return true;
}

inline std::string pitch_class(int pc, const Naming& nm, int key_sf) {
    static const char* const L_SHARP[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    static const char* const L_FLAT[12]  = { "C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B" };
    static const char* const S_SHARP[12] = { "Do", "Do#", "Re", "Re#", "Mi", "Fa", "Fa#", "Sol", "Sol#", "La", "La#", "Si" };
    static const char* const S_FLAT[12]  = { "Do", "Reb", "Re", "Mib", "Mi", "Fa", "Solb", "Sol", "Lab", "La", "Sib", "Si" };
    pc = ((pc % 12) + 12) % 12;
    const bool flats = nm.acc == FLATS || (nm.acc == BY_KEY && key_sf < 0);
    if (nm.style == SOLFEGE) return flats ? S_FLAT[pc] : S_SHARP[pc];
    return flats ? L_FLAT[pc] : L_SHARP[pc];
}

// The pitch as the setting writes it, ignoring custom names: "C4" (letters / solfege) or "60" (number).
inline std::string pitch(int n, const Naming& nm, int key_sf) {
    n = std::clamp(n, 0, 127);
    if (nm.style == NUMBER) return std::to_string(n);
    return pitch_class(n % 12, nm, key_sf) + std::to_string(n / 12 - 1 + (nm.middle_c - 4));
}
inline std::string pitch(int n) { return pitch(n, g_naming, g_key_sf); }

// What to show for a note: its custom name when it has one, else its pitch. The returned text stays valid until the next change.
inline const char* name(int n) {
    static std::string cache[128];
    static unsigned    cgen = 0;
    static Naming      cnm;
    static int         csf = 99;
    if (cgen != g_gen || !(cnm == g_naming) || csf != g_key_sf) {
        for (int i = 0; i < 128; ++i) {
            const std::string* c = custom(i);
            cache[i] = c ? *c : pitch(i, g_naming, g_key_sf);
        }
        cgen = g_gen;  cnm = g_naming;  csf = g_key_sf;
    }
    return cache[std::clamp(n, 0, 127)].c_str();
}
inline bool has_custom(int n) { return custom(n) != nullptr; }

// "name 36 Kick" lines (the project file and the settings file write them with a key word in front)
inline std::string line_text(int n, const std::string& name) { return std::to_string(n) + ' ' + name; }

}  // namespace notenames
