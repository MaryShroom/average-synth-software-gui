// CLAP effect hosting, see clap_host.h.
#include "clap_host.h"

#include <clap/clap.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <cerrno>
#include <sstream>
#include <string>
#include <atomic>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <map>
#include <mutex>
#include <poll.h>
#include <sys/stat.h>
#include <thread>
#ifdef ASS_HAVE_X11
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#endif

namespace {

// ASS_CLAP_DEBUG=1 in the environment: what the plugins tell the host and what the host sends is written to stderr (to find out why a plugin's parameters do not follow)
static bool dbg() { static const bool d = std::getenv("ASS_CLAP_DEBUG") != nullptr;  return d; }

std::thread::id g_main_tid;                         // the GUI thread: set by the first call of a GUI-side function
thread_local bool t_in_audio = false;
void note_main_thread() { static std::once_flag f;  std::call_once(f, [] { g_main_tid = std::this_thread::get_id(); }); }

// ---- the shared libraries (one per file, shared by its instances) ----
struct Lib { void* h = nullptr;  const clap_plugin_entry_t* entry = nullptr;  int refs = 0; };
std::mutex g_lib_mutex;
std::map<std::string, Lib> g_libs;

const clap_plugin_entry_t* lib_open(const std::string& path, std::string& err) {
    std::lock_guard<std::mutex> l(g_lib_mutex);
    auto it = g_libs.find(path);
    if (it != g_libs.end()) { ++it->second.refs;  return it->second.entry; }
    void* h = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) { const char* e = dlerror();  err = std::string("cannot load: ") + (e ? e : "?");  return nullptr; }
    const clap_plugin_entry_t* e = (const clap_plugin_entry_t*)dlsym(h, "clap_entry");
    if (!e) { dlclose(h);  err = "not a CLAP plugin (no clap_entry)";  return nullptr; }
    if (!clap_version_is_compatible(e->clap_version)) { dlclose(h);  err = "a CLAP version this program does not support";  return nullptr; }
    if (!e->init(path.c_str())) { dlclose(h);  err = "the plugin's init failed";  return nullptr; }
    Lib lb;  lb.h = h;  lb.entry = e;  lb.refs = 1;
    g_libs[path] = lb;
    return e;
}
void lib_close(const std::string& path) {
    std::lock_guard<std::mutex> l(g_lib_mutex);
    auto it = g_libs.find(path);
    if (it == g_libs.end()) return;
    if (--it->second.refs > 0) return;
    it->second.entry->deinit();
    dlclose(it->second.h);
    g_libs.erase(it);
}

bool has_feature(const clap_plugin_descriptor_t* d, const char* f) {
    if (!d->features) return false;
    for (const char* const* p = d->features; *p; ++p) if (std::strcmp(*p, f) == 0) return true;
    return false;
}

// ---- the events handed to a plugin in one block ----
struct EvIn { std::vector<clap_event_param_value_t> pv; };
uint32_t ev_size(const clap_input_events_t* l) { return (uint32_t)((EvIn*)l->ctx)->pv.size(); }
const clap_event_header_t* ev_get(const clap_input_events_t* l, uint32_t i) { EvIn* e = (EvIn*)l->ctx;  return i < e->pv.size() ? &e->pv[i].header : nullptr; }

// ---- state streams ----
int64_t os_write(const clap_ostream_t* s, const void* buf, uint64_t size) {
    std::vector<uint8_t>* v = (std::vector<uint8_t>*)s->ctx;
    const uint8_t* b = (const uint8_t*)buf;
    v->insert(v->end(), b, b + size);
    return (int64_t)size;
}
struct InCtx { const uint8_t* p;  size_t n, pos; };
int64_t is_read(const clap_istream_t* s, void* buf, uint64_t size) {
    InCtx* c = (InCtx*)s->ctx;
    const size_t n = std::min<size_t>((size_t)size, c->n - c->pos);
    if (n) std::memcpy(buf, c->p + c->pos, n);
    c->pos += n;
    return (int64_t)n;
}

}  // namespace

// ============================================================================
class ClapFx {
public:
    ClapFx() = default;
    ~ClapFx();
    ClapFx(const ClapFx&) = delete;
    ClapFx& operator=(const ClapFx&) = delete;

    bool create(const std::string& path_, const std::string& id_, std::string& err);
    bool activate(double rate, std::string& err);
    void deactivate();
    bool process(const float* in, float* out, int frames, double bpm, bool playing, double beats, const float* sidechain = nullptr);
    void flush(int frames, double bpm);                            // audio thread: while the aux is idle, a block of silence lets the plugin act on a change
    std::vector<float> sil;                            // silence in / scratch out for it (2 * max_frames each)
    std::vector<uint8_t> save_state();
    bool load_state(const std::vector<uint8_t>& v);
    void read_params();
    void poll();
    // the plugin's own window (floating, X11)
    bool gui_open(std::string& err);
    void gui_close();
    bool gui_possible();
    void run_timers_and_fds();

    clap_host_t host{};
    const clap_plugin_t* plug = nullptr;
    std::string path, id, name, vendor;
    const clap_plugin_params_t* pext = nullptr;
    const clap_plugin_state_t* sext = nullptr;
    const clap_plugin_latency_t* lext = nullptr;
    const clap_plugin_tail_t* text = nullptr;
    const clap_plugin_gui_t* gext = nullptr;
    const clap_plugin_timer_support_t* tmext = nullptr;
    const clap_plugin_posix_fd_support_t* fdext = nullptr;
    bool gui_created = false, gui_shown = false;
    std::atomic<bool> gui_embedded{false};              // the plugin only has an embedded window: it is drawn into one this program makes (X11)
    std::atomic<uint32_t> req_w{0}, req_h{0};           // a size the plugin asks for (embedded)
#ifdef ASS_HAVE_X11
    Display* xdpy = nullptr;  unsigned long xwin = 0;  unsigned long xdel = 0;  uint32_t xw = 0, xh = 0;  bool xcan_resize = false;
#endif
    void x_close_container();
    void x_events();
    std::atomic<bool> gui_live{false};                  // the window is open: the audio thread keeps running blocks so the plugin can report what is changed in it
    std::atomic<bool> gui_closed_req{false}, gui_closed_destroyed{false}, gui_show_req{false}, gui_hide_req{false}, flush_req{false};
    struct Timer { clap_id id;  uint32_t period;  int64_t due; };
    struct Fd { int fd;  uint32_t flags; };
    std::vector<Timer> timers;  std::vector<Fd> fds;  clap_id next_timer = 1;
    std::mutex reg_mutex;                              // timers and fds (a plugin may register from its own thread)
    std::vector<ClapParamInfo> params;
    std::vector<clap_param_info_t> raw;
    std::unique_ptr<std::atomic<double>[]> val;        // the parameter values (what the GUI shows and the audio thread sends)
    std::unique_ptr<std::atomic<bool>[]> dirty;        // changed by the GUI, to be sent to the plugin with the next block
    std::unique_ptr<std::atomic<double>[]> out_val;    // a value the plugin reported by itself (an output event), for the GUI to take over
    std::unique_ptr<std::atomic<bool>[]> out_flag;
    std::atomic<int64_t> refresh_until{0};             // ms (steady clock): until then the parameters (names, ranges, values) are read again every frame, because a change of one parameter can change the others
    size_t nparams = 0;
    std::vector<std::string> text_cache;               // the formatted value of each parameter, with the value it was made for
    std::vector<double> text_for;
    double rate = 0.0;
    uint32_t max_frames = 4096;
    bool active = false, processing = false;
    std::atomic<bool> restart_req{false}, reset_req{false}, cb_req{false}, rescan_req{false}, lat_req{false}, resize_req{false};
    uint32_t latency = 0;
    int64_t lat_next = 0, restart_at = 0;
    int64_t steady = 0;
    int fails = 0;
    // audio ports
    struct Port { int ch = 0;  std::vector<std::vector<float>> data;  std::vector<float*> ptr; };
    std::vector<Port> ins, outs;
    std::vector<clap_audio_buffer_t> in_bufs, out_bufs;
    EvIn evin;
};

namespace {
// the host extensions
void h_log(const clap_host_t* h, clap_log_severity sev, const char* msg) {
    const ClapFx* f = h ? (const ClapFx*)h->host_data : nullptr;
    if (sev >= CLAP_LOG_WARNING) std::fprintf(stderr, "[clap %s] %s\n", f ? f->name.c_str() : "?", msg ? msg : "");
}
bool h_is_main(const clap_host_t*) { return std::this_thread::get_id() == g_main_tid; }
bool h_is_audio(const clap_host_t*) { return t_in_audio; }
void h_p_rescan(const clap_host_t* h, clap_param_rescan_flags fl) {
    if (dbg()) std::fprintf(stderr, "[clap-debug] plugin asks rescan flags=0x%x (%s thread)\n", (unsigned)fl, t_in_audio ? "audio" : "other");
    if (h) ((ClapFx*)h->host_data)->rescan_req = true;
}
void h_p_clear(const clap_host_t*, clap_id, clap_param_clear_flags) {}
void h_p_flush(const clap_host_t* h) { if (dbg()) std::fprintf(stderr, "[clap-debug] plugin asks flush (%s thread)\n", t_in_audio ? "audio" : "other");  if (h) ((ClapFx*)h->host_data)->flush_req = true; }       // (the plugin's window changed something: a block runs even while idle)
void h_lat_changed(const clap_host_t* h) { if (h) ((ClapFx*)h->host_data)->lat_req = true; }
void h_state_dirty(const clap_host_t*) {}
void h_tail_changed(const clap_host_t*) {}
const clap_host_log_t k_log = { h_log };
const clap_host_thread_check_t k_thr = { h_is_main, h_is_audio };
const clap_host_params_t k_par = { h_p_rescan, h_p_clear, h_p_flush };
const clap_host_latency_t k_lat = { h_lat_changed };
const clap_host_state_t k_st = { h_state_dirty };
const clap_host_tail_t k_tail = { h_tail_changed };
// the plugin's window
void h_g_hints(const clap_host_t*) {}
bool h_g_resize(const clap_host_t* h, uint32_t w, uint32_t hh) {                       // (floating windows size themselves)
    if (!h) return false;
    ClapFx* f = (ClapFx*)h->host_data;
    if (!f->gui_embedded.load()) return false;
    f->req_w = w;  f->req_h = hh;  return true;
}
bool h_g_show(const clap_host_t* h) { if (dbg()) std::fprintf(stderr, "[clap-debug] plugin asks to show its window\n");  if (h) ((ClapFx*)h->host_data)->gui_show_req = true;  return true; }
bool h_g_hide(const clap_host_t* h) { if (dbg()) std::fprintf(stderr, "[clap-debug] plugin asks to hide its window\n");  if (h) ((ClapFx*)h->host_data)->gui_hide_req = true;  return true; }
void h_g_closed(const clap_host_t* h, bool was_destroyed) {
    if (dbg()) std::fprintf(stderr, "[clap-debug] window closed (destroyed=%d)\n", (int)was_destroyed);
    if (!h) return;
    ClapFx* f = (ClapFx*)h->host_data;
    f->gui_closed_destroyed = was_destroyed;  f->gui_closed_req = true;
}
const clap_host_gui_t k_gui = { h_g_hints, h_g_resize, h_g_show, h_g_hide, h_g_closed };
bool h_t_reg(const clap_host_t* h, uint32_t period_ms, clap_id* id) {
    if (!h || !id) return false;
    ClapFx* f = (ClapFx*)h->host_data;
    std::lock_guard<std::mutex> l(f->reg_mutex);
    *id = f->next_timer++;
    f->timers.push_back({ *id, std::max<uint32_t>(period_ms, 10), 0 });
    if (dbg()) std::fprintf(stderr, "[clap-debug] timer %u every %u ms\n", (unsigned)*id, (unsigned)period_ms);
    return true;
}
bool h_t_unreg(const clap_host_t* h, clap_id id) {
    if (!h) return false;
    ClapFx* f = (ClapFx*)h->host_data;
    std::lock_guard<std::mutex> l(f->reg_mutex);
    for (size_t i = 0; i < f->timers.size(); ++i) if (f->timers[i].id == id) { f->timers.erase(f->timers.begin() + (long)i);  return true; }
    return false;
}
const clap_host_timer_support_t k_timer = { h_t_reg, h_t_unreg };
bool h_fd_reg(const clap_host_t* h, int fd, clap_posix_fd_flags_t fl) {
    if (!h || fd < 0) return false;
    ClapFx* f = (ClapFx*)h->host_data;
    std::lock_guard<std::mutex> l(f->reg_mutex);
    for (auto& e : f->fds) if (e.fd == fd) { e.flags = fl;  return true; }
    f->fds.push_back({ fd, (uint32_t)fl });
    if (dbg()) std::fprintf(stderr, "[clap-debug] fd %d registered (flags %u)\n", fd, (unsigned)fl);
    return true;
}
bool h_fd_mod(const clap_host_t* h, int fd, clap_posix_fd_flags_t fl) {
    if (!h) return false;
    ClapFx* f = (ClapFx*)h->host_data;
    std::lock_guard<std::mutex> l(f->reg_mutex);
    for (auto& e : f->fds) if (e.fd == fd) { e.flags = fl;  return true; }
    return false;
}
bool h_fd_unreg(const clap_host_t* h, int fd) {
    if (!h) return false;
    ClapFx* f = (ClapFx*)h->host_data;
    std::lock_guard<std::mutex> l(f->reg_mutex);
    for (size_t i = 0; i < f->fds.size(); ++i) if (f->fds[i].fd == fd) { f->fds.erase(f->fds.begin() + (long)i);  return true; }
    return false;
}
const clap_host_posix_fd_support_t k_fd = { h_fd_reg, h_fd_mod, h_fd_unreg };
const void* h_get_ext(const clap_host_t*, const char* id) {
    if (!id) return nullptr;
    if (!std::strcmp(id, CLAP_EXT_LOG)) return &k_log;
    if (!std::strcmp(id, CLAP_EXT_THREAD_CHECK)) return &k_thr;
    if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &k_par;
    if (!std::strcmp(id, CLAP_EXT_LATENCY)) return &k_lat;
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &k_st;
    if (!std::strcmp(id, CLAP_EXT_TAIL)) return &k_tail;
    if (!std::strcmp(id, CLAP_EXT_GUI)) return &k_gui;
    if (!std::strcmp(id, CLAP_EXT_TIMER_SUPPORT)) return &k_timer;
    if (!std::strcmp(id, CLAP_EXT_POSIX_FD_SUPPORT)) return &k_fd;
    return nullptr;
}
void h_req_restart(const clap_host_t* h) { if (dbg()) std::fprintf(stderr, "[clap-debug] plugin asks restart\n");  if (h) ((ClapFx*)h->host_data)->restart_req = true; }
void h_req_process(const clap_host_t*) {}
void h_req_callback(const clap_host_t* h) { if (dbg()) std::fprintf(stderr, "[clap-debug] plugin asks on_main_thread\n");  if (h) ((ClapFx*)h->host_data)->cb_req = true; }
}  // namespace

static int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// What the plugin reports back while it processes: the values it changed itself (Surge sets the other parameters when its effect type changes).
static bool ev_push(const clap_output_events_t* l, const clap_event_header_t* h) {
    ClapFx* f = l ? (ClapFx*)l->ctx : nullptr;
    if (dbg() && h) std::fprintf(stderr, "[clap-debug] output event type=%u\n", (unsigned)h->type);
    if (!f || !h || h->space_id != CLAP_CORE_EVENT_SPACE_ID || h->type != CLAP_EVENT_PARAM_VALUE) return true;
    const clap_event_param_value_t* e = (const clap_event_param_value_t*)h;
    if (dbg()) std::fprintf(stderr, "[clap-debug]   param %u = %g\n", (unsigned)e->param_id, e->value);
    for (size_t i = 0; i < f->nparams; ++i) if (f->raw[i].id == e->param_id) { f->out_val[i] = e->value;  f->out_flag[i] = true;  f->refresh_until = now_ms() + 600;  break; }
    return true;
}

bool ClapFx::create(const std::string& path_, const std::string& id_, std::string& err) {
    note_main_thread();
    path = path_;  id = id_;
    const clap_plugin_entry_t* e = lib_open(path, err);
    if (!e) return false;
    const clap_plugin_factory_t* fac = (const clap_plugin_factory_t*)e->get_factory(CLAP_PLUGIN_FACTORY_ID);
    if (!fac) { err = "the file has no plugin factory";  lib_close(path);  return false; }
    host.clap_version = CLAP_VERSION;  host.host_data = this;
    host.name = "Average Synth Software";  host.vendor = "Average Synth Software";  host.url = "";  host.version = "1";
    host.get_extension = h_get_ext;  host.request_restart = h_req_restart;  host.request_process = h_req_process;  host.request_callback = h_req_callback;
    plug = fac->create_plugin(fac, &host, id.c_str());
    if (!plug) { err = "the plugin \"" + id + "\" is not in the file";  lib_close(path);  return false; }
    if (!plug->init(plug)) { err = "the plugin's init failed";  plug->destroy(plug);  plug = nullptr;  lib_close(path);  return false; }
    if (plug->desc) { name = plug->desc->name ? plug->desc->name : id;  vendor = plug->desc->vendor ? plug->desc->vendor : ""; }
    pext = (const clap_plugin_params_t*)plug->get_extension(plug, CLAP_EXT_PARAMS);
    sext = (const clap_plugin_state_t*)plug->get_extension(plug, CLAP_EXT_STATE);
    lext = (const clap_plugin_latency_t*)plug->get_extension(plug, CLAP_EXT_LATENCY);
    text = (const clap_plugin_tail_t*)plug->get_extension(plug, CLAP_EXT_TAIL);
    gext = (const clap_plugin_gui_t*)plug->get_extension(plug, CLAP_EXT_GUI);
    tmext = (const clap_plugin_timer_support_t*)plug->get_extension(plug, CLAP_EXT_TIMER_SUPPORT);
    fdext = (const clap_plugin_posix_fd_support_t*)plug->get_extension(plug, CLAP_EXT_POSIX_FD_SUPPORT);
    if (dbg()) std::fprintf(stderr, "[clap-debug] \"%s\": params=%d state=%d latency=%d tail=%d\n", name.c_str(), pext != nullptr, sext != nullptr, lext != nullptr, text != nullptr);
    if (dbg()) {
        std::fprintf(stderr, "[clap-debug] window: gui=%d timer=%d fd=%d", gext != nullptr, tmext != nullptr, fdext != nullptr);
        if (gext && gext->is_api_supported) std::fprintf(stderr, "  x11-floating=%d x11-embedded=%d wayland-floating=%d wayland-embedded=%d",
            (int)gext->is_api_supported(plug, CLAP_WINDOW_API_X11, true), (int)gext->is_api_supported(plug, CLAP_WINDOW_API_X11, false),
            (int)gext->is_api_supported(plug, CLAP_WINDOW_API_WAYLAND, true), (int)gext->is_api_supported(plug, CLAP_WINDOW_API_WAYLAND, false));
        std::fprintf(stderr, "\n");
    }
    // the audio ports: an effect needs an input and an output
    const clap_plugin_audio_ports_t* ap = (const clap_plugin_audio_ports_t*)plug->get_extension(plug, CLAP_EXT_AUDIO_PORTS);
    if (!ap || ap->count(plug, true) == 0 || ap->count(plug, false) == 0) {
        err = "this plugin has no audio input and output (it is not an effect)";
        plug->destroy(plug);  plug = nullptr;  lib_close(path);  return false;
    }
    for (int in = 1; in >= 0; --in) {
        const uint32_t n = std::min<uint32_t>(ap->count(plug, in != 0), 8);
        for (uint32_t i = 0; i < n; ++i) {
            clap_audio_port_info_t pi;  std::memset(&pi, 0, sizeof pi);
            Port p;
            if (ap->get(plug, i, in != 0, &pi)) p.ch = (int)std::clamp<uint32_t>(pi.channel_count, 1, 8); else p.ch = 2;
            (in ? ins : outs).push_back(std::move(p));
        }
    }
    read_params();
    return true;
}

void ClapFx::read_params() {
    if (!pext) return;
    const uint32_t n = pext->count(plug);
    if (nparams == 0) {
        nparams = n;
        val.reset(new std::atomic<double>[n ? n : 1]);  dirty.reset(new std::atomic<bool>[n ? n : 1]);
        out_val.reset(new std::atomic<double>[n ? n : 1]);  out_flag.reset(new std::atomic<bool>[n ? n : 1]);
        for (size_t i = 0; i < n; ++i) { val[i] = 0.0;  dirty[i] = false;  out_val[i] = 0.0;  out_flag[i] = false; }
        raw.assign(n, clap_param_info_t{});  params.assign(n, ClapParamInfo{});
        text_cache.assign(n, std::string());  text_for.assign(n, 1e300);
    }
    if (n != nparams) {                                 // a different number of parameters (an effect type with more or fewer): clap_poll makes the lists again, with the audio side locked
        if (dbg()) std::fprintf(stderr, "[clap-debug] parameter count %zu -> %u\n", nparams, n);
        resize_req = true;
        return;
    }
    for (size_t i = 0; i < n; ++i) {
        clap_param_info_t& r = raw[i];  std::memset(&r, 0, sizeof r);
        if (!pext->get_info(plug, (uint32_t)i, &r)) continue;
        ClapParamInfo& p = params[i];
        p.id = r.id;  p.name = r.name;  p.module = r.module;  p.min = r.min_value;  p.max = r.max_value;  p.def = r.default_value;
        p.stepped = (r.flags & CLAP_PARAM_IS_STEPPED) != 0;  p.hidden = (r.flags & CLAP_PARAM_IS_HIDDEN) != 0;
        p.readonly = (r.flags & CLAP_PARAM_IS_READONLY) != 0;  p.enumerated = (r.flags & CLAP_PARAM_IS_ENUM) != 0;
        double v = r.default_value;
        if (pext->get_value(plug, r.id, &v)) { if (!dirty[i].load()) val[i] = v; } else if (!dirty[i].load()) val[i] = v;
        text_for[i] = 1e300;
    }
}

bool ClapFx::activate(double r, std::string& err) {
    if (active) deactivate();
    max_frames = 4096;
    if (!plug->activate(plug, r, 1, max_frames)) { err = "the plugin refused to start at this sample rate";  return false; }
    sil.assign(4 * (size_t)max_frames, 0.0f);
    active = true;  rate = r;  steady = 0;  fails = 0;
    latency = lext ? lext->get(plug) : 0;
    if (dbg()) std::fprintf(stderr, "[clap-debug] latency at start: %u frames\n", (unsigned)latency);
    auto fill = [&](std::vector<Port>& ps, std::vector<clap_audio_buffer_t>& bufs) {
        bufs.assign(ps.size(), clap_audio_buffer_t{});
        for (size_t i = 0; i < ps.size(); ++i) {
            Port& p = ps[i];
            p.data.assign(p.ch, std::vector<float>(max_frames, 0.0f));
            p.ptr.resize(p.ch);
            for (int c = 0; c < p.ch; ++c) p.ptr[c] = p.data[c].data();
            bufs[i].data32 = p.ptr.data();  bufs[i].data64 = nullptr;  bufs[i].channel_count = (uint32_t)p.ch;  bufs[i].latency = 0;  bufs[i].constant_mask = 0;
        }
    };
    fill(ins, in_bufs);  fill(outs, out_bufs);
    evin.pv.reserve(256);
    return true;
}

void ClapFx::deactivate() {
    if (!plug || !active) return;
    if (processing) {                                   // stop_processing() belongs to the audio thread. Nothing is processing now (the slot is locked, or the instance is not in use), so the calling thread stands in for it
        t_in_audio = true;
        plug->stop_processing(plug);
        t_in_audio = false;
        processing = false;
    }
    plug->deactivate(plug);
    active = false;
}

static unsigned long g_transient_x11 = 0;             // the program's own X11 window: the plugin's window stays above it

bool ClapFx::gui_possible() {
    if (!plug || !gext || !gext->is_api_supported) return false;
    if (gext->is_api_supported(plug, CLAP_WINDOW_API_X11, true)) return true;
#ifdef ASS_HAVE_X11
    return gext->is_api_supported(plug, CLAP_WINDOW_API_X11, false);
#else
    return false;
#endif
}

void ClapFx::x_close_container() {
#ifdef ASS_HAVE_X11
    if (xdpy) { if (xwin) XDestroyWindow(xdpy, xwin);  XSync(xdpy, False);  XCloseDisplay(xdpy); }
    xdpy = nullptr;  xwin = 0;
#endif
}

bool ClapFx::gui_open(std::string& err) {
    if (!plug || !gext) { err = "this plugin has no window of its own";  return false; }
    if (!gui_created) {
        if (!gui_possible()) { err = "this plugin has no window this program can show";  return false; }
        if (gext->is_api_supported(plug, CLAP_WINDOW_API_X11, true)) {
            if (!gext->create(plug, CLAP_WINDOW_API_X11, true)) { err = "the plugin could not make its window";  return false; }
            gui_created = true;  gui_embedded = false;
            if (g_transient_x11 && gext->set_transient) { clap_window_t w;  std::memset(&w, 0, sizeof w);  w.api = CLAP_WINDOW_API_X11;  w.x11 = (clap_xwnd)g_transient_x11;  gext->set_transient(plug, &w); }
            if (gext->suggest_title) gext->suggest_title(plug, name.c_str());
        } else {
#ifdef ASS_HAVE_X11
            // embedded only: a plain top-level window of its own (not a part of this program's window) is made, and the plugin draws inside it
            if (!gext->create(plug, CLAP_WINDOW_API_X11, false)) { err = "the plugin could not make its window";  return false; }
            uint32_t w = 640, h = 400;
            if (gext->get_size) gext->get_size(plug, &w, &h);
            w = std::clamp<uint32_t>(w, 32, 8192);  h = std::clamp<uint32_t>(h, 32, 8192);
            xdpy = XOpenDisplay(nullptr);
            if (!xdpy) { gext->destroy(plug);  err = "no X11 display (a Wayland session needs XWayland for plugin windows)";  return false; }
            const int scr = DefaultScreen(xdpy);
            xwin = XCreateSimpleWindow(xdpy, RootWindow(xdpy, scr), 120, 120, w, h, 0, BlackPixel(xdpy, scr), BlackPixel(xdpy, scr));
            XSelectInput(xdpy, xwin, StructureNotifyMask);
            xdel = (unsigned long)XInternAtom(xdpy, "WM_DELETE_WINDOW", False);
            Atom del = (Atom)xdel;  XSetWMProtocols(xdpy, xwin, &del, 1);
            XStoreName(xdpy, xwin, name.c_str());
            xcan_resize = gext->can_resize && gext->can_resize(plug);
            if (!xcan_resize) {                                      // a fixed size: the window manager does not offer to resize it
                XSizeHints* sh = XAllocSizeHints();
                if (sh) { sh->flags = PMinSize | PMaxSize;  sh->min_width = sh->max_width = (int)w;  sh->min_height = sh->max_height = (int)h;  XSetWMNormalHints(xdpy, xwin, sh);  XFree(sh); }
            }
            if (g_transient_x11) XSetTransientForHint(xdpy, xwin, (Window)g_transient_x11);
            xw = w;  xh = h;
            XMapRaised(xdpy, xwin);
            XSync(xdpy, False);                                       // the plugin (another connection) must find the window
            clap_window_t cw;  std::memset(&cw, 0, sizeof cw);  cw.api = CLAP_WINDOW_API_X11;  cw.x11 = (clap_xwnd)xwin;
            if (!gext->set_parent(plug, &cw)) { gext->destroy(plug);  x_close_container();  err = "the plugin could not use the window";  return false; }
            gui_created = true;  gui_embedded = true;
#else
            err = "this build has no X11 support for embedded plugin windows";  return false;
#endif
        }
    }
    if (!gext->show(plug)) { gui_close();  err = "the plugin could not show its window";  return false; }
    gui_shown = true;  gui_live = true;
    return true;
}

void ClapFx::gui_close() {
    gui_live = false;
    if (!plug || !gext || !gui_created) { x_close_container();  return; }
    if (dbg()) std::fprintf(stderr, "[clap-debug] closing the plugin window\n");
    if (gui_shown && gext->hide) gext->hide(plug);
    gext->destroy(plug);
    gui_created = gui_shown = false;
    gui_embedded = false;
    x_close_container();
}

// The events of the window this program made for an embedded plugin: its close button, and a new size.
void ClapFx::x_events() {
#ifdef ASS_HAVE_X11
    if (!xdpy) return;
    bool close_it = false;
    uint32_t nw = 0, nh = 0;
    while (XPending(xdpy)) {
        XEvent e;  XNextEvent(xdpy, &e);
        if (e.type == ClientMessage && (unsigned long)e.xclient.data.l[0] == xdel) close_it = true;
        else if (e.type == DestroyNotify && e.xdestroywindow.window == xwin) close_it = true;
        else if (e.type == ConfigureNotify && e.xconfigure.window == xwin) { nw = (uint32_t)e.xconfigure.width;  nh = (uint32_t)e.xconfigure.height; }
    }
    if (close_it) { gui_closed_req = true;  gui_closed_destroyed = false;  return; }
    if (xcan_resize && nw && nh && (nw != xw || nh != xh) && gext && gui_created) {          // the user resized the window: the plugin follows
        uint32_t aw = nw, ah = nh;
        if (gext->adjust_size) gext->adjust_size(plug, &aw, &ah);
        if (gext->set_size && gext->set_size(plug, aw, ah)) { xw = aw;  xh = ah;  if (aw != nw || ah != nh) XResizeWindow(xdpy, xwin, aw, ah); }
    }
    const uint32_t rw = req_w.exchange(0), rh = req_h.exchange(0);       // the plugin asks for a size (its own button, a zoom setting)
    if (rw && rh && gui_created) {
        uint32_t aw = rw, ah = rh;
        if (gext->adjust_size) gext->adjust_size(plug, &aw, &ah);
        if (gext->set_size && gext->set_size(plug, aw, ah)) {
            xw = aw;  xh = ah;
            if (!xcan_resize) { XSizeHints* sh = XAllocSizeHints();  if (sh) { sh->flags = PMinSize | PMaxSize;  sh->min_width = sh->max_width = (int)aw;  sh->min_height = sh->max_height = (int)ah;  XSetWMNormalHints(xdpy, xwin, sh);  XFree(sh); } }
            XResizeWindow(xdpy, xwin, aw, ah);  XFlush(xdpy);
        }
    }
#endif
}

// The plugin's timers and file descriptors (its window runs on them, when it has no thread of its own).
void ClapFx::run_timers_and_fds() {
    if (!plug) return;
    if (tmext && tmext->on_timer) {
        const int64_t t = now_ms();
        std::vector<clap_id> due;
        { std::lock_guard<std::mutex> l(reg_mutex);
          for (auto& tm : timers) if (t >= tm.due) { due.push_back(tm.id);  tm.due = t + tm.period; } }
        for (clap_id id : due) tmext->on_timer(plug, id);
    }
    if (fdext && fdext->on_fd) {
        std::vector<Fd> list;
        { std::lock_guard<std::mutex> l(reg_mutex);  list = fds; }
        if (!list.empty()) {
            std::vector<pollfd> pf;
            for (const Fd& e : list) { pollfd p;  p.fd = e.fd;  p.events = (short)(((e.flags & CLAP_POSIX_FD_READ) ? POLLIN : 0) | ((e.flags & CLAP_POSIX_FD_WRITE) ? POLLOUT : 0));  p.revents = 0;  pf.push_back(p); }
            if (::poll(pf.data(), (nfds_t)pf.size(), 0) > 0)
                for (size_t i = 0; i < pf.size(); ++i) {
                    uint32_t fl = 0;
                    if (pf[i].revents & POLLIN) fl |= CLAP_POSIX_FD_READ;
                    if (pf[i].revents & POLLOUT) fl |= CLAP_POSIX_FD_WRITE;
                    if (pf[i].revents & (POLLERR | POLLHUP | POLLNVAL)) fl |= CLAP_POSIX_FD_ERROR;
                    if (fl) fdext->on_fd(plug, pf[i].fd, (clap_posix_fd_flags_t)fl);
                }
        }
    }
}

ClapFx::~ClapFx() {
    if (plug) {
        gui_close();
        deactivate();
        plug->destroy(plug);
        plug = nullptr;
        lib_close(path);
    }
}

void ClapFx::poll() {                                    // GUI thread
    if (cb_req.exchange(false) && plug) plug->on_main_thread(plug);
    run_timers_and_fds();
    x_events();
    {   // The window was closed (its close button) or the plugin asks to hide it: it is destroyed, and the next Window click makes a new one. (A plugin that hid
        // and showed the same window again did not always bring it back, and one that had closed it itself crashed when hidden again.)
        const bool closed = gui_closed_req.exchange(false), hide = gui_hide_req.exchange(false);
        if ((closed || hide) && gui_created) {
            if (dbg()) std::fprintf(stderr, "[clap-debug] the plugin window went away: destroying it\n");
            gui_live = false;
            gext->destroy(plug);
            gui_created = gui_shown = false;  gui_embedded = false;
            x_close_container();
        } else if (closed || hide) { gui_shown = false;  gui_live = false; }
    }
    if (gui_show_req.exchange(false) && !gui_created) { std::string e;  gui_open(e); }
    for (size_t i = 0; i < nparams; ++i)                 // values the plugin changed by itself
        if (out_flag[i].exchange(false) && !dirty[i].load()) { val[i] = out_val[i].load();  text_for[i] = 1e300; }
    const bool resc = rescan_req.exchange(false);
    if (resc || now_ms() < refresh_until.load()) read_params();     // (names and ranges follow, e.g. when the effect type changed)
    if (lext && (lat_req.exchange(false) || now_ms() >= lat_next)) {       // (asked for, and now and then anyway: some plugins only know their latency after they have run, and never say it changed)
        lat_next = now_ms() + 500;
        const uint32_t l = lext->get(plug);
        if (l != latency && dbg()) std::fprintf(stderr, "[clap-debug] latency %u -> %u frames\n", (unsigned)latency, (unsigned)l);
        latency = l;
    }
}

bool ClapFx::process(const float* in, float* out, int frames, double bpm, bool playing, double beats, const float* sidechain) {
    if (!plug || !active || fails > 50) return false;
    flush_req = false;
    t_in_audio = true;
    if (!processing) { if (!plug->start_processing(plug)) { t_in_audio = false;  ++fails;  return false; }  processing = true; }
    if (reset_req.exchange(false)) plug->reset(plug);
    Port& pi = ins[0];  Port& po = outs[0];
    clap_input_events_t ie = { &evin, ev_size, ev_get };
    clap_output_events_t oe = { this, ev_push };
    clap_event_transport_t tr;  std::memset(&tr, 0, sizeof tr);
    tr.header.size = sizeof tr;  tr.header.space_id = CLAP_CORE_EVENT_SPACE_ID;  tr.header.type = CLAP_EVENT_TRANSPORT;
    tr.tsig_num = 4;  tr.tsig_denom = 4;
    tr.flags = CLAP_TRANSPORT_HAS_TIME_SIGNATURE;
    if (bpm > 0.0) {
        tr.flags |= CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_HAS_SECONDS_TIMELINE;     // (some plugins read the tempo only together with a full position)
        tr.tempo = bpm;
        if (dbg()) { static double last = -1.0;  if (std::fabs(last - bpm) > 0.001) { last = bpm;  std::fprintf(stderr, "[clap-debug] transport: tempo %.3f bpm, %s\n", bpm, playing ? "playing" : "stopped"); } }
        if (playing) tr.flags |= CLAP_TRANSPORT_IS_PLAYING;
    }
    bool ok = true;
    int done = 0;
    while (done < frames) {
        const int n = std::min<int>(frames - done, (int)max_frames);
        const float* src = in + 2 * (size_t)done;
        if (pi.ch == 1) { float* a = pi.data[0].data();  for (int i = 0; i < n; ++i) a[i] = 0.5f * (src[2 * i] + src[2 * i + 1]); }
        else {
            float* a = pi.data[0].data();  float* b = pi.data[1].data();
            for (int i = 0; i < n; ++i) { a[i] = src[2 * i];  b[i] = src[2 * i + 1]; }
        }
        if (ins.size() >= 2) {                                                // the side-chain input (the second input port): the chosen source, or silence
            Port& ps = ins[1];
            if (sidechain) {
                const float* s = sidechain + 2 * (size_t)done;
                if (ps.ch == 1) { float* a = ps.data[0].data();  for (int i = 0; i < n; ++i) a[i] = 0.5f * (s[2 * i] + s[2 * i + 1]); }
                else {
                    float* a = ps.data[0].data();  float* b = ps.data[1].data();
                    for (int i = 0; i < n; ++i) { a[i] = s[2 * i];  b[i] = s[2 * i + 1]; }
                    for (int ch = 2; ch < ps.ch; ++ch) std::fill(ps.data[ch].begin(), ps.data[ch].begin() + n, 0.0f);
                }
            } else for (int ch = 0; ch < ps.ch; ++ch) std::fill(ps.data[ch].begin(), ps.data[ch].begin() + n, 0.0f);
        }
        for (int c = 0; c < po.ch; ++c) std::fill(po.data[c].begin(), po.data[c].begin() + n, 0.0f);
        evin.pv.clear();
        if (done == 0) {
            for (size_t i = 0; i < nparams; ++i) {
                if (!dirty[i].exchange(false)) continue;
                clap_event_param_value_t e;  std::memset(&e, 0, sizeof e);
                e.header.size = sizeof e;  e.header.time = 0;  e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;  e.header.type = CLAP_EVENT_PARAM_VALUE;  e.header.flags = 0;
                e.param_id = raw[i].id;  e.cookie = raw[i].cookie;  e.note_id = -1;  e.port_index = -1;  e.channel = -1;  e.key = -1;  e.value = val[i].load();
                evin.pv.push_back(e);
            }
        }
        {
            const double pos_beats = beats + (bpm > 0.0 ? done / rate * bpm / 60.0 : 0.0);
            tr.song_pos_beats = (clap_beattime)std::llround(pos_beats * (double)CLAP_BEATTIME_FACTOR);
            if (bpm > 0.0) {
                tr.song_pos_seconds = (clap_sectime)std::llround(pos_beats * 60.0 / bpm * (double)CLAP_SECTIME_FACTOR);    // (at this tempo; good enough for a plugin that only wants a position)
                const double bar = std::floor(pos_beats / 4.0);
                tr.bar_number = (int32_t)bar;
                tr.bar_start = (clap_beattime)std::llround(bar * 4.0 * (double)CLAP_BEATTIME_FACTOR);
            }
        }
        clap_process_t pr;  std::memset(&pr, 0, sizeof pr);
        pr.steady_time = steady;  pr.frames_count = (uint32_t)n;  pr.transport = &tr;
        pr.audio_inputs = in_bufs.data();  pr.audio_inputs_count = (uint32_t)in_bufs.size();
        pr.audio_outputs = out_bufs.data();  pr.audio_outputs_count = (uint32_t)out_bufs.size();
        pr.in_events = &ie;  pr.out_events = &oe;
        steady += n;
        const clap_process_status st = plug->process(plug, &pr);
        if (st == CLAP_PROCESS_ERROR) { ok = false;  ++fails;  break; }
        float* dst = out + 2 * (size_t)done;
        if (po.ch == 1) { const float* a = po.data[0].data();  for (int i = 0; i < n; ++i) { dst[2 * i] = a[i];  dst[2 * i + 1] = a[i]; } }
        else {
            const float* a = po.data[0].data();  const float* b = po.data[1].data();
            for (int i = 0; i < n; ++i) { dst[2 * i] = a[i];  dst[2 * i + 1] = b[i]; }
        }
        done += n;
    }
    t_in_audio = false;
    if (ok) fails = 0;
    return ok;
}

void ClapFx::flush(int frames, double bpm) {
    // Some plugins (Surge XT) only act on a parameter change inside process() and tell the host about the consequences afterwards
    // (new names, ranges, values). So while the aux is idle, a short block of silence is run for a moment after each change.
    if (!plug || !active || fails > 50) return;
    bool any = false;
    for (size_t i = 0; i < nparams; ++i) if (dirty[i].load()) { any = true;  break; }
    const bool asked = flush_req.exchange(false);
    if (!any && !asked && !gui_live.load() && now_ms() >= refresh_until.load()) return;
    const int n = std::min(std::max(frames, 16), (int)max_frames);
    if (sil.size() < 2 * (size_t)n) return;                      // (made in activate; never allocate here)
    if (dbg() && any) std::fprintf(stderr, "[clap-debug] idle: running %d frames of silence to deliver a change\n", n);
    process(sil.data(), sil.data() + sil.size() / 2, n, bpm, false, 0.0);      // (with the song's tempo: a plugin that follows the host tempo would show its own default otherwise)
}

std::vector<uint8_t> ClapFx::save_state() {
    std::vector<uint8_t> v;
    if (!sext || !plug) return v;
    clap_ostream_t os = { &v, os_write };
    if (!sext->save(plug, &os)) v.clear();
    return v;
}
bool ClapFx::load_state(const std::vector<uint8_t>& v) {
    if (!sext || !plug || v.empty()) return false;
    InCtx c = { v.data(), v.size(), 0 };
    clap_istream_t is = { &c, is_read };
    const bool ok = sext->load(plug, &is);
    if (ok && pext) {                                    // the values the plugin now has
        for (size_t i = 0; i < nparams; ++i) { double x; if (pext->get_value(plug, raw[i].id, &x)) val[i] = x;  text_for[i] = 1e300; }
    }
    return ok;
}

// ============================================================================
// scanning
std::vector<std::string> clap_search_paths() {
    std::vector<std::string> v;
    auto add = [&](const std::string& p) { if (!p.empty() && std::find(v.begin(), v.end(), p) == v.end()) v.push_back(p); };
    if (const char* cp = std::getenv("CLAP_PATH")) {
        std::string s = cp;  size_t a = 0;
        while (a <= s.size()) { size_t b = s.find(':', a);  if (b == std::string::npos) b = s.size();  add(s.substr(a, b - a));  a = b + 1; }
    }
    if (const char* h = std::getenv("HOME")) add(std::string(h) + "/.clap");
    add("/usr/lib/clap");  add("/usr/local/lib/clap");
    return v;
}

static void find_claps(const std::string& dir, int depth, std::vector<std::string>& out) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        const std::string p = dir + "/" + n;
        struct stat st;
        if (stat(p.c_str(), &st) != 0) continue;
        if (S_ISREG(st.st_mode) && n.size() > 5 && n.compare(n.size() - 5, 5, ".clap") == 0) out.push_back(p);
        else if (S_ISDIR(st.st_mode) && depth < 2) find_claps(p, depth + 1, out);
    }
    closedir(d);
}

// The effects of one .clap file (the file is loaded, asked and let go again). false: it could not be read, err says why.
static bool scan_file(const std::string& f, std::vector<ClapPluginInfo>& res, std::string& err) {
    const clap_plugin_entry_t* e = lib_open(f, err);
    if (!e) return false;
    const clap_plugin_factory_t* fac = (const clap_plugin_factory_t*)e->get_factory(CLAP_PLUGIN_FACTORY_ID);
    if (fac) {
        const uint32_t n = fac->get_plugin_count(fac);
        for (uint32_t i = 0; i < n; ++i) {
            const clap_plugin_descriptor_t* d = fac->get_plugin_descriptor(fac, i);
            if (!d || !d->id) continue;
            if (has_feature(d, CLAP_PLUGIN_FEATURE_INSTRUMENT) && !has_feature(d, CLAP_PLUGIN_FEATURE_AUDIO_EFFECT)) continue;
            if (!has_feature(d, CLAP_PLUGIN_FEATURE_AUDIO_EFFECT) && has_feature(d, CLAP_PLUGIN_FEATURE_NOTE_EFFECT)) continue;
            ClapPluginInfo pi;  pi.path = f;  pi.id = d->id;  pi.name = d->name ? d->name : d->id;
            pi.vendor = d->vendor ? d->vendor : "";  pi.description = d->description ? d->description : "";
            res.push_back(pi);
        }
    }
    lib_close(f);
    return true;
}

static std::vector<std::string> list_claps() {
    std::vector<std::string> files;
    for (const std::string& d : clap_search_paths()) find_claps(d, 0, files);
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    return files;
}

static std::string scan_note(size_t found, size_t files, int bad, const std::string& first_bad) {
    char b[256];
    std::snprintf(b, sizeof b, "%d effect%s in %d file%s", (int)found, found == 1 ? "" : "s", (int)files, files == 1 ? "" : "s");
    std::string note = b;
    if (bad) note += "; " + std::to_string(bad) + " could not be read (" + first_bad + ")";
    return note;
}

std::vector<ClapPluginInfo> clap_scan(std::string& note) {          // in this process (the test harness): the background scan below is what the program uses
    note_main_thread();
    std::vector<ClapPluginInfo> res;
    const std::vector<std::string> files = list_claps();
    int bad = 0;  std::string first_bad;
    for (const std::string& f : files) {
        std::string err;
        if (!scan_file(f, res, err)) { ++bad;  if (first_bad.empty()) first_bad = f.substr(f.find_last_of('/') + 1) + ": " + err; }
    }
    std::sort(res.begin(), res.end(), [](const ClapPluginInfo& a, const ClapPluginInfo& b) { return a.name < b.name; });
    note = scan_note(res.size(), files.size(), bad, first_bad);
    return res;
}

// ---- the scan in the background ----
// Each file is read by a short helper process (this program started again with --clap-scan-file), so a plugin that crashes or hangs while it loads only
// loses its own file. The helper prints one line per effect: ASSCLAP <tab> id <tab> name <tab> vendor <tab> description (other output is ignored).
static std::string clean_field(std::string s) { for (char& ch : s) if (ch == '\t' || ch == '\n' || ch == '\r') ch = ' ';  return s; }

int clap_scan_file_main(const char* path) {
    std::vector<ClapPluginInfo> res;  std::string err;
    if (!scan_file(path, res, err)) { std::printf("ASSCLAP\tE\t%s\n", clean_field(err).c_str());  std::fflush(stdout);  return 2; }
    for (const ClapPluginInfo& p : res)
        std::printf("ASSCLAP\tP\t%s\t%s\t%s\t%s\n", clean_field(p.id).c_str(), clean_field(p.name).c_str(), clean_field(p.vendor).c_str(), clean_field(p.description).c_str());
    std::fflush(stdout);
    return 0;
}

namespace {
struct ScanState {
    std::mutex m;
    std::vector<ClapPluginInfo> res;
    std::string note;
    std::atomic<bool> running{false};
    std::atomic<int> done{0}, total{0};
};
ScanState* g_scan = new ScanState;                     // (never freed: the thread may still run when the program ends)

// Runs the helper for one file. Returns 0 = read, 1 = could not be read (err), 2 = crashed or hung (err).
int scan_helper(const std::string& file, std::vector<ClapPluginInfo>& res, std::string& err) {
    int fd[2];
    if (pipe(fd) != 0) { err = "could not start the helper";  return 1; }
    const pid_t pid = fork();
    if (pid < 0) { close(fd[0]);  close(fd[1]);  err = "could not start the helper";  return 1; }
    if (pid == 0) {
        dup2(fd[1], 1);
        const int nul = open("/dev/null", O_WRONLY);  if (nul >= 0) dup2(nul, 2);
        close(fd[0]);  close(fd[1]);
        if (nice(10) < 0) {}
        char a0[] = "/proc/self/exe", a1[] = "--clap-scan-file";
        std::string fcopy = file;
        char* argv[] = { a0, a1, &fcopy[0], nullptr };
        execv("/proc/self/exe", argv);
        _exit(127);
    }
    close(fd[1]);
    std::string out;
    const auto t0 = std::chrono::steady_clock::now();
    bool timeout = false;
    for (;;) {
        const long left = 10000 - (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        if (left <= 0) { timeout = true;  break; }
        pollfd p = { fd[0], POLLIN, 0 };
        const int r = poll(&p, 1, (int)std::min<long>(left, 500));
        if (r < 0 && errno != EINTR) break;
        if (r > 0) {
            char buf[4096];
            const ssize_t n = read(fd[0], buf, sizeof buf);
            if (n <= 0) break;
            out.append(buf, (size_t)n);
            if (out.size() > (1u << 20)) { timeout = true;  break; }
        }
    }
    close(fd[0]);
    if (timeout) kill(pid, SIGKILL);
    int st = 0;
    waitpid(pid, &st, 0);
    std::istringstream is(out);
    std::string line, helper_err;
    while (std::getline(is, line)) {
        if (line.compare(0, 8, "ASSCLAP\t") != 0) continue;
        std::vector<std::string> f;  size_t a = 8;
        for (;;) { const size_t b = line.find('\t', a);  if (b == std::string::npos) { f.push_back(line.substr(a));  break; }  f.push_back(line.substr(a, b - a));  a = b + 1; }
        if (f.size() >= 2 && f[0] == "E") helper_err = f[1];
        else if (f.size() >= 5 && f[0] == "P") { ClapPluginInfo pi;  pi.path = file;  pi.id = f[1];  pi.name = f[2];  pi.vendor = f[3];  pi.description = f[4];  res.push_back(pi); }
    }
    if (timeout) { err = "it did not answer";  return 2; }
    if (WIFSIGNALED(st)) { err = "it crashed while loading";  return 2; }
    if (!helper_err.empty()) { err = helper_err;  return 1; }
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) { err = "it could not be read";  return 1; }
    return 0;
}

void scan_thread() {
    ScanState& S = *g_scan;
    const std::vector<std::string> files = list_claps();
    S.total = (int)files.size();
    int bad = 0;  std::string first_bad;
    size_t found = 0;
    for (const std::string& f : files) {
        std::vector<ClapPluginInfo> r;  std::string err;
        if (scan_helper(f, r, err) != 0) { ++bad;  if (first_bad.empty()) first_bad = f.substr(f.find_last_of('/') + 1) + ": " + err; }
        {
            std::lock_guard<std::mutex> l(S.m);
            for (const ClapPluginInfo& p : r) {
                auto it = std::upper_bound(S.res.begin(), S.res.end(), p, [](const ClapPluginInfo& a, const ClapPluginInfo& b) { return a.name < b.name; });
                S.res.insert(it, p);
            }
            found = S.res.size();
        }
        ++S.done;
    }
    { std::lock_guard<std::mutex> l(S.m);  S.note = scan_note(found, files.size(), bad, first_bad); }
    S.running = false;
}
}  // namespace

void clap_scan_start() {
    ScanState& S = *g_scan;
    if (S.running.exchange(true)) return;
    { std::lock_guard<std::mutex> l(S.m);  S.res.clear();  S.note.clear(); }
    S.done = 0;  S.total = 0;
    std::thread(scan_thread).detach();
}

bool clap_scan_snapshot(std::vector<ClapPluginInfo>& out, std::string& note, int& done, int& total) {
    ScanState& S = *g_scan;
    { std::lock_guard<std::mutex> l(S.m);  out = S.res;  note = S.note; }
    done = S.done;  total = S.total;
    return S.running.load();
}

// ============================================================================
// the slots
namespace {
struct Slot {
    std::atomic<bool> busy{false};
    ClapFx* fx = nullptr;                              // changed by the GUI thread only, while it holds `busy`
    ClapSlotSave rec;                                  // what the slot should hold (also when the plugin is not loaded)
    std::string error;
};
Slot g_slot[CLAP_MAX_SLOTS];

struct Lock {
    std::atomic<bool>& b;
    explicit Lock(std::atomic<bool>& x) : b(x) { while (b.exchange(true, std::memory_order_acquire)) std::this_thread::yield(); }
    ~Lock() { b.store(false, std::memory_order_release); }
};
bool ok_slot(int k) { return k >= 0 && k < CLAP_MAX_SLOTS; }

void swap_in(int k, ClapFx* fx) {                      // GUI thread: publish the new instance, then destroy the old one outside the lock
    ClapFx* old;
    { Lock l(g_slot[k].busy);  old = g_slot[k].fx;  g_slot[k].fx = fx; }
    delete old;
}
}  // namespace

bool clap_slot_load(int k, const std::string& path, const std::string& id, double rate, std::string& err) {
    if (!ok_slot(k)) { err = "no such slot";  return false; }
    note_main_thread();
    std::unique_ptr<ClapFx> f(new ClapFx);
    if (!f->create(path, id, err) || !f->activate(rate, err)) { g_slot[k].error = err;  return false; }
    ClapSlotSave r;  r.path = path;  r.id = id;  r.name = f->vendor.empty() ? f->name : f->vendor + " " + f->name;
    g_slot[k].rec = r;  g_slot[k].error.clear();
    swap_in(k, f.release());
    return true;
}

void clap_slot_load_saved(int k, const ClapSlotSave& s, double rate, std::string& err) {
    if (!ok_slot(k)) return;
    note_main_thread();
    if (s.empty()) { clap_slot_unload(k);  return; }
    std::unique_ptr<ClapFx> f(new ClapFx);
    if (f->create(s.path, s.id, err) && f->activate(rate, err)) {
        if (!f->load_state(s.state)) {
            for (const auto& pv : s.params)                                    // no state (or it did not load): the parameter values
                for (size_t i = 0; i < f->nparams; ++i) if (f->raw[i].id == pv.first) { f->val[i] = pv.second;  f->dirty[i] = true; }
        }
        ClapSlotSave r = s;  r.name = f->vendor.empty() ? f->name : f->vendor + " " + f->name;
        g_slot[k].rec = r;  g_slot[k].error.clear();
        swap_in(k, f.release());
        return;
    }
    g_slot[k].rec = s;  g_slot[k].error = err;         // keep the record: saving the project again does not lose the plugin
    swap_in(k, nullptr);
}

void clap_slot_unload(int k) {
    if (!ok_slot(k)) return;
    g_slot[k].rec = ClapSlotSave();  g_slot[k].error.clear();
    swap_in(k, nullptr);
}

ClapSlotSave clap_slot_save(int k) {
    if (!ok_slot(k)) return ClapSlotSave();
    ClapSlotSave r = g_slot[k].rec;
    ClapFx* f = g_slot[k].fx;
    if (f) {
        r.state = f->save_state();
        r.params.clear();
        for (size_t i = 0; i < f->nparams; ++i) r.params.push_back({ f->raw[i].id, f->val[i].load() });
    }
    return r;
}

bool clap_slot_loaded(int k) { return ok_slot(k) && g_slot[k].fx != nullptr; }
std::string clap_slot_name(int k) { return ok_slot(k) ? g_slot[k].rec.name : std::string(); }
std::string clap_slot_error(int k) { return ok_slot(k) ? g_slot[k].error : std::string(); }
double clap_slot_latency_ms(int k) { ClapFx* f = ok_slot(k) ? g_slot[k].fx : nullptr;  return f && f->rate > 0 ? 1000.0 * f->latency / f->rate : 0.0; }
std::string clap_slot_plugin_id(int k) { return ok_slot(k) ? g_slot[k].rec.id : std::string(); }
int clap_slot_param_index(int k, uint32_t id) {
    ClapFx* f = ok_slot(k) ? g_slot[k].fx : nullptr;
    if (!f) return -1;
    for (size_t i = 0; i < f->nparams && i < f->params.size(); ++i) if (f->params[i].id == id) return (int)i;
    return -1;
}
const std::vector<ClapParamInfo>* clap_slot_params(int k) { ClapFx* f = ok_slot(k) ? g_slot[k].fx : nullptr;  return f ? &f->params : nullptr; }
double clap_slot_param_get(int k, size_t i) { ClapFx* f = ok_slot(k) ? g_slot[k].fx : nullptr;  return f && i < f->nparams ? f->val[i].load() : 0.0; }
void clap_slot_param_set(int k, size_t i, double v) {
    ClapFx* f = ok_slot(k) ? g_slot[k].fx : nullptr;
    if (!f || i >= f->nparams) return;
    f->val[i] = std::clamp(v, std::min(f->params[i].min, f->params[i].max), std::max(f->params[i].min, f->params[i].max));
    f->dirty[i] = true;
    f->refresh_until = now_ms() + 600;                  // a change can change other parameters: read them all again for a moment
    if (dbg()) std::fprintf(stderr, "[clap-debug] GUI sets param %u (%s) = %g\n", (unsigned)f->raw[i].id, f->params[i].name.c_str(), v);
}
std::string clap_slot_param_default_text(int k, size_t i) {
    ClapFx* f = ok_slot(k) ? g_slot[k].fx : nullptr;
    if (!f || i >= f->nparams || !f->pext) return std::string();
    char buf[96] = {};
    if (!f->pext->value_to_text(f->plug, f->raw[i].id, f->params[i].def, buf, sizeof buf)) std::snprintf(buf, sizeof buf, "%.3g", f->params[i].def);
    return buf;
}
std::string clap_slot_param_text(int k, size_t i) {
    ClapFx* f = ok_slot(k) ? g_slot[k].fx : nullptr;
    if (!f || i >= f->nparams || !f->pext) return std::string();
    const double v = f->val[i].load();
    if (f->text_for[i] != v) {
        char buf[64] = {};
        if (f->pext->value_to_text(f->plug, f->raw[i].id, v, buf, sizeof buf)) f->text_cache[i] = buf;
        else { std::snprintf(buf, sizeof buf, "%.3g", v);  f->text_cache[i] = buf; }
        f->text_for[i] = v;
    }
    return f->text_cache[i];
}

static void empty_grave();
void clap_poll(double rate) {
    note_main_thread();
    empty_grave();
    for (int k = 0; k < CLAP_MAX_SLOTS; ++k) {
        ClapFx* f = g_slot[k].fx;
        if (!f) continue;
        f->poll();
        if (f->restart_req.load() && f->rate > 0.0 && now_ms() >= f->refresh_until.load() && now_ms() - f->restart_at > 300 && f->restart_req.exchange(false)) {      // e.g. its latency changed: once the sliders have stopped moving it starts again, then its latency is read; a request is kept until then, never dropped
            Lock l(g_slot[k].busy);
            std::string err;
            f->restart_at = now_ms();
            if (!f->activate(f->rate, err)) g_slot[k].error = err;
        }
        if (f->resize_req.exchange(false)) { Lock l(g_slot[k].busy);  f->nparams = 0;  f->read_params(); }
        if (rate > 0.0 && std::fabs(f->rate - rate) > 0.5) {          // the output device changed its rate: the plugin starts again at the new one
            Lock l(g_slot[k].busy);
            std::string err;
            if (!f->activate(rate, err)) g_slot[k].error = err;
        }
    }
}

bool clap_slot_has_sidechain(int k) { return ok_slot(k) && g_slot[k].fx && g_slot[k].fx->ins.size() >= 2; }

bool clap_slot_process(int k, const float* in, float* out, int frames, double bpm, bool playing, double beats, const float* sidechain) {
    if (!ok_slot(k)) return false;
    Slot& s = g_slot[k];
    if (s.busy.exchange(true, std::memory_order_acquire)) return false;
    bool ok = false;
    if (s.fx && s.fx->active) ok = s.fx->process(in, out, frames, bpm, playing, beats, sidechain);
    s.busy.store(false, std::memory_order_release);
    return ok;
}

void clap_slot_flush(int k, int frames, double bpm) {
    if (!ok_slot(k)) return;
    Slot& s = g_slot[k];
    if (s.busy.exchange(true, std::memory_order_acquire)) return;
    if (s.fx) s.fx->flush(frames, bpm);
    s.busy.store(false, std::memory_order_release);
}

bool clap_slot_gui_possible(int k) { ClapFx* f = ok_slot(k) ? g_slot[k].fx : nullptr;  return f && f->gui_possible(); }
bool clap_slot_gui_open(int k, std::string& err) { ClapFx* f = ok_slot(k) ? g_slot[k].fx : nullptr;  if (!f) { err = "no plugin";  return false; }  note_main_thread();  return f->gui_open(err); }
void clap_slot_gui_close(int k) { ClapFx* f = ok_slot(k) ? g_slot[k].fx : nullptr;  if (f) f->gui_close(); }
bool clap_slot_gui_is_open(int k) { ClapFx* f = ok_slot(k) ? g_slot[k].fx : nullptr;  return f && f->gui_shown; }
bool clap_wants_fast_poll() {                    // a plugin has a window open (or a timer / fd): the program wakes up more often than its idle redraw
    for (int k = 0; k < CLAP_MAX_SLOTS; ++k) { ClapFx* f = g_slot[k].fx;  if (f && f->gui_shown) return true; }
    return false;
}
void clap_set_transient_x11(unsigned long w) { g_transient_x11 = w; }

void clap_slot_reset(int k) { if (ok_slot(k) && g_slot[k].fx) g_slot[k].fx->reset_req = true; }

static int tail_of(ClapFx* f) {
    if (!f) return 0;
    const double r = f->rate > 0 ? f->rate : 48000.0;
    uint32_t t = f->text ? f->text->get(f->plug) : (uint32_t)(3.0 * r);      // no tail extension: three seconds
    if (t == UINT32_MAX) t = (uint32_t)(10.0 * r);                           // an endless tail: ten seconds after the last input
    return (int)std::min<uint32_t>(t + f->latency, (uint32_t)(20.0 * r));
}
int clap_slot_tail_frames(int k) { return ok_slot(k) ? tail_of(g_slot[k].fx) : 0; }

// ---- the export's own instance ----
ClapFxPtr clap_make(const ClapSlotSave& s, double rate, std::string& err) {
    ClapFxPtr f(new ClapFx);
    if (!f->create(s.path, s.id, err) || !f->activate(rate, err)) return nullptr;
    if (!f->load_state(s.state))
        for (const auto& pv : s.params)
            for (size_t i = 0; i < f->nparams; ++i) if (f->raw[i].id == pv.first) { f->val[i] = pv.second;  f->dirty[i] = true; }
    return f;
}
bool clap_run(ClapFx& fx, const float* in, float* out, int frames, double bpm, bool playing, double beats, const float* sidechain) { return fx.process(in, out, frames, bpm, playing, beats, sidechain); }
bool clap_has_sidechain(const ClapFx& fx) { return fx.ins.size() >= 2; }
int  clap_tail_frames(ClapFx& fx) { return tail_of(&fx); }
// A plugin is destroyed on the GUI thread (deactivate / destroy are main-thread calls): an instance that is let go on another thread (the export's) waits here for clap_poll.
static std::mutex g_grave_mutex;
static std::vector<ClapFx*> g_grave;
void ClapFxDeleter::operator()(ClapFx* f) const {
    if (!f) return;
    if (std::this_thread::get_id() == g_main_tid) { delete f;  return; }
    std::lock_guard<std::mutex> l(g_grave_mutex);
    g_grave.push_back(f);
}

static void empty_grave() {
    std::vector<ClapFx*> g;
    { std::lock_guard<std::mutex> l(g_grave_mutex);  g.swap(g_grave); }
    for (ClapFx* f : g) delete f;
}
