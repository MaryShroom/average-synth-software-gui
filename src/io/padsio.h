// The pad layout as text lines (the same lines the settings file holds), for the settings file and for packages. Header-only.
//   pad <bank> <number> <type> <value>
//   padsample <bank> <number> <mode> <sync> <gain> <path to the end of the line>
//   padfx <bank> <number> <reverb> <chorus>
#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <istream>
#include <ostream>
#include <string>
#include "pads.h"

namespace padsio {

// Writes every pad. `map` (optional) turns a sample path into what is written (a package writes "samples/name.wav").
inline void write(std::ostream& f, const PadSet& ps, const std::function<std::string(const std::string&)>& map = nullptr) {
    for (int b = 0; b < PAD_BANKS; ++b)
        for (int i = 0; i < PAD_COUNT; ++i) {
            const Pad& p = ps.pad[b][i];
            f << "pad " << b << ' ' << i << ' ' << p.type << ' ' << p.value << "\n";
            if (p.type == PAD_SAMPLE) {
                f << "padsample " << b << ' ' << i << ' ' << p.mode << ' ' << p.sync << ' ' << p.gain << ' ' << (map ? map(p.path) : p.path) << "\n";
                f << "padfx " << b << ' ' << i << ' ' << p.send_rev << ' ' << p.send_cho << ' ' << p.send_x[0] << ' ' << p.send_x[1] << "\n";
            }
        }
}

// True when the layout is not the General MIDI template (a pad's type, value, sample file, mode, sync, gain or sends differ). The bank, channel and enabled
// switches belong to the program settings and are not compared. A project saves its pad layout only when this is true or when it has pad hits.
inline bool differs_from_default(const PadSet& ps) {
    const PadSet def;
    for (int b = 0; b < PAD_BANKS; ++b)
        for (int i = 0; i < PAD_COUNT; ++i) {
            const Pad& a = ps.pad[b][i];  const Pad& d = def.pad[b][i];
            if (a.type != d.type || a.value != d.value) return true;
            if (a.type == PAD_SAMPLE && (a.path != d.path || a.mode != d.mode || a.sync != d.sync || a.gain != d.gain || a.send_rev != d.send_rev || a.send_cho != d.send_cho || a.send_x[0] != d.send_x[0] || a.send_x[1] != d.send_x[1])) return true;
        }
    return false;
}

// One line whose first word `key` has been read already. True when the key was one of the three (the rest of the line is consumed).
inline bool read_line(const std::string& key, std::istream& in, PadSet& ps) {
    if (key == "pad") {
        int b = -1, i = -1, t = -1, val = -1;
        if (in >> b >> i >> t >> val && b >= 0 && b < PAD_BANKS && i >= 0 && i < PAD_COUNT) {
            if (t == PAD_NOTE && val >= 0 && val <= 127)             ps.pad[b][i] = { PAD_NOTE, val };
            else if (t == PAD_ACTION && val >= 0 && val < PA_COUNT)  ps.pad[b][i] = { PAD_ACTION, val };
            else if (t == PAD_NONE)                                  ps.pad[b][i] = { PAD_NONE, 0 };
            else if (t == PAD_SAMPLE)                                { ps.pad[b][i] = Pad{};  ps.pad[b][i].type = PAD_SAMPLE; }   // its settings follow on a "padsample" line
        }
        return true;
    }
    if (key == "padfx") {                                        // older files have none: 0
        int b = -1, i = -1;  double rv = 0.0, ch = 0.0, s3 = 0.0, s4 = 0.0;
        if (in >> b >> i >> rv >> ch && b >= 0 && b < PAD_BANKS && i >= 0 && i < PAD_COUNT && ps.pad[b][i].type == PAD_SAMPLE) {
            ps.pad[b][i].send_rev = (float)std::clamp(std::isfinite(rv) ? rv : 0.0, 0.0, 1.0);
            ps.pad[b][i].send_cho = (float)std::clamp(std::isfinite(ch) ? ch : 0.0, 0.0, 1.0);
            if (in >> s3 >> s4) {                                // older files stop here
                ps.pad[b][i].send_x[0] = (float)std::clamp(std::isfinite(s3) ? s3 : 0.0, 0.0, 1.0);
                ps.pad[b][i].send_x[1] = (float)std::clamp(std::isfinite(s4) ? s4 : 0.0, 0.0, 1.0);
            }
        }
        return true;
    }
    if (key == "padsample") {
        int b = -1, i = -1, mode = 0, sync = 0;  double gain = 1.0;
        if (in >> b >> i >> mode >> sync >> gain && b >= 0 && b < PAD_BANKS && i >= 0 && i < PAD_COUNT && ps.pad[b][i].type == PAD_SAMPLE) {
            std::string path;
            std::getline(in, path);
            while (!path.empty() && (path.front() == ' ' || path.front() == '\t')) path.erase(path.begin());
            while (!path.empty() && (path.back() == '\r' || path.back() == ' ')) path.pop_back();
            Pad& p = ps.pad[b][i];
            p.path = path.size() <= 1000 ? path : std::string();
            p.mode = std::clamp(mode, 0, 2);  p.sync = std::clamp(sync, 0, 2);
            p.gain = (float)std::clamp(std::isfinite(gain) ? gain : 1.0, 0.0, 1.0);
        }
        return true;
    }
    return false;
}

}  // namespace padsio
