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
inline std::string key_label(const std::string& key) { const std::string m = key_media(key), p = key_program(key);  return m.empty() ? p : p + " - " + m; }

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

struct Child {
    pid_t pid = -1;
    int out = -1, err = -1;
};

// parec for the stream `sink_input`: raw 32-bit float stereo at `rate` on child.out, its messages on child.err.
inline bool spawn_parec(int sink_input, int rate, Child& c, std::string& why) {
    int po[2], pe[2];
    if (pipe2(po, O_CLOEXEC) != 0) { why = "pipe failed";  return false; }
    if (pipe2(pe, O_CLOEXEC) != 0) { close(po[0]);  close(po[1]);  why = "pipe failed";  return false; }
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, po[1], 1);
    posix_spawn_file_actions_adddup2(&fa, pe[1], 2);
    const std::string mon = "--monitor-stream=" + std::to_string(sink_input), rt = "--rate=" + std::to_string(rate);
    char* argv[] = { (char*)"parec", (char*)mon.c_str(), (char*)"--format=float32le", (char*)rt.c_str(), (char*)"--channels=2", (char*)"--latency-msec=20",
                     (char*)"--client-name=Average Synth Software", (char*)"--stream-name=program capture", nullptr };
    pid_t pid = -1;
    const int r = posix_spawnp(&pid, "parec", &fa, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(po[1]);  close(pe[1]);
    if (r != 0) { close(po[0]);  close(pe[0]);  why = "Needs the tool \"parec\" (Debian / Ubuntu / Fedora: package pulseaudio-utils; Arch / CachyOS: libpulse)";  return false; }
    fcntl(po[0], F_SETFL, fcntl(po[0], F_GETFL) | O_NONBLOCK);
    fcntl(pe[0], F_SETFL, fcntl(pe[0], F_GETFL) | O_NONBLOCK);
    c.pid = pid;  c.out = po[0];  c.err = pe[0];
    return true;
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

}   // namespace cprog
