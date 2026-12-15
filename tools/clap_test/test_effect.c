// A tiny CLAP effect for testing the plugin host: stereo gain (dB) and a one-pole low-pass (cutoff Hz), both with a state.
// Its "Mode" parameter changes the others by itself (an output event and a rescan), like an effect with several types, to test that the host follows.
// With -DASS_TEST_X11 (and -lX11) it also has a tiny floating window, to test the host's plugin-window support.
// Build:  gcc -shared -fPIC -O2 -I<clap>/include test_effect.c -o ASSTestEffect.clap -lm     (then put it in ~/.clap or a folder of CLAP_PATH)
// Public domain, written for this project.
#include <clap/clap.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const clap_host_t* host;  clap_plugin_t plugin;  double gain_db, cutoff, mode;  double rate;  float z[2];  int gui_dirty;  void* gui; } Fx;

static bool p_init(const clap_plugin_t* p) { (void)p; return true; }
static void p_destroy(const clap_plugin_t* p) { free(p->plugin_data); }
static bool p_activate(const clap_plugin_t* p, double sr, uint32_t mn, uint32_t mx) { (void)mn; (void)mx; Fx* f = p->plugin_data; f->rate = sr; f->z[0] = f->z[1] = 0; return true; }
static void p_deactivate(const clap_plugin_t* p) { (void)p; }
static bool p_start(const clap_plugin_t* p) { (void)p; return true; }
static void p_stop(const clap_plugin_t* p) {            // the host must call this on the audio thread (a real plugin may complain, as Surge XT does)
    Fx* f = p->plugin_data;
    const clap_host_thread_check_t* tc = f->host->get_extension(f->host, CLAP_EXT_THREAD_CHECK);
    if (tc && !tc->is_audio_thread(f->host)) fprintf(stderr, "[ASS Test Effect] stop_processing() was not called on the audio thread!\n");
}
static void p_reset(const clap_plugin_t* p) { Fx* f = p->plugin_data; f->z[0] = f->z[1] = 0; }
// Like an effect with several types: changing the Mode changes the other parameters by itself (reported as output events and a rescan)
static void apply(Fx* f, const clap_input_events_t* ev, const clap_output_events_t* out) {
    if (f->gui_dirty) {                                   // the plugin's own window changed the gain: tell the host
        f->gui_dirty = 0;
        if (out) { clap_event_param_value_t o;  memset(&o, 0, sizeof o);  o.header.size = sizeof o;  o.header.space_id = CLAP_CORE_EVENT_SPACE_ID;  o.header.type = CLAP_EVENT_PARAM_VALUE;
                   o.param_id = 0;  o.note_id = -1;  o.port_index = -1;  o.channel = -1;  o.key = -1;  o.value = f->gain_db;  out->try_push(out, &o.header); }
    }
    for (uint32_t i = 0; ev && i < ev->size(ev); ++i) {
        const clap_event_header_t* h = ev->get(ev, i);
        if (h->space_id != CLAP_CORE_EVENT_SPACE_ID || h->type != CLAP_EVENT_PARAM_VALUE) continue;
        const clap_event_param_value_t* e = (const clap_event_param_value_t*)h;
        if (e->param_id == 0) f->gain_db = e->value; else if (e->param_id == 1) f->cutoff = e->value;
        else if (e->param_id == 2 && e->value != f->mode) {
            f->mode = e->value;  f->gain_db = -3.0 * e->value;
            if (out) { clap_event_param_value_t o = *e;  o.header.size = sizeof o;  o.param_id = 0;  o.value = f->gain_db;  out->try_push(out, &o.header); }
            const clap_host_params_t* hp = f->host->get_extension(f->host, CLAP_EXT_PARAMS);
            if (hp) hp->rescan(f->host, CLAP_PARAM_RESCAN_ALL);
        }
    }
}
static clap_process_status p_process(const clap_plugin_t* p, const clap_process_t* pr) {
    Fx* f = p->plugin_data;
    apply(f, pr->in_events, pr->out_events);
    const float g = (float)pow(10.0, f->gain_db / 20.0);
    const float a = 1.0f - (float)exp(-6.283185307 * f->cutoff / f->rate);
    for (uint32_t c = 0; c < 2; ++c) {
        const float* in = pr->audio_inputs[0].data32[c];  float* out = pr->audio_outputs[0].data32[c];
        for (uint32_t i = 0; i < pr->frames_count; ++i) { f->z[c] += a * (in[i] - f->z[c]);  out[i] = f->z[c] * g; }
    }
    if (pr->audio_inputs_count >= 2)                                   // a side-chain input (ASS_TEST_SC=1): its sound is added, so the test can hear it
        for (uint32_t c = 0; c < 2; ++c) {
            const float* sc = pr->audio_inputs[1].data32[c];  float* out = pr->audio_outputs[0].data32[c];
            for (uint32_t i = 0; i < pr->frames_count; ++i) out[i] += 0.5f * sc[i];
        }
    return CLAP_PROCESS_CONTINUE;
}
static uint32_t ap_count(const clap_plugin_t* p, bool in) { (void)p; const char* e = getenv("ASS_TEST_SC"); return in && e && *e == '1' ? 2 : 1; }
static bool ap_get(const clap_plugin_t* p, uint32_t i, bool in, clap_audio_port_info_t* info) {
    (void)p; if (i && !(in && i == 1 && getenv("ASS_TEST_SC") && *getenv("ASS_TEST_SC") == '1')) return false;
    if (i == 1) { memset(info, 0, sizeof *info);  info->id = 1;  strcpy(info->name, "sidechain");  info->flags = 0;  info->channel_count = 2;  info->port_type = CLAP_PORT_STEREO;  info->in_place_pair = CLAP_INVALID_ID;  return true; }
    memset(info, 0, sizeof *info);  info->id = 0;  strcpy(info->name, "main");  info->flags = CLAP_AUDIO_PORT_IS_MAIN;  info->channel_count = 2;  info->port_type = CLAP_PORT_STEREO;  info->in_place_pair = CLAP_INVALID_ID;
    return true;
}
static const clap_plugin_audio_ports_t k_ports = { ap_count, ap_get };
static uint32_t pa_count(const clap_plugin_t* p) { (void)p; return 3; }
static bool pa_info(const clap_plugin_t* p, uint32_t i, clap_param_info_t* r) {
    (void)p; memset(r, 0, sizeof *r);  r->flags = CLAP_PARAM_IS_AUTOMATABLE;  r->id = i;
    if (i == 2) { strcpy(r->name, "Mode");  r->flags |= CLAP_PARAM_IS_STEPPED;  r->min_value = 0;  r->max_value = 2;  r->default_value = 0;  return true; }
    if (i == 0) { strcpy(r->name, "Gain");  strcpy(r->module, "");  r->min_value = -24;  r->max_value = 24;  r->default_value = 0; }
    else if (i == 1) { strcpy(r->name, ((Fx*)p->plugin_data)->mode >= 2 ? "Rate" : "Cutoff");  strcpy(r->module, "Filter");  r->min_value = 100;  r->max_value = 20000;  r->default_value = 20000; }
    else return false;
    return true;
}
static bool pa_get(const clap_plugin_t* p, clap_id id, double* v) { Fx* f = p->plugin_data; if (id == 0) *v = f->gain_db; else if (id == 1) *v = f->cutoff; else if (id == 2) *v = f->mode; else return false; return true; }
static bool pa_text(const clap_plugin_t* p, clap_id id, double v, char* out, uint32_t n) { (void)p;
    snprintf(out, n, id == 0 ? "%.1f dB" : "%.0f Hz", v);  return true; }
static bool pa_from(const clap_plugin_t* p, clap_id id, const char* t, double* v) { (void)p; (void)id; *v = atof(t); return true; }
static void pa_flush(const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t* out) { apply(p->plugin_data, in, out); }
static const clap_plugin_params_t k_params = { pa_count, pa_info, pa_get, pa_text, pa_from, pa_flush };
static bool st_save(const clap_plugin_t* p, const clap_ostream_t* s) { Fx* f = p->plugin_data;  double d[2] = { f->gain_db, f->cutoff };  return s->write(s, d, sizeof d) == (int64_t)sizeof d; }
static bool st_load(const clap_plugin_t* p, const clap_istream_t* s) { Fx* f = p->plugin_data;  double d[2];  if (s->read(s, d, sizeof d) != (int64_t)sizeof d) return false;  f->gain_db = d[0];  f->cutoff = d[1];  return true; }
static const clap_plugin_state_t k_state = { st_save, st_load };
static uint32_t tl_get(const clap_plugin_t* p) { (void)p; return 0; }
static const clap_plugin_tail_t k_tail = { tl_get };

#ifdef ASS_TEST_X11
// A tiny floating X11 window (build with -DASS_TEST_X11 -lX11): click it to set the gain. It runs on the host's posix fd support, like many real plugin windows.
#include <X11/Xlib.h>
typedef struct { Display* dpy;  Window win;  Atom del;  int fd; } Gui;
static int emb(void) { return getenv("ASS_TEST_EMBED") != NULL; }      // ASS_TEST_EMBED=1: only an embedded window, like Surge XT
static bool g_is_api(const clap_plugin_t* p, const char* api, bool fl) { (void)p; return (fl != (bool)emb()) && !strcmp(api, CLAP_WINDOW_API_X11); }
static bool g_pref(const clap_plugin_t* p, const char** api, bool* fl) { (void)p; *api = CLAP_WINDOW_API_X11;  *fl = !emb();  return true; }
static void paint(Fx* f) { Gui* g = f->gui;  if (!g || !g->win) return;  XClearWindow(g->dpy, g->win);
    const int w = (int)((f->gain_db + 24.0) / 48.0 * 300.0);  XFillRectangle(g->dpy, g->win, DefaultGC(g->dpy, DefaultScreen(g->dpy)), 0, 20, w, 40);  XFlush(g->dpy); }
static bool g_create(const clap_plugin_t* p, const char* api, bool fl) {
    Fx* f = p->plugin_data;  if (fl == (bool)emb() || strcmp(api, CLAP_WINDOW_API_X11)) { fprintf(stderr, "[test plugin] create refused fl=%d emb=%d\n", (int)fl, emb()); return false; }
    Gui* g = calloc(1, sizeof *g);  g->dpy = XOpenDisplay(NULL);  if (!g->dpy) { fprintf(stderr, "[test plugin] XOpenDisplay failed\n"); free(g);  return false; }
    const int s = DefaultScreen(g->dpy);
    g->win = XCreateSimpleWindow(g->dpy, RootWindow(g->dpy, s), 100, 100, 300, 80, 1, BlackPixel(g->dpy, s), WhitePixel(g->dpy, s));
    XSelectInput(g->dpy, g->win, ExposureMask | ButtonPressMask | ButtonMotionMask | StructureNotifyMask);
    g->del = XInternAtom(g->dpy, "WM_DELETE_WINDOW", False);  XSetWMProtocols(g->dpy, g->win, &g->del, 1);
    g->fd = ConnectionNumber(g->dpy);  f->gui = g;
    const clap_host_posix_fd_support_t* fs = f->host->get_extension(f->host, CLAP_EXT_POSIX_FD_SUPPORT);
    if (fs) fs->register_fd(f->host, g->fd, CLAP_POSIX_FD_READ);
    return true;
}
static void g_destroy(const clap_plugin_t* p) {
    Fx* f = p->plugin_data;  Gui* g = f->gui;  if (!g) return;
    const clap_host_posix_fd_support_t* fs = f->host->get_extension(f->host, CLAP_EXT_POSIX_FD_SUPPORT);
    if (fs) fs->unregister_fd(f->host, g->fd);
    if (g->win) XDestroyWindow(g->dpy, g->win);
    XCloseDisplay(g->dpy);  free(g);  f->gui = NULL;
}
static bool g_scale(const clap_plugin_t* p, double s) { (void)p; (void)s; return false; }
static bool g_size(const clap_plugin_t* p, uint32_t* w, uint32_t* h) { (void)p; *w = 300;  *h = 80;  return true; }
static bool g_no(const clap_plugin_t* p) { (void)p; return false; }
static bool g_hints(const clap_plugin_t* p, clap_gui_resize_hints_t* h) { (void)p; (void)h; return false; }
static bool g_adj(const clap_plugin_t* p, uint32_t* w, uint32_t* h) { (void)p; (void)w; (void)h; return false; }
static bool g_setsize(const clap_plugin_t* p, uint32_t w, uint32_t h) { (void)p; (void)w; (void)h; return false; }
static bool g_parent(const clap_plugin_t* p, const clap_window_t* w) { Fx* f = p->plugin_data;  Gui* g = f->gui;  if (!g || !w || strcmp(w->api, CLAP_WINDOW_API_X11)) return false;  XReparentWindow(g->dpy, g->win, (Window)w->x11, 0, 0);  XFlush(g->dpy);  return true; }
static bool g_transient(const clap_plugin_t* p, const clap_window_t* w) { Fx* f = p->plugin_data;  Gui* g = f->gui;  if (g && w && !strcmp(w->api, CLAP_WINDOW_API_X11)) XSetTransientForHint(g->dpy, g->win, (Window)w->x11);  fprintf(stderr, "[test plugin] transient for 0x%lx\n", (unsigned long)w->x11);  return true; }
static void g_title(const clap_plugin_t* p, const char* t) { Fx* f = p->plugin_data;  Gui* g = f->gui;  if (g) XStoreName(g->dpy, g->win, t); }
static bool g_show(const clap_plugin_t* p) { Fx* f = p->plugin_data;  Gui* g = f->gui;  if (!g) return false;  XMapRaised(g->dpy, g->win);  XFlush(g->dpy);  return true; }
static bool g_hide(const clap_plugin_t* p) { Fx* f = p->plugin_data;  Gui* g = f->gui;  if (!g) return false;  XUnmapWindow(g->dpy, g->win);  XFlush(g->dpy);  return true; }
static const clap_plugin_gui_t k_gui = { g_is_api, g_pref, g_create, g_destroy, g_scale, g_size, g_no, g_hints, g_adj, g_setsize, g_parent, g_transient, g_title, g_show, g_hide };
static void fd_on(const clap_plugin_t* p, int fd, clap_posix_fd_flags_t fl) {
    (void)fd; (void)fl;  Fx* f = p->plugin_data;  Gui* g = f->gui;  if (!g) return;  if (getenv("ASS_TEST_VERBOSE")) fprintf(stderr, "[test plugin] on_fd, pending=%d\n", XPending(g->dpy));
    while (XPending(g->dpy)) {
        XEvent e;  XNextEvent(g->dpy, &e);
        if (e.type == Expose) paint(f);
        else if (e.type == ButtonPress || e.type == MotionNotify) {
            const int x = e.type == ButtonPress ? e.xbutton.x : e.xmotion.x;
            f->gain_db = -24.0 + 48.0 * (x < 0 ? 0 : x > 300 ? 300 : x) / 300.0;  f->gui_dirty = 1;  paint(f);
            const clap_host_params_t* hp = f->host->get_extension(f->host, CLAP_EXT_PARAMS);
            if (hp) hp->request_flush(f->host);
        } else if (e.type == ClientMessage && (Atom)e.xclient.data.l[0] == g->del) {
            const clap_host_gui_t* hg = f->host->get_extension(f->host, CLAP_EXT_GUI);
            XUnmapWindow(g->dpy, g->win);  XFlush(g->dpy);
            if (hg) hg->closed(f->host, false);                 // hidden, not destroyed: the host may show it again
        }
    }
}
static const clap_plugin_posix_fd_support_t k_fdsup = { fd_on };
#endif
static const void* p_ext(const clap_plugin_t* p, const char* id) {
    (void)p;
    if (!strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &k_ports;
    if (!strcmp(id, CLAP_EXT_PARAMS)) return &k_params;
    if (!strcmp(id, CLAP_EXT_STATE)) return &k_state;
    if (!strcmp(id, CLAP_EXT_TAIL)) return &k_tail;
#ifdef ASS_TEST_X11
    if (!strcmp(id, CLAP_EXT_GUI)) return &k_gui;
    if (!strcmp(id, CLAP_EXT_POSIX_FD_SUPPORT)) return &k_fdsup;
#endif
    return NULL;
}
static void p_cb(const clap_plugin_t* p) { (void)p; }

static const char* const features[] = { CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_FILTER, NULL };
static const clap_plugin_descriptor_t desc = { CLAP_VERSION_INIT, "asstest.effect", "ASS Test Effect", "Average Synth Software", "", "", "", "1.0", "Gain and low-pass, for testing the plugin host", features };
static const clap_plugin_t* create(const clap_host_t* host, const char* id) {
    if (strcmp(id, desc.id)) return NULL;
    Fx* f = calloc(1, sizeof *f);  f->host = host;  f->cutoff = 20000;  f->rate = 48000;
    f->plugin.desc = &desc;  f->plugin.plugin_data = f;  f->plugin.init = p_init;  f->plugin.destroy = p_destroy;  f->plugin.activate = p_activate;  f->plugin.deactivate = p_deactivate;
    f->plugin.start_processing = p_start;  f->plugin.stop_processing = p_stop;  f->plugin.reset = p_reset;  f->plugin.process = p_process;  f->plugin.get_extension = p_ext;  f->plugin.on_main_thread = p_cb;
    return &f->plugin;
}
static uint32_t fc(const clap_plugin_factory_t* x) { (void)x; return 1; }
static const clap_plugin_descriptor_t* fd(const clap_plugin_factory_t* x, uint32_t i) { (void)x; return i ? NULL : &desc; }
static const clap_plugin_t* fcr(const clap_plugin_factory_t* x, const clap_host_t* h, const char* id) { (void)x; return create(h, id); }
static const clap_plugin_factory_t factory = { fc, fd, fcr };
static bool e_init(const char* path) { (void)path; return true; }
static void e_deinit(void) {}
static const void* e_get(const char* id) { return !strcmp(id, CLAP_PLUGIN_FACTORY_ID) ? &factory : NULL; }
CLAP_EXPORT const clap_plugin_entry_t clap_entry = { CLAP_VERSION_INIT, e_init, e_deinit, e_get };
