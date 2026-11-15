#pragma once
// The sound of ONE program (a browser, a player, a game ...), through the sound server's PulseAudio interface. PipeWire (the default on current
// Ubuntu, Fedora, Arch / CachyOS ...) answers the same interface through pipewire-pulse, so this covers PulseAudio and PipeWire alike.
//
// It uses the two small command-line tools that come with the interface (no extra library to build against, nothing to link):
//   pactl list sink-inputs                         - which programs play sound now (the text is parsed here)
//   parec --monitor-stream=<N> --format=float32le  - records the sound of one of them (the program's own stream, not the whole output)
// Debian / Ubuntu: package pulseaudio-utils.  Arch / CachyOS: libpulse.  Fedora: pulseaudio-utils.
// The functions here have no state and no dependency on the rest of the program (capture.cpp uses them).
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

extern char** environ;

namespace cprog {

struct SinkInput {
    int index = -1;
    bool corked = false;                   // paused
    std::string app, binary, media;        // application.name, application.process.binary, media.name
};

inline std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

// The text of `pactl list sink-inputs` (the C locale, so the words are the same everywhere).
inline std::vector<SinkInput> parse_pactl(const std::string& text) {
    std::vector<SinkInput> out;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        const std::string raw = text.substr(pos, e - pos);
        pos = e + 1;
        const std::string line = trim(raw);
        if (line.rfind("Sink Input #", 0) == 0) {
            SinkInput s;
            s.index = std::atoi(line.c_str() + 12);
            out.push_back(s);
            continue;
        }
        if (out.empty()) continue;
        SinkInput& s = out.back();
        if (line.rfind("Corked:", 0) == 0) { s.corked = trim(line.substr(7)) == "yes";  continue; }
        const size_t eq = line.find(" = \"");
        if (eq == std::string::npos || line.back() != '"') continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 4, line.size() - eq - 5);
        if (k == "application.name") s.app = v;
        else if (k == "application.process.binary") s.binary = v;
        else if (k == "media.name") s.media = v;
    }
    out.erase(std::remove_if(out.begin(), out.end(), [](const SinkInput& s) { return s.index < 0; }), out.end());
    return out;
}

// Runs pactl. false (with `why`) when it is not installed or the sound server does not answer.
inline bool run_pactl(std::string& out, std::string& why) {
    out.clear();
    FILE* f = popen("LC_ALL=C pactl list sink-inputs 2>/dev/null", "r");
    if (!f) { why = "Could not start pactl";  return false; }
    char b[4096];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) out.append(b, n);
    const int st = pclose(f);
    if (st != 0) {
        why = WIFEXITED(st) && WEXITSTATUS(st) == 127
                  ? "Needs the tool \"pactl\" (Debian / Ubuntu / Fedora: package pulseaudio-utils; Arch / CachyOS: libpulse). PipeWire's PulseAudio support (pipewire-pulse) is enough."
                  : "The sound server did not answer (is PulseAudio, or PipeWire with pipewire-pulse, running?)";
        return false;
    }
    return true;
}

// Is a program in PATH?
inline bool in_path(const char* prog) {
    const char* p = std::getenv("PATH");
    std::string path = p ? p : "/usr/bin:/bin";
    size_t a = 0;
    while (a <= path.size()) {
        size_t e = path.find(':', a);
        if (e == std::string::npos) e = path.size();
        const std::string dir = path.substr(a, e - a), full = (dir.empty() ? "." : dir) + "/" + prog;
        if (access(full.c_str(), X_OK) == 0) return true;
        a = e + 1;
    }
    return false;
}

// A program is saved by "<binary>|<media name>" (the binary, e.g. "firefox", else the application name). The stream of a program comes and goes
// (a new song, a new tab), so it is found again by this, not by the number.
inline std::string make_key(const SinkInput& s) { return (s.binary.empty() ? s.app : s.binary) + "|" + s.media; }
inline std::string key_program(const std::string& key) { return key.substr(0, key.find('|')); }
inline std::string key_media(const std::string& key) { const size_t i = key.find('|');  return i == std::string::npos ? std::string() : key.substr(i + 1); }
inline std::string label(const SinkInput& s) {
    const std::string name = s.app.empty() ? s.binary : s.app;
    return s.media.empty() || s.media == name ? name : name + " - " + s.media;
}
// The media name "*" means ALL streams of the program, mixed (two tabs, two windows ...).
inline const char* MIX_MEDIA = "*";
inline bool key_is_mix(const std::string& key) { return key_media(key) == MIX_MEDIA; }
inline std::string mix_key(const std::string& program) { return program + "|" + MIX_MEDIA; }
inline std::string key_label(const std::string& key) {
    const std::string m = key_media(key), p = key_program(key);
    std::string cap = p;
    if (!cap.empty() && cap[0] >= 'a' && cap[0] <= 'z') cap[0] = (char)(cap[0] - 32);
    return m == MIX_MEDIA ? cap + " (all streams mixed)" : m.empty() ? p : p + " - " + m;
}

// The stream that fits a saved key best: the same program with the same media name, else the same program; a stream that is not paused first.
// -1 = none.
inline int find_input(const std::vector<SinkInput>& v, const std::string& key) {
    const std::string prog = key_program(key), media = key_media(key);
    int best = -1, best_score = 0;
    for (const SinkInput& s : v) {
        const std::string sp = s.binary.empty() ? s.app : s.binary;
        if (sp != prog && s.app != prog) continue;
        const int score = 2 + (s.media == media ? 2 : 0) + (s.corked ? 0 : 1);
        if (score > best_score) { best_score = score;  best = s.index; }
    }
    return best;
}

// All streams a key stands for: the stream of find_input(), or, for a mix key, every stream of the program that is not paused. PipeWire's PulseAudio
// layer records the whole program with one parec (a monitor-stream of any of its streams gives all of them), so there a mix is ONE recorder;
// recording each stream there would count the sound twice.
inline std::vector<int> find_inputs(const std::vector<SinkInput>& v, const std::string& key, bool pipewire) {
    std::vector<int> r;
    if (!key_is_mix(key)) { const int i = find_input(v, key);  if (i >= 0) r.push_back(i);  return r; }
    const std::string prog = key_program(key);
    for (const SinkInput& s : v) {
        const std::string sp = s.binary.empty() ? s.app : s.binary;
        if ((sp == prog || s.app == prog) && !s.corked) r.push_back(s.index);
    }
    if (pipewire && r.size() > 1) r.resize(1);
    return r;
}

// Is the sound server PipeWire (answering the PulseAudio interface)? `pactl info`: "Server Name: PulseAudio (on PipeWire 1.0.5)".
inline bool server_is_pipewire() {
    FILE* f = popen("LC_ALL=C pactl info 2>/dev/null", "r");
    if (!f) return false;
    std::string out;
    char b[2048];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) out.append(b, n);
    pclose(f);
    const size_t a = out.find("Server Name:");
    if (a == std::string::npos) return false;
    const std::string line = out.substr(a, out.find('\n', a) - a);
    return line.find("PipeWire") != std::string::npos || line.find("pipewire") != std::string::npos;
}

struct Child {
    pid_t pid = -1;
    int out = -1, err = -1;
};

// Starts `argv` with its output on child.out and its error output on child.err (both non-blocking).
inline bool spawn_argv(const std::vector<std::string>& args, Child& c, std::string& why, const std::string& missing_text) {
    int po[2], pe[2];
    if (pipe2(po, O_CLOEXEC) != 0) { why = "pipe failed";  return false; }
    if (pipe2(pe, O_CLOEXEC) != 0) { close(po[0]);  close(po[1]);  why = "pipe failed";  return false; }
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, po[1], 1);
    posix_spawn_file_actions_adddup2(&fa, pe[1], 2);
    std::vector<char*> argv;
    for (const std::string& s : args) argv.push_back((char*)s.c_str());
    argv.push_back(nullptr);
    pid_t pid = -1;
    const int r = posix_spawnp(&pid, argv[0], &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    close(po[1]);  close(pe[1]);
    if (r != 0) { close(po[0]);  close(pe[0]);  why = missing_text;  return false; }
    fcntl(po[0], F_SETFL, fcntl(po[0], F_GETFL) | O_NONBLOCK);
    fcntl(pe[0], F_SETFL, fcntl(pe[0], F_GETFL) | O_NONBLOCK);
    c.pid = pid;  c.out = po[0];  c.err = pe[0];
    return true;
}

// parec for the stream `sink_input`: raw 32-bit float stereo at `rate` on child.out, its messages on child.err.
inline bool spawn_parec(int sink_input, int rate, Child& c, std::string& why) {
    return spawn_argv({ "parec", "--monitor-stream=" + std::to_string(sink_input), "--format=float32le", "--rate=" + std::to_string(rate), "--channels=2",
                        "--latency-msec=20", "--client-name=Average Synth Software", "--stream-name=program capture" },
                      c, why, "Needs the tool \"parec\" (Debian / Ubuntu / Fedora: package pulseaudio-utils; Arch / CachyOS: libpulse)");
}

inline std::string drain_err(Child& c) {                    // the last line parec wrote to its error output
    std::string all;
    char b[512];
    ssize_t n;
    while (c.err >= 0 && (n = read(c.err, b, sizeof b)) > 0) all.append(b, (size_t)n);
    while (!all.empty() && (all.back() == '\n' || all.back() == '\r' || all.back() == ' ')) all.pop_back();
    const size_t nl = all.rfind('\n');
    return nl == std::string::npos ? all : all.substr(nl + 1);
}

inline void kill_child(Child& c) {
    if (c.pid > 0) { kill(c.pid, SIGTERM);  int st = 0;  waitpid(c.pid, &st, 0); }
    if (c.out >= 0) close(c.out);
    if (c.err >= 0) close(c.err);
    c = Child();
}


// ---------------------------------------------------------------- PipeWire
// On PipeWire parec's --monitor-stream records the whole output (every program), not the one stream. PipeWire itself can do it: a recorder
// (pw-record) that is not connected to anything, and pw-link to connect the output ports of the program's stream to it. pw-dump lists the streams,
// ports and links as JSON. (Debian / Ubuntu: package pipewire-bin; Arch / CachyOS: pipewire; Fedora: pipewire-utils.)
struct J {                                      // a small JSON value: o = object, a = array, s = string, n = number, b = bool, z = null
    char t = 'z';
    std::string s;
    double n = 0;
    std::vector<std::pair<std::string, J>> o;
    std::vector<J> a;
    const J* get(const char* k) const { for (const auto& kv : o) if (kv.first == k) return &kv.second;  return nullptr; }
    std::string str(const char* k) const { const J* v = get(k);  return v && v->t == 's' ? v->s : std::string(); }
    double num(const char* k, double d = -1) const { const J* v = get(k);  return v && v->t == 'n' ? v->n : d; }
};
struct JParser {
    const std::string& x;
    size_t i = 0;
    bool ok = true;
    explicit JParser(const std::string& s) : x(s) {}
    void ws() { while (i < x.size() && (x[i] == ' ' || x[i] == '\n' || x[i] == '\t' || x[i] == '\r')) ++i; }
    std::string str() {
        std::string r;
        ++i;                                    // the opening quote
        while (i < x.size() && x[i] != '"') {
            if (x[i] == '\\' && i + 1 < x.size()) {
                ++i;
                switch (x[i]) {
                    case 'n': r += '\n';  break;
                    case 't': r += '\t';  break;
                    case 'u': {
                        unsigned cp = 0;
                        for (int k = 1; k <= 4 && i + (size_t)k < x.size(); ++k) cp = cp * 16 + (unsigned)(std::isxdigit((unsigned char)x[i + k]) ? (x[i + k] <= '9' ? x[i + k] - '0' : (x[i + k] | 32) - 'a' + 10) : 0);
                        i += 4;
                        if (cp < 0x80) r += (char)cp;
                        else if (cp < 0x800) { r += (char)(0xC0 | (cp >> 6));  r += (char)(0x80 | (cp & 63)); }
                        else { r += (char)(0xE0 | (cp >> 12));  r += (char)(0x80 | ((cp >> 6) & 63));  r += (char)(0x80 | (cp & 63)); }
                        break;
                    }
                    default: r += x[i];
                }
                ++i;
            } else r += x[i++];
        }
        ++i;                                    // the closing quote
        return r;
    }
    J val(int depth = 0) {
        J v;
        ws();
        if (i >= x.size() || depth > 40) { ok = false;  return v; }
        const char c = x[i];
        if (c == '{') {
            v.t = 'o';  ++i;  ws();
            if (i < x.size() && x[i] == '}') { ++i;  return v; }
            while (ok && i < x.size()) {
                ws();
                if (x[i] != '"') { ok = false;  break; }
                std::string k = str();
                ws();
                if (i >= x.size() || x[i] != ':') { ok = false;  break; }
                ++i;
                J c2 = val(depth + 1);
                v.o.emplace_back(std::move(k), std::move(c2));
                ws();
                if (i < x.size() && x[i] == ',') { ++i;  continue; }
                if (i < x.size() && x[i] == '}') { ++i;  break; }
                ok = false;
            }
        } else if (c == '[') {
            v.t = 'a';  ++i;  ws();
            if (i < x.size() && x[i] == ']') { ++i;  return v; }
            while (ok && i < x.size()) {
                v.a.push_back(val(depth + 1));
                ws();
                if (i < x.size() && x[i] == ',') { ++i;  continue; }
                if (i < x.size() && x[i] == ']') { ++i;  break; }
                ok = false;
            }
        } else if (c == '"') { v.t = 's';  v.s = str(); }
        else if (x.compare(i, 4, "true") == 0) { v.t = 'b';  v.n = 1;  i += 4; }
        else if (x.compare(i, 5, "false") == 0) { v.t = 'b';  i += 5; }
        else if (x.compare(i, 4, "null") == 0) { i += 4; }
        else { char* e = nullptr;  v.n = std::strtod(x.c_str() + i, &e);  if (e == x.c_str() + i) { ok = false;  return v; }  v.t = 'n';  i = (size_t)(e - x.c_str()); }
        return v;
    }
};

struct PwPort { int id = -1, node = -1;  bool out = false;  std::string chan; };
struct PwDump {
    std::vector<SinkInput> streams;             // the playing programs (Stream/Output/Audio nodes): index = node id, corked = not running
    std::vector<PwPort> ports;
    std::vector<std::pair<int, int>> links;     // output port id -> input port id
    std::vector<std::pair<std::string, int>> nodes;   // node.name -> node id
};

// The text of `pw-dump` (a JSON array of every object).
inline bool parse_pwdump(const std::string& text, PwDump& d) {
    d = PwDump();
    JParser p(text);
    const J root = p.val();
    if (!p.ok || root.t != 'a') return false;
    for (const J& o : root.a) {
        if (o.t != 'o') continue;
        const std::string type = o.str("type");
        const int id = (int)o.num("id");
        const J* info = o.get("info");
        if (!info || info->t != 'o') continue;
        const J* props = info->get("props");
        if (type == "PipeWire:Interface:Node" && props) {
            const std::string nn = props->str("node.name");
            if (!nn.empty()) d.nodes.emplace_back(nn, id);
            if (props->str("media.class") == "Stream/Output/Audio") {
                SinkInput s;
                s.index = id;
                s.corked = info->str("state") != "running";
                s.app = props->str("application.name");
                s.binary = props->str("application.process.binary");
                s.media = props->str("media.name");
                if (s.app.empty()) s.app = props->str("node.description");
                d.streams.push_back(s);
            }
        } else if (type == "PipeWire:Interface:Port" && props) {
            PwPort pt;
            pt.id = id;
            pt.node = (int)props->num("node.id");
            pt.out = info->str("direction") == "output";
            pt.chan = props->str("audio.channel");
            d.ports.push_back(pt);
        } else if (type == "PipeWire:Interface:Link") {
            d.links.emplace_back((int)info->num("output-port-id"), (int)info->num("input-port-id"));
        }
    }
    return true;
}

inline bool pw_tools_present() { return in_path("pw-dump") && in_path("pw-record") && in_path("pw-link"); }
inline const char* PW_NEEDS = "Needs the PipeWire tools pw-dump, pw-record and pw-link (Debian / Ubuntu: package pipewire-bin; Fedora: pipewire-utils; Arch / CachyOS: pipewire)";

inline bool run_pwdump(PwDump& d, std::string& why) {
    FILE* f = popen("pw-dump 2>/dev/null", "r");
    if (!f) { why = "Could not start pw-dump";  return false; }
    std::string out;
    char b[8192];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) out.append(b, n);
    const int st = pclose(f);
    if (st != 0 || !parse_pwdump(out, d)) { why = "PipeWire did not answer (pw-dump failed)";  return false; }
    return true;
}

// Runs a command to its end, its output thrown away. Used for pw-link.
inline int run_quiet(const std::vector<std::string>& args) {
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    std::vector<char*> argv;
    for (const std::string& s : args) argv.push_back((char*)s.c_str());
    argv.push_back(nullptr);
    pid_t pid = -1;
    const int r = posix_spawnp(&pid, argv[0], &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    if (r != 0) return -1;
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

// The recorder: not connected to anything; raw samples (or a WAV stream) on child.out.
inline bool spawn_pw_record(const std::string& node_name, int rate, Child& c, std::string& why) {
    return spawn_argv({ "pw-record", "-P", "{ node.autoconnect=false node.name=" + node_name + " stream.capture.sink=false }", "--rate", std::to_string(rate),
                        "--channels", "2", "--format", "f32", "--latency", "20ms", "-" }, c, why, PW_NEEDS);
}

// Connects the output ports of stream `node` to the input ports of the recorder (left to left, right to right, a mono stream to both). Returns the
// number of channels connected (made now or there already).
inline int pw_connect(const PwDump& d, int node, int rec_node) {
    auto find_port = [&](int nd, bool out, const char* chan) -> int {
        for (const PwPort& p : d.ports) if (p.node == nd && p.out == out && p.chan == chan) return p.id;
        return -1;
    };
    auto linked = [&](int o, int i) { for (const auto& l : d.links) if (l.first == o && l.second == i) return true;  return false; };
    int made = 0;
    const char* chans[2] = { "FL", "FR" };
    for (int k = 0; k < 2; ++k) {
        int o = find_port(node, true, chans[k]);
        if (o < 0) o = find_port(node, true, "MONO");
        const int in = find_port(rec_node, false, chans[k]);
        if (o < 0 || in < 0) continue;
        if (linked(o, in)) { ++made;  continue; }
        if (run_quiet({ "pw-link", std::to_string(o), std::to_string(in) }) == 0) ++made;
    }
    return made;
}

}   // namespace cprog
