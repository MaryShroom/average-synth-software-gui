#include "capture.h"
#include "capture_prog.h"
#include "miniaudio.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <mutex>
#include <sys/select.h>
#include <thread>

// ---------------------------------------------------------------- the sound system for input (a context of its own, apart from the output device)
namespace {
struct Ctx {
    ma_context ctx;
    bool ok = false;
    std::vector<ma_device_id> ids;
    std::string backend;
};
Ctx& ctx() { static Ctx c;  return c; }
std::mutex g_ctx_mutex;

bool ensure_context() {
    Ctx& c = ctx();
    if (c.ok) return true;
    ma_context_config cfg = ma_context_config_init();
    // ASS_CAPTURE_BACKEND=pulseaudio|alsa|jack|null picks the sound system by hand (for testing, or when the automatic choice is the wrong one)
    ma_backend one[1];
    ma_uint32 n = 0;
    if (const char* e = std::getenv("ASS_CAPTURE_BACKEND"); e && *e) {
        static const struct { const char* n; ma_backend b; } MAP[] = { { "pulseaudio", ma_backend_pulseaudio }, { "pulse", ma_backend_pulseaudio },
            { "alsa", ma_backend_alsa }, { "jack", ma_backend_jack }, { "null", ma_backend_null } };
        for (const auto& m : MAP) if (std::strcmp(e, m.n) == 0) { one[0] = m.b;  n = 1; }
    }
    if (ma_context_init(n ? one : nullptr, n, &cfg, &c.ctx) != MA_SUCCESS) return false;
    c.ok = true;
    c.backend = ma_get_backend_name(c.ctx.backend);
    return true;
}

bool looks_like_monitor(const std::string& n) {
    std::string l = n;
    for (char& ch : l) ch = (char)std::tolower((unsigned char)ch);
    return l.find("monitor") != std::string::npos || l.find("loopback") != std::string::npos || l.find("stereo mix") != std::string::npos;
}
}

std::vector<CaptureDevice> capture_devices() {
    std::lock_guard<std::mutex> lk(g_ctx_mutex);
    std::vector<CaptureDevice> out;
    if (!ensure_context()) return out;
    Ctx& c = ctx();
    ma_device_info* play = nullptr;  ma_uint32 np = 0;
    ma_device_info* cap = nullptr;   ma_uint32 nc = 0;
    if (ma_context_get_devices(&c.ctx, &play, &np, &cap, &nc) != MA_SUCCESS) return out;
    c.ids.clear();
    for (ma_uint32 i = 0; i < nc; ++i) {
        CaptureDevice d;
        d.name = cap[i].name;
        d.is_default = cap[i].isDefault != 0;
        d.is_monitor = looks_like_monitor(d.name);
        out.push_back(d);
        c.ids.push_back(cap[i].id);
    }
    return out;
}

std::vector<CaptureProgram> capture_programs(std::string* why) {
    std::vector<CaptureProgram> out;
    std::string text, w;
    if (!cprog::run_pactl(text, w)) { if (why) *why = w;  return out; }
    std::vector<cprog::SinkInput> all;
    if (cprog::server_is_pipewire()) {                              // PipeWire: its own tools (parec would record the whole output)
        if (!cprog::pw_tools_present()) { if (why) *why = cprog::PW_NEEDS;  return out; }
        cprog::PwDump d;
        if (!cprog::run_pwdump(d, w)) { if (why) *why = w;  return out; }
        all = d.streams;
    } else {
        if (!cprog::in_path("parec")) { if (why) *why = "Needs the tool \"parec\" (Debian / Ubuntu / Fedora: package pulseaudio-utils; Arch / CachyOS: libpulse)";  return out; }
        all = cprog::parse_pactl(text);
    }
    std::vector<std::string> progs;                                 // one entry per program: all its streams mixed, then its streams
    for (const cprog::SinkInput& s : all) {
        const std::string pr = s.binary.empty() ? s.app : s.binary;
        if (std::find(progs.begin(), progs.end(), pr) == progs.end()) progs.push_back(pr);
    }
    for (const std::string& pr : progs) {
        CaptureProgram m;
        m.key = cprog::mix_key(pr);  m.label = cprog::key_label(m.key);  m.playing = false;
        const size_t at = out.size();
        out.push_back(m);
        for (const cprog::SinkInput& s : all) {
            if ((s.binary.empty() ? s.app : s.binary) != pr) continue;
            CaptureProgram p;
            p.key = cprog::make_key(s);  p.label = cprog::label(s);  p.playing = !s.corked;
            bool dup = false;                                       // two streams with the same name are one entry
            for (const CaptureProgram& q : out) dup = dup || q.key == p.key;
            if (dup) continue;
            out.push_back(p);
            if (p.playing) out[at].playing = true;
        }
    }
    return out;
}
std::string capture_program_label(const std::string& key) { return cprog::key_label(key); }

std::string capture_backend_name() { std::lock_guard<std::mutex> lk(g_ctx_mutex);  return ctx().ok ? ctx().backend : std::string(); }

// ---------------------------------------------------------------- the recorder
// The audio callback only copies into a ring buffer (no file, no lock, no allocation); a writer thread takes it from there to the disk.
struct CaptureImpl {
    ma_device dev;
    bool dev_ok = false;
    ma_pcm_rb rb;                                   // stereo float
    bool rb_ok = false;
    ma_encoder enc;
    bool enc_ok = false;
    std::thread writer;
    std::atomic<bool> stop_writer{false}, write_failed{false}, rec{false};
    bool prog = false;                              // the sound of one program: a thread feeds it from parec (see prog_loop)
    std::thread prog_thr;
    std::atomic<bool> prog_stop{false};
    std::string prog_key;
    mutable std::mutex prog_mu;
    std::string prog_state;                         // for the screen (under prog_mu)
    bool virt = false;                              // no device: fed by AudioCapture::feed
    std::atomic<bool> virt_live{false};
    std::atomic<float> gain{1.0f};                  // the input gain (a factor), for a device
    std::atomic<int>  in_feed{0};
    std::atomic<int64_t> written{0}, dropped{0};
    std::atomic<float> peak[2];
    std::string info, name;
    double latency_ms = 0.0;
    int rate = 44100;
    int format = 1;                                 // of the file being written: 0 = 16-bit, 1 = 24-bit, 2 = 32-bit float
    static constexpr uint32_t TAP_RING = 16384;     // frames of the live tap (a power of two)
    std::atomic<float> tap_l[TAP_RING], tap_r[TAP_RING];
    std::atomic<uint32_t> tap_w{0};
    std::atomic<int> tap_idle{1 << 20};             // callbacks since somebody last asked for the tap
    static constexpr uint32_t MON_RING = 8192;      // frames of the monitor ring (a power of two)
    std::atomic<float> mon_l[MON_RING], mon_r[MON_RING];
    std::atomic<uint32_t> mon_w{0}, mon_burst{0};
    std::atomic<int> mon_idle{1 << 20};             // device callbacks since the audio callback last asked
    uint32_t mon_rd = 0;  bool mon_primed = false;  // (only the audio callback touches these)
    CaptureImpl() { for (uint32_t i = 0; i < MON_RING; ++i) { mon_l[i] = 0.0f;  mon_r[i] = 0.0f; }  peak[0] = peak[1] = 0.0f;  for (uint32_t i = 0; i < TAP_RING; ++i) { tap_l[i] = 0.0f;  tap_r[i] = 0.0f; } }
};

namespace {
// Keeps the newest frames for the Visual tab, but only while it asks for them (tap_get / tap_since set tap_idle back to 0).
void tap_write(CaptureImpl* p, const float* x, ma_uint32 frames) {
    if (p->tap_idle.load(std::memory_order_relaxed) >= 400) return;
    p->tap_idle.fetch_add(1, std::memory_order_relaxed);
    uint32_t w = p->tap_w.load(std::memory_order_relaxed);
    for (ma_uint32 i = 0; i < frames; ++i, ++w) {
        p->tap_l[w & (CaptureImpl::TAP_RING - 1)].store(x[2 * i], std::memory_order_relaxed);
        p->tap_r[w & (CaptureImpl::TAP_RING - 1)].store(x[2 * i + 1], std::memory_order_relaxed);
    }
    p->tap_w.store(w, std::memory_order_release);
}

void mon_write(CaptureImpl* p, const float* x, ma_uint32 frames) {
    if (p->mon_idle.load(std::memory_order_relaxed) >= 400) return;
    p->mon_idle.fetch_add(1, std::memory_order_relaxed);
    if (frames > p->mon_burst.load(std::memory_order_relaxed)) p->mon_burst.store(frames, std::memory_order_relaxed);
    uint32_t w = p->mon_w.load(std::memory_order_relaxed);
    for (ma_uint32 i = 0; i < frames; ++i, ++w) {
        p->mon_l[w & (CaptureImpl::MON_RING - 1)].store(x[2 * i], std::memory_order_relaxed);
        p->mon_r[w & (CaptureImpl::MON_RING - 1)].store(x[2 * i + 1], std::memory_order_relaxed);
    }
    p->mon_w.store(w, std::memory_order_release);
}

void process_raw(CaptureImpl* p, const float* x, ma_uint32 frames, ma_uint32 rate, bool record);
void process(CaptureImpl* p, const float* x, ma_uint32 frames, ma_uint32 rate, bool record) {
    const float g = p->virt ? 1.0f : p->gain.load(std::memory_order_relaxed);
    if (g == 1.0f || !x) { process_raw(p, x, frames, rate, record);  return; }
    float tmp[2 * 1024];                                        // in pieces, so the callback allocates nothing
    for (ma_uint32 done = 0; done < frames; ) {
        const ma_uint32 n = std::min<ma_uint32>(1024, frames - done);
        for (ma_uint32 i = 0; i < 2 * n; ++i) tmp[i] = x[2 * (size_t)done + i] * g;
        process_raw(p, tmp, n, rate, record);
        done += n;
    }
}
void on_data(ma_device* d, void*, const void* in, ma_uint32 frames) {
    process(static_cast<CaptureImpl*>(d->pUserData), static_cast<const float*>(in), frames, d->sampleRate, true);
}

void process_raw(CaptureImpl* p, const float* x, ma_uint32 frames, ma_uint32 rate, bool record) {
    if (!x || !frames) return;
    float pk[2] = { 0.0f, 0.0f };
    for (ma_uint32 i = 0; i < frames; ++i) {
        pk[0] = std::max(pk[0], std::fabs(x[2 * i]));
        pk[1] = std::max(pk[1], std::fabs(x[2 * i + 1]));
    }
    const float fall = std::pow(0.5f, (float)frames / (float)std::max<ma_uint32>(1, rate) / 0.25f);   // halves in a quarter second
    for (int k = 0; k < 2; ++k) p->peak[k] = std::max(pk[k], p->peak[k].load() * fall);
    tap_write(p, x, frames);
    if (!p->virt && !p->prog) mon_write(p, x, frames);
    if (!record || !p->rec.load()) return;
    ma_uint32 left = frames;
    while (left) {
        ma_uint32 n = left;
        void* dst = nullptr;
        if (ma_pcm_rb_acquire_write(&p->rb, &n, &dst) != MA_SUCCESS || n == 0) { p->dropped += left;  return; }   // the disk is behind: count it
        std::memcpy(dst, x + (size_t)(frames - left) * 2, (size_t)n * 2 * sizeof(float));
        ma_pcm_rb_commit_write(&p->rb, n);
        left -= n;
    }
}

// The thread of a program input. It looks for the stream of the program (pactl), records it with parec and feeds what comes into the same path as a
// device's callback. Whenever the program does not deliver (it is not playing, it is paused, parec is starting) it feeds silence by the wall clock, so
// the file keeps the time of the song. When the stream goes away it looks for it again (a new song, a new tab ...).
void set_prog_state(CaptureImpl* p, const std::string& s) { std::lock_guard<std::mutex> lk(p->prog_mu);  p->prog_state = s; }
void prog_loop(CaptureImpl* p) {
    using clk = std::chrono::steady_clock;
    const int rate = p->rate;
    const bool mix = cprog::key_is_mix(p->prog_key);
    const bool pw = cprog::server_is_pipewire();
    struct Src { int idx = -1;  cprog::Child ch;  std::string bytes;  std::vector<float> q;  size_t qo = 0; };
    std::vector<Src> src;                                      // one parec per stream (one for a mix on PipeWire)
    int64_t fed = 0;                                           // frames given so far (data and silence)
    const auto t0 = clk::now();
    auto next_look = t0;
    std::string last_why;
    const int64_t lag = rate / 16;                             // what we give trails the wall clock by this (the time parec needs to deliver)
    std::vector<float> mixbuf(2 * 1024);
    auto qframes = [](const Src& s) { return (int64_t)((s.q.size() - s.qo) / 2); };
    auto emit_to = [&](int64_t want) {                         // gives the sum of what the streams have, silence where they have nothing yet
        while (fed < want) {
            const ma_uint32 n = (ma_uint32)std::min<int64_t>(1024, want - fed);
            std::fill(mixbuf.begin(), mixbuf.begin() + 2 * (size_t)n, 0.0f);
            for (Src& s : src) {
                const int64_t k = std::min<int64_t>(n, qframes(s));
                for (int64_t i = 0; i < 2 * k; ++i) mixbuf[(size_t)i] += s.q[s.qo + (size_t)i];
                s.qo += (size_t)(2 * k);
                if (s.qo > (size_t)rate * 2) { s.q.erase(s.q.begin(), s.q.begin() + (long)s.qo);  s.qo = 0; }
            }
            process(p, mixbuf.data(), n, (ma_uint32)rate, true);
            fed += n;
        }
    };
    auto state = [&](const std::vector<cprog::SinkInput>& found) {
        if (src.empty()) return std::string("waiting for the app to play");
        if (mix) return cprog::key_label(p->prog_key) + (src.size() > 1 ? " (" + std::to_string(src.size()) + " streams)" : std::string());
        for (const cprog::SinkInput& s : found) if (s.index == src[0].idx) return cprog::label(s);
        return cprog::key_label(p->prog_key);
    };
    std::vector<cprog::SinkInput> found;
    while (!p->prog_stop.load()) {
        const auto now = clk::now();
        const int64_t expected = (int64_t)(std::chrono::duration<double>(now - t0).count() * rate);
        // look for the streams: when none is attached (a single stream stays until it ends), or all the time for a mix (a new tab comes and goes)
        if (now >= next_look && (src.empty() || mix)) {
            next_look = now + std::chrono::milliseconds(500);
            std::string text, why;
            if (!cprog::run_pactl(text, why)) { if (why != last_why) { set_prog_state(p, why);  last_why = why; } }
            else {
                found = cprog::parse_pactl(text);
                const std::vector<int> want = cprog::find_inputs(found, p->prog_key, pw);
                if (mix) for (size_t i = src.size(); i-- > 0;) {                          // a stream that is gone: stop its recorder
                    if (std::find(want.begin(), want.end(), src[i].idx) == want.end() && !(pw && !want.empty() && src.size() == 1)) { cprog::kill_child(src[i].ch);  src.erase(src.begin() + (long)i); }
                }
                bool changed = false;
                for (int idx : want) {
                    bool have = false;
                    for (const Src& s : src) have = have || s.idx == idx;
                    if (have || (pw && !src.empty())) continue;
                    Src s;  std::string e;
                    if (cprog::spawn_parec(idx, rate, s.ch, e)) { s.idx = idx;  src.push_back(std::move(s));  changed = true; }
                    else if (e != last_why) { set_prog_state(p, e);  last_why = e; }
                }
                if (changed || last_why == "waiting") { last_why = "attached";  set_prog_state(p, state(found)); }
                if (src.empty() && last_why != "waiting" && want.empty()) { set_prog_state(p, "waiting for the app to play");  last_why = "waiting"; }
            }
        }
        // take what the recorders have
        if (src.empty()) { emit_to(expected);  std::this_thread::sleep_for(std::chrono::milliseconds(10));  continue; }
        {
            fd_set rs;  FD_ZERO(&rs);
            int mx = -1;
            for (Src& s : src) { FD_SET(s.ch.out, &rs);  mx = std::max(mx, s.ch.out); }
            timeval tv{ 0, 10000 };
            select(mx + 1, &rs, nullptr, nullptr, &tv);
            for (size_t i = src.size(); i-- > 0;) {
                Src& s = src[i];
                bool eof = false;
                if (FD_ISSET(s.ch.out, &rs)) {
                    char buf[16384];
                    const ssize_t n = read(s.ch.out, buf, sizeof buf);
                    if (n > 0) s.bytes.append(buf, (size_t)n);
                    else if (n == 0) eof = true;
                }
                const size_t whole = s.bytes.size() / 8 * 8;
                if (whole) {
                    const size_t at = s.q.size();
                    s.q.resize(at + whole / 4);
                    std::memcpy(s.q.data() + at, s.bytes.data(), whole);
                    s.bytes.erase(0, whole);
                    if (qframes(s) > rate / 4) s.qo = s.q.size() - (size_t)(2 * (rate / 10));   // it runs ahead of the clock: keep the newest 100 ms
                }
                int st = 0;
                if (!eof && waitpid(s.ch.pid, &st, WNOHANG) == s.ch.pid) { s.ch.pid = -1;  eof = true; }
                if (eof) {
                    const std::string e = cprog::drain_err(s.ch);
                    cprog::kill_child(s.ch);
                    src.erase(src.begin() + (long)i);
                    set_prog_state(p, src.empty() ? (e.empty() ? std::string("waiting for the app to play") : "waiting (" + e + ")") : state(found));
                    last_why = src.empty() ? "waiting" : "attached";
                    next_look = clk::now() + std::chrono::milliseconds(300);
                }
            }
        }
        emit_to(std::max<int64_t>(fed, expected - lag));
    }
    for (Src& s : src) cprog::kill_child(s.ch);
}

// The same for PipeWire (see capture_prog.h): ONE recorder that is connected to nothing, and every second look (pw-dump) the streams of the program are
// linked to it. A new tab's stream joins by itself; the recorder sums whatever is linked. What it delivers is a WAV stream (or raw floats) on its output.
void prog_loop_pw(CaptureImpl* p) {
    using clk = std::chrono::steady_clock;
    const int rate = p->rate;
    const bool mix = cprog::key_is_mix(p->prog_key);
    static std::atomic<int> counter{0};
    const std::string rec_name = "asscap" + std::to_string((int)getpid()) + "_" + std::to_string(counter++);
    cprog::Child ch;
    std::string bytes, last_why;
    std::vector<float> q;  size_t qo = 0;
    int fmt = 0;                                               // 0 = header not read yet, 1 = float32, 2 = s16
    int64_t fed = 0;
    const auto t0 = clk::now();
    auto next_look = t0;
    const int64_t lag = rate / 16;
    std::vector<float> mixbuf(2 * 1024);
    auto emit_to = [&](int64_t want) {
        while (fed < want) {
            const ma_uint32 n = (ma_uint32)std::min<int64_t>(1024, want - fed);
            std::fill(mixbuf.begin(), mixbuf.begin() + 2 * (size_t)n, 0.0f);
            const int64_t k = std::min<int64_t>(n, (int64_t)((q.size() - qo) / 2));
            for (int64_t i = 0; i < 2 * k; ++i) mixbuf[(size_t)i] = q[qo + (size_t)i];
            qo += (size_t)(2 * k);
            if (qo > (size_t)rate * 2) { q.erase(q.begin(), q.begin() + (long)qo);  qo = 0; }
            process(p, mixbuf.data(), n, (ma_uint32)rate, true);
            fed += n;
        }
    };
    int linked_streams = 0;
    std::string shown;
    auto show = [&]() {
        if (linked_streams == 0) { if (last_why != "waiting") { set_prog_state(p, "waiting for the app to play");  last_why = "waiting"; } return; }
        const std::string s = mix ? cprog::key_label(p->prog_key) + (linked_streams > 1 ? " (" + std::to_string(linked_streams) + " streams)" : std::string()) : shown;
        if (last_why != s) { set_prog_state(p, s);  last_why = s; }
    };
    while (!p->prog_stop.load()) {
        const auto now = clk::now();
        const int64_t expected = (int64_t)(std::chrono::duration<double>(now - t0).count() * rate);
        if (ch.pid < 0) {                                      // (re)start the recorder
            std::string e;
            if (now >= next_look) {
                next_look = now + std::chrono::milliseconds(500);
                if (cprog::spawn_pw_record(rec_name, rate, ch, e)) { bytes.clear();  fmt = 0; }
                else if (e != last_why) { set_prog_state(p, e);  last_why = e; }
            }
        }
        if (ch.pid >= 0 && now >= next_look) {                 // connect the streams of the program
            next_look = now + std::chrono::milliseconds(500);
            cprog::PwDump d;  std::string why;
            if (!cprog::run_pwdump(d, why)) { if (why != last_why) { set_prog_state(p, why);  last_why = why; } }
            else {
                int rec_node = -1;
                for (const auto& nn : d.nodes) if (nn.first == rec_name) rec_node = nn.second;
                int n_linked = 0;
                if (rec_node >= 0) {
                    const std::vector<int> want = cprog::find_inputs(d.streams, p->prog_key, false);
                    for (int idx : want) {
                        if (cprog::pw_connect(d, idx, rec_node) > 0) {
                            ++n_linked;
                            if (!mix) for (const cprog::SinkInput& s : d.streams) if (s.index == idx) shown = cprog::label(s);
                        }
                    }
                }
                linked_streams = n_linked;
                show();
            }
        }
        if (ch.pid < 0) { emit_to(expected);  std::this_thread::sleep_for(std::chrono::milliseconds(10));  continue; }
        bool eof = false;
        {
            fd_set rs;  FD_ZERO(&rs);  FD_SET(ch.out, &rs);
            timeval tv{ 0, 10000 };
            if (select(ch.out + 1, &rs, nullptr, nullptr, &tv) > 0) {
                char buf[16384];
                const ssize_t n = read(ch.out, buf, sizeof buf);
                if (n > 0) bytes.append(buf, (size_t)n);
                else if (n == 0) eof = true;
            }
        }
        if (fmt == 0 && bytes.size() >= 12) {                  // a WAV header first (or raw floats)
            if (bytes.compare(0, 4, "RIFF") != 0) fmt = 1;
            else {
                size_t i = 12;
                int bits = 32, tag = 3;
                bool found = false;
                while (i + 8 <= bytes.size()) {
                    uint32_t sz;  std::memcpy(&sz, &bytes[i + 4], 4);
                    if (bytes.compare(i, 4, "fmt ") == 0 && i + 8 + 16 <= bytes.size()) {
                        uint16_t tg, bt;  std::memcpy(&tg, &bytes[i + 8], 2);  std::memcpy(&bt, &bytes[i + 8 + 14], 2);
                        tag = tg;  bits = bt;
                    }
                    if (bytes.compare(i, 4, "data") == 0) { bytes.erase(0, i + 8);  found = true;  break; }
                    i += 8 + (size_t)sz + (sz & 1);
                }
                if (found) fmt = (tag == 3 && bits == 32) ? 1 : (bits == 16 ? 2 : 1);
            }
        }
        if (fmt != 0) {
            const size_t fs = fmt == 1 ? 8 : 4;
            const size_t whole = bytes.size() / fs * fs;
            if (whole) {
                const size_t at = q.size();
                q.resize(at + whole / (fmt == 1 ? 4 : 2));
                if (fmt == 1) std::memcpy(q.data() + at, bytes.data(), whole);
                else for (size_t i = 0; i < whole / 2; ++i) { int16_t v;  std::memcpy(&v, &bytes[i * 2], 2);  q[at + i] = (float)v / 32768.0f; }
                bytes.erase(0, whole);
                if ((q.size() - qo) / 2 > (size_t)rate / 4) qo = q.size() - (size_t)(2 * (rate / 10));     // ahead of the clock: keep the newest 100 ms
            }
        }
        int st = 0;
        if (!eof && waitpid(ch.pid, &st, WNOHANG) == ch.pid) { ch.pid = -1;  eof = true; }
        if (eof) {
            const std::string e = cprog::drain_err(ch);
            cprog::kill_child(ch);
            linked_streams = 0;
            set_prog_state(p, e.empty() ? std::string("waiting for the app to play") : "waiting (" + e + ")");
            last_why = "waiting";
            next_look = clk::now() + std::chrono::milliseconds(500);
        }
        emit_to(std::max<int64_t>(fed, expected - lag));
    }
    cprog::kill_child(ch);
}

// Takes what the callback queued and writes it (16 / 24-bit or float) until told to stop, then writes what is left.
void writer_loop(CaptureImpl* p) {
    std::vector<unsigned char> s24;
    for (;;) {
        const bool stopping = p->stop_writer.load();
        bool any = false;
        for (;;) {
            ma_uint32 n = 4096;
            void* src = nullptr;
            if (ma_pcm_rb_acquire_read(&p->rb, &n, &src) != MA_SUCCESS || n == 0) break;
            const void* out = src;                                   // 32-bit float goes to the file as it is
            if (p->format != 2) {
                const ma_format f = p->format == 0 ? ma_format_s16 : ma_format_s24;
                s24.resize((size_t)n * 2 * (p->format == 0 ? 2 : 3));
                ma_convert_pcm_frames_format(s24.data(), f, src, ma_format_f32, n, 2, p->format == 0 ? ma_dither_mode_triangle : ma_dither_mode_none);
                out = s24.data();
            }
            ma_uint64 done = 0;
            if (ma_encoder_write_pcm_frames(&p->enc, out, n, &done) != MA_SUCCESS || done != n) p->write_failed = true;
            p->written += (int64_t)done;
            ma_pcm_rb_commit_read(&p->rb, n);
            any = true;
        }
        if (stopping && !any) break;                // told to stop and nothing is left
        if (!any) std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
}
}

AudioCapture::AudioCapture() : p_(new CaptureImpl) {}
AudioCapture::~AudioCapture() { close(); }
bool AudioCapture::is_open() const { return p_->dev_ok; }
void AudioCapture::set_gain(float factor) { p_->gain.store(std::clamp(factor, 0.0f, 100.0f), std::memory_order_relaxed); }
float AudioCapture::gain() const { return p_->gain.load(std::memory_order_relaxed); }
bool AudioCapture::is_virtual() const { return p_->dev_ok && p_->virt; }
bool AudioCapture::is_program() const { return p_->dev_ok && p_->prog; }
std::string AudioCapture::program_state() const { std::lock_guard<std::mutex> lk(p_->prog_mu);  return p_->prog_state; }
void AudioCapture::feed(const float* x, uint32_t frames, bool record) {
    CaptureImpl* p = p_.get();
    p->in_feed.fetch_add(1);
    if (p->virt_live.load()) process(p, x, frames, (ma_uint32)p->rate, record);
    p->in_feed.fetch_sub(1);
}
bool AudioCapture::recording() const { return p_->rec.load(); }
int64_t AudioCapture::frames_written() const { return p_->written.load(); }
int64_t AudioCapture::frames_dropped() const { return p_->dropped.load(); }
bool AudioCapture::monitor_read(float* out, uint32_t n) {
    CaptureImpl* p = p_.get();
    if (p->virt || p->prog || !p->dev_ok || n == 0 || n > CaptureImpl::MON_RING / 4) return false;
    const bool was_idle = p->mon_idle.exchange(0, std::memory_order_relaxed) >= 400;      // (the device callback fills the ring from now on)
    const uint32_t w = p->mon_w.load(std::memory_order_acquire), burst = p->mon_burst.load(std::memory_order_relaxed);
    if (was_idle) { p->mon_rd = w;  p->mon_primed = false;  return false; }
    uint32_t avail = w - p->mon_rd;
    if (avail > CaptureImpl::MON_RING - 2 * n || avail > n + 3 * burst + 512) { p->mon_rd = w - (n + burst);  avail = n + burst; }       // too far behind: catch up
    if (!p->mon_primed) { if (avail < n + burst) return false;  p->mon_primed = true; }                                                 // wait for a small reserve
    if (avail < n) { p->mon_primed = false;  return false; }
    for (uint32_t i = 0; i < n; ++i, ++p->mon_rd) {
        out[2 * i]     = p->mon_l[p->mon_rd & (CaptureImpl::MON_RING - 1)].load(std::memory_order_relaxed);
        out[2 * i + 1] = p->mon_r[p->mon_rd & (CaptureImpl::MON_RING - 1)].load(std::memory_order_relaxed);
    }
    return true;
}
void AudioCapture::tap_feed(const float* interleaved, uint32_t frames) { tap_write(p_.get(), interleaved, frames); }

void AudioCapture::tap_get(float* left, float* right, int n) {
    n = std::clamp(n, 1, 8192);
    p_->tap_idle.store(0, std::memory_order_relaxed);
    const uint32_t w = p_->tap_w.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i) {
        const uint32_t k = (w - (uint32_t)n + (uint32_t)i) & (CaptureImpl::TAP_RING - 1);
        left[i] = p_->tap_l[k].load(std::memory_order_relaxed);  right[i] = p_->tap_r[k].load(std::memory_order_relaxed);
    }
}

int AudioCapture::tap_since(uint32_t& cursor, float* left, float* right, int maxn, bool& gap) {
    p_->tap_idle.store(0, std::memory_order_relaxed);
    const uint32_t w = p_->tap_w.load(std::memory_order_acquire);
    gap = false;
    if (cursor == 0xFFFFFFFFu) { cursor = w;  return 0; }
    if ((uint32_t)(w - cursor) > CaptureImpl::TAP_RING - 256) { cursor = w;  gap = true;  return 0; }   // too long since the last call: the ring was overwritten
    int n = 0;
    for (; cursor != w && n < maxn; ++cursor, ++n) {
        const uint32_t k = cursor & (CaptureImpl::TAP_RING - 1);
        left[n] = p_->tap_l[k].load(std::memory_order_relaxed);  right[n] = p_->tap_r[k].load(std::memory_order_relaxed);
    }
    return n;
}

float AudioCapture::peak(int side) const { return p_->peak[side & 1].load(); }
std::string AudioCapture::info() const { return p_->info; }
double AudioCapture::input_latency_ms() const { return p_->latency_ms; }
std::string AudioCapture::device_name() const { return p_->name; }

bool AudioCapture::open(int dev, int sample_rate, std::string& err) {
    close();
    ma_device_id id;
    bool use_id = false;
    {
        std::lock_guard<std::mutex> lk(g_ctx_mutex);
        if (!ensure_context()) { err = "No sound system could be started for input";  return false; }
        if (dev >= 0) {
            if (dev >= (int)ctx().ids.size()) {                       // the list was never read, or the device is gone
                err = "That input is not in the list (press refresh)";  return false;
            }
            id = ctx().ids[(size_t)dev];  use_id = true;
        }
    }
    CaptureImpl& p = *p_;
    p.rate = std::clamp(sample_rate, 8000, 192000);
    ma_device_config cfg = ma_device_config_init(ma_device_type_capture);
    cfg.capture.format   = ma_format_f32;
    cfg.capture.channels = 2;                                         // a mono microphone is copied to both sides
    cfg.capture.pDeviceID = use_id ? &id : nullptr;
    cfg.sampleRate       = (ma_uint32)p.rate;
    cfg.dataCallback     = on_data;
    cfg.pUserData        = &p;
    cfg.periodSizeInFrames = 256;                                     // small, so the level meter and the start of a take are quick
    {
        std::lock_guard<std::mutex> lk(g_ctx_mutex);
        if (ma_device_init(&ctx().ctx, &cfg, &p.dev) != MA_SUCCESS) { err = "Could not open this input (in use by another program, or no access)";  return false; }
    }
    p.dev_ok = true;
    if (ma_pcm_rb_init(ma_format_f32, 2, (ma_uint32)p.rate * 4, nullptr, nullptr, &p.rb) != MA_SUCCESS) {      // four seconds of slack for the disk
        err = "Out of memory";  close();  return false;
    }
    p.rb_ok = true;
    p.name = p.dev.capture.name;
    const double buf = (double)p.dev.capture.internalPeriodSizeInFrames * p.dev.capture.internalPeriods;
    p.latency_ms = 1000.0 * buf / std::max<ma_uint32>(1, p.dev.capture.internalSampleRate);
    {
        char b[200];
        std::snprintf(b, sizeof b, "%s, %u x %u frames at %u Hz, %u channel%s", ma_get_backend_name(p.dev.pContext->backend),
                      (unsigned)p.dev.capture.internalPeriods, (unsigned)p.dev.capture.internalPeriodSizeInFrames,
                      (unsigned)p.dev.capture.internalSampleRate, (unsigned)p.dev.capture.internalChannels, p.dev.capture.internalChannels == 1 ? " (mono)" : "s");
        p.info = b;
    }
    if (ma_device_start(&p.dev) != MA_SUCCESS) { err = "Could not start this input";  close();  return false; }
    return true;
}

bool AudioCapture::open_virtual(int sample_rate, std::string& err) {
    close();
    CaptureImpl& p = *p_;
    p.rate = std::clamp(sample_rate, 8000, 192000);
    if (ma_pcm_rb_init(ma_format_f32, 2, (ma_uint32)p.rate * 4, nullptr, nullptr, &p.rb) != MA_SUCCESS) { err = "Out of memory";  return false; }
    p.rb_ok = true;
    p.virt = true;  p.dev_ok = true;
    p.name = "Program output (bounce)";  p.latency_ms = 0.0;
    p.info = "the program's own output, after the master volume and the limiter";
    p.virt_live = true;
    return true;
}

bool AudioCapture::open_program(const std::string& key, int sample_rate, std::string& err) {
    close();
    std::string text, why;
    if (!cprog::run_pactl(text, why)) { err = why;  return false; }
    const bool pw = cprog::server_is_pipewire();
    if (pw ? !cprog::pw_tools_present() : !cprog::in_path("parec")) { err = pw ? cprog::PW_NEEDS : "Needs the tool \"parec\" (Debian / Ubuntu / Fedora: package pulseaudio-utils; Arch / CachyOS: libpulse)";  return false; }
    CaptureImpl& p = *p_;
    p.rate = std::clamp(sample_rate, 8000, 192000);
    if (ma_pcm_rb_init(ma_format_f32, 2, (ma_uint32)p.rate * 4, nullptr, nullptr, &p.rb) != MA_SUCCESS) { err = "Out of memory";  return false; }
    p.rb_ok = true;
    p.prog = true;  p.dev_ok = true;  p.prog_key = key;
    p.name = "App: " + cprog::key_label(key);
    p.latency_ms = 30.0;                                              // parec asks for 20 ms; the server adds a little
    p.info = cprog::key_is_mix(key) ? (pw ? "PipeWire (pw-record + pw-link), the sound of this app, all its streams mixed" : "PulseAudio interface (parec), the sound of this app, all its streams mixed") : (pw ? "PipeWire (pw-record + pw-link), the sound of this app only" : "PulseAudio interface (parec), the sound of this app only");
    set_prog_state(&p, "waiting for the app to play");
    p.prog_stop = false;
    p.prog_thr = std::thread(pw ? prog_loop_pw : prog_loop, &p);
    return true;
}

bool AudioCapture::start_file(const std::string& path, std::string& err, int format) {
    CaptureImpl& p = *p_;
    if (!p.dev_ok) { err = "No input is open";  return false; }
    if (p.rec.load()) { err = "Already recording";  return false; }
    ma_encoder_config ec = ma_encoder_config_init(ma_encoding_format_wav, format == 0 ? ma_format_s16 : format == 2 ? ma_format_f32 : ma_format_s24, 2, (ma_uint32)p.rate);
    p.format = std::clamp(format, 0, 2);
    if (ma_encoder_init_file(path.c_str(), &ec, &p.enc) != MA_SUCCESS) { err = "Could not create the file (folder missing, or no permission)";  return false; }
    p.enc_ok = true;
    ma_pcm_rb_reset(&p.rb);
    p.written = 0;  p.dropped = 0;  p.write_failed = false;  p.stop_writer = false;
    p.writer = std::thread(writer_loop, &p);
    p.rec = true;                                                     // the audio callback starts queueing now
    return true;
}

int64_t AudioCapture::stop_file(bool* ok) {
    CaptureImpl& p = *p_;
    if (ok) *ok = true;
    if (!p.enc_ok) return 0;
    p.rec = false;
    p.stop_writer = true;
    if (p.writer.joinable()) p.writer.join();                         // writes what is still queued
    ma_encoder_uninit(&p.enc);                                        // fixes the length in the header
    p.enc_ok = false;
    if (ok) *ok = !p.write_failed.load();
    return p.written.load();
}

void AudioCapture::close() {
    CaptureImpl& p = *p_;
    if (p.enc_ok) stop_file();
    if (p.virt) { p.virt_live = false;  while (p.in_feed.load() > 0) std::this_thread::yield();  p.virt = false;  p.dev_ok = false; }   // (the audio callback is out of feed() before the buffer goes)
    else if (p.prog) { p.prog_stop = true;  if (p.prog_thr.joinable()) p.prog_thr.join();  p.prog = false;  p.dev_ok = false; }
    else if (p.dev_ok) { ma_device_uninit(&p.dev);  p.dev_ok = false; }
    if (p.rb_ok)  { ma_pcm_rb_uninit(&p.rb);   p.rb_ok = false; }
    p.peak[0] = p.peak[1] = 0.0f;
}
