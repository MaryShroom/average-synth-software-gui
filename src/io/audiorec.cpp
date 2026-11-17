#include "audiorec.h"
#include "prefs.h"
#include "samplefolder.h"
#include "loudness.h"
#include "miniaudio.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <future>
#include <iomanip>
#include <sstream>

namespace arec {

Chan g_chan[CHANNELS];

namespace {
constexpr int MAX_TAKE_SECONDS = 600;                   // a take is read into memory (stereo float: 10 minutes are about 210 MB); longer ones are cut when loaded

struct Active { bool on = false;  std::string file;  int64_t start_frame = 0; };
AudioCapture g_cap[CHANNELS];
Active g_active[CHANNELS];
static int g_samp_ch = -1;                                  // the Rec channel whose input is being recorded for the Sampler (-1 = none)
static std::string g_samp_file;                             // its file (a name in the samples folder)
static bool g_samp_armed_by_us = false;                     // the Sampler armed the input (it lets it go again afterwards)
struct Pending { int ch;  std::string file;  int64_t start;  std::future<std::shared_ptr<smp::Data>> fut;  std::string warn;  bool replace = false;  bool added = false; };   // replace: fills a take that is in the list but has no sound (relinked or reloaded)
std::vector<Pending> g_pending;
std::vector<CaptureDevice> g_devices;
bool g_devices_read = false;

std::string chan_name(int ch) { return "Rec " + std::to_string(ch + 1); }

std::atomic<bool> g_virt[CHANNELS];                      // the channel's input is the program's output (bounce): the audio callback feeds it
void out_sink(const float* x, int frames, bool running) {
    for (int c = 0; c < CHANNELS; ++c) if (g_virt[c].load(std::memory_order_relaxed)) g_cap[c].feed(x, (uint32_t)frames, running);
}
void update_sink() {
    bool any = false;
    for (int c = 0; c < CHANNELS; ++c) any = any || g_virt[c].load();
    audio_set_output_sink(any ? out_sink : nullptr);
}

// The length that plays, from the file's length and the trim of the take
void fit(Take& t, size_t file_frames) {
    const int64_t avail = std::max<int64_t>(0, (int64_t)file_frames - t.offset);
    t.frames = t.length > 0 ? std::min(t.length, avail) : avail;
}

std::shared_ptr<smp::Data> read_wav(const std::string& path, std::string* warn) {
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 2, (ma_uint32)g_sample_rate);
    ma_decoder dec;
    if (ma_decoder_init_file(path.c_str(), &cfg, &dec) != MA_SUCCESS) return nullptr;
    auto d = std::make_shared<smp::Data>();
    const ma_uint64 cap = (ma_uint64)g_sample_rate * MAX_TAKE_SECONDS;
    std::vector<float> chunk(2 * 8192);
    ma_uint64 total = 0;
    for (;;) {
        ma_uint64 got = 0;
        const ma_result r = ma_decoder_read_pcm_frames(&dec, chunk.data(), 8192, &got);
        if (got > 0) {
            if (total + got > cap) { got = cap - total;  if (warn) *warn = "only the first 10 minutes were loaded"; }
            d->pcm.insert(d->pcm.end(), chunk.begin(), chunk.begin() + 2 * (size_t)got);
            total += got;
        }
        if (got == 0 || r != MA_SUCCESS || total >= cap) break;
    }
    ma_decoder_uninit(&dec);
    if (total == 0) return nullptr;
    return d;
}

}  // namespace

std::shared_ptr<const std::vector<float>> make_peaks(const smp::Data& d) {
    auto v = std::make_shared<std::vector<float>>();
    const size_t n = d.frames(), blocks = (n + PEAK_BLOCK - 1) / PEAK_BLOCK;
    v->resize(blocks * 2);
    for (size_t b = 0; b < blocks; ++b) {
        float lo = 0.0f, hi = 0.0f;
        const size_t e = std::min(n, (b + 1) * PEAK_BLOCK);
        for (size_t i = b * PEAK_BLOCK; i < e; ++i) {
            const float m = 0.5f * (d.pcm[2 * i] + d.pcm[2 * i + 1]);
            lo = std::min(lo, m);  hi = std::max(hi, m);
        }
        (*v)[2 * b] = lo;  (*v)[2 * b + 1] = hi;
    }
    return v;
}

namespace {
// Moves the take earlier by `frames` (the recording lagged behind the song); what would start before the song's start is cut off.
void shift_earlier(smp::Data& d, int64_t frames, int64_t& start) {
    start -= frames;
    if (start < 0) {
        const size_t cut = std::min<size_t>((size_t)(-start), d.frames());
        d.pcm.erase(d.pcm.begin(), d.pcm.begin() + 2 * cut);
        start = 0;
    }
}

std::string stamp() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    char b[40];
    std::strftime(b, sizeof b, "%Y-%m-%d %H-%M-%S", &tm);
    return b;
}
}

// ---------------------------------------------------------------- inputs
const char* const BOUNCE_INPUT = "@bounce";
const char* const APP_INPUT_PREFIX = "@app:";
bool is_app_name(const std::string& name) { return name.rfind(APP_INPUT_PREFIX, 0) == 0; }
std::string app_key(const std::string& name) { return is_app_name(name) ? name.substr(std::strlen(APP_INPUT_PREFIX)) : std::string(); }
std::string input_label(const std::string& name) {
    return name.empty() ? "Default input" : name == BOUNCE_INPUT ? "Program output (bounce)" : is_app_name(name) ? "App: " + capture_program_label(app_key(name)) : name;
}
bool is_app(int ch) { return ch >= 0 && ch < CHANNELS && is_app_name(g_prefs.audio_in[ch]); }
static std::vector<CaptureProgram> g_programs;
static std::string g_programs_why;
static bool g_programs_read = false;
const std::vector<CaptureProgram>& programs(bool refresh) {
    if (refresh || !g_programs_read) {
        g_programs_why.clear();  g_programs = capture_programs(&g_programs_why);  g_programs_read = true;
        for (int ch = 0; ch < CHANNELS; ++ch) {                         // a program a channel has picked stays in the list, so it can be armed before it plays
            if (!is_app_name(g_prefs.audio_in[ch])) continue;
            const std::string k = app_key(g_prefs.audio_in[ch]);
            bool have = false;
            for (const CaptureProgram& q : g_programs) have = have || q.key == k;
            if (have) continue;
            CaptureProgram m;
            m.key = k;  m.label = capture_program_label(k);  m.playing = false;  m.present = false;
            g_programs.push_back(m);
        }
    }
    return g_programs;
}
const std::string& programs_why() { return g_programs_why; }
bool is_bounce(int ch) { return ch >= 0 && ch < CHANNELS && g_prefs.audio_in[ch] == BOUNCE_INPUT; }

const std::vector<CaptureDevice>& devices(bool refresh) {
    if (refresh || !g_devices_read) { g_devices = capture_devices();  g_devices_read = true; }
    return g_devices;
}

int device_index(const std::string& name) {
    const auto& d = devices();
    if (name.empty()) { for (size_t i = 0; i < d.size(); ++i) if (d[i].is_default) return (int)i;  return d.empty() ? -1 : -2; }   // -2: let the system choose
    for (size_t i = 0; i < d.size(); ++i) if (d[i].name == name) return (int)i;
    return -1;
}

std::string input_name(int ch) { return ch >= 0 && ch < CHANNELS ? g_prefs.audio_in[ch] : std::string(); }

static void apply_gain(int ch);
bool arm(int ch, bool on, std::string& err) {
    if (ch < 0 || ch >= CHANNELS) return false;
    Chan& c = g_chan[ch];
    if (!on) { g_virt[ch] = false;  update_sink();  g_cap[ch].close();  c.armed = false;  g_prefs.arec_arm_mask &= ~(1 << ch);  return true; }
    if (recording()) { err = "Stop the recording first";  return false; }
    if (folder().empty()) { err = "No samples folder (there is no $HOME)";  return false; }
    if (is_bounce(ch)) {                                    // the program's own output: no device to open
        g_virt[ch] = false;  update_sink();
        if (!g_cap[ch].open_virtual(g_sample_rate, err)) { c.armed = false;  return false; }
        apply_gain(ch);
        g_virt[ch] = true;  update_sink();
        c.armed = true;
        g_prefs.arec_arm_mask |= 1 << ch;
        return true;
    }
    if (is_app(ch)) {                                       // the sound of one application: parec follows its stream
        g_virt[ch] = false;  update_sink();
        if (!g_cap[ch].open_program(app_key(input_name(ch)), g_sample_rate, err)) { c.armed = false;  return false; }
        apply_gain(ch);
        c.armed = true;
        g_prefs.arec_arm_mask |= 1 << ch;
        return true;
    }
    g_virt[ch] = false;  update_sink();
    int idx = device_index(input_name(ch));
    if (idx == -1 && !input_name(ch).empty()) { err = "The input \"" + input_name(ch) + "\" is not there any more: pick another";  return false; }
    if (idx == -2) idx = -1;
    if (!g_cap[ch].open(idx, g_sample_rate, err)) { c.armed = false;  return false; }
    apply_gain(ch);
    c.armed = true;
    g_prefs.arec_arm_mask |= 1 << ch;                       // remembers which channels were armed last
    return true;
}

static void apply_gain(int ch) { g_cap[ch].set_gain(is_bounce(ch) ? 1.0f : std::pow(10.0f, g_prefs.arec_gain_db[ch] / 20.0f)); }
void set_gain_db(int ch, float db) {
    if (ch < 0 || ch >= CHANNELS) return;
    g_prefs.arec_gain_db[ch] = std::clamp(std::round(db * 2.0f) / 2.0f, GAIN_DB_MIN, GAIN_DB_MAX);
    apply_gain(ch);
}
float gain_db(int ch) { return ch >= 0 && ch < CHANNELS ? g_prefs.arec_gain_db[ch] : 0.0f; }

void set_input(int ch, const std::string& name) {
    if (ch < 0 || ch >= CHANNELS) return;
    g_prefs.audio_in[ch] = name;
    if (g_chan[ch].armed && !g_cap[ch].recording()) { std::string e;  arm(ch, true, e); }
}

bool monitor_read(int ch, float* interleaved, uint32_t frames) {
    return ch >= 0 && ch < CHANNELS && g_cap[ch].monitor_read(interleaved, frames);
}

void tap_get(int ch, float* left, float* right, int n) {
    if (ch >= 0 && ch < CHANNELS && g_cap[ch].is_open()) { g_cap[ch].tap_get(left, right, n);  return; }
    for (int i = 0; i < n; ++i) left[i] = right[i] = 0.0f;
}

namespace {
struct LiveLoud {                                           // the loudness measurement of one input, the same maths as the audio thread's
    uint32_t cursor = 0xFFFFFFFFu;
    loud::KWeight kw[2];
    loud::TruePeak tp[2];
    int rate = 0, blk_n = 0;
    double sum[2] = { 0, 0 };
    float pk = 0, tpk = 0;
    void reset() { kw[0].reset();  kw[1].reset();  tp[0].reset();  tp[1].reset();  blk_n = 0;  sum[0] = sum[1] = 0.0;  pk = tpk = 0.0f; }
} g_live[CHANNELS];
}

void tap_loudness(int ch, std::vector<LoudBlock>& out) {
    if (ch < 0 || ch >= CHANNELS || !g_cap[ch].is_open()) return;
    LiveLoud& L = g_live[ch];
    if (L.rate != g_sample_rate) { L.rate = g_sample_rate;  L.kw[0].design(L.rate);  L.kw[1].design(L.rate);  L.reset();  L.cursor = 0xFFFFFFFFu; }
    static float l[4096], r[4096];
    const int blk_len = std::max(1, L.rate / 10);
    for (int guard = 0; guard < 8; ++guard) {                  // 8 x 4096 frames a call is far more than a display frame brings
        bool gap = false;
        const int n = g_cap[ch].tap_since(L.cursor, l, r, 4096, gap);
        if (gap) L.reset();
        for (int i = 0; i < n; ++i) {
            const double a = L.kw[0].run(l[i]), b = L.kw[1].run(r[i]);
            L.sum[0] += a * a;  L.sum[1] += b * b;
            L.pk = std::max(L.pk, std::max(std::fabs(l[i]), std::fabs(r[i])));
            L.tpk = std::max(L.tpk, std::max(L.tp[0].push(l[i]), L.tp[1].push(r[i])));
            if (++L.blk_n >= blk_len) {
                out.push_back({ (float)(L.sum[0] / L.blk_n), (float)(L.sum[1] / L.blk_n), L.pk, L.tpk });
                L.blk_n = 0;  L.sum[0] = L.sum[1] = 0.0;  L.pk = L.tpk = 0.0f;
            }
        }
        if (n < 4096) break;
    }
}

bool is_open(int ch) { return ch >= 0 && ch < CHANNELS && g_cap[ch].is_open(); }
float peak(int ch, int side) { return ch >= 0 && ch < CHANNELS ? g_cap[ch].peak(side) : 0.0f; }
std::string input_info(int ch) {
    if (!is_open(ch)) return std::string();
    if (g_cap[ch].is_program()) return g_cap[ch].device_name() + " - " + g_cap[ch].program_state();
    return g_cap[ch].device_name() + " - " + g_cap[ch].info();
}

double compensation_ms(int ch) {
    if (is_bounce(ch)) return 0.0;                          // the output is taken inside the program, on the song clock: nothing lags
    const double in = ch >= 0 && ch < CHANNELS && g_cap[ch].is_open() ? g_cap[ch].input_latency_ms() : 0.0;
    return (double)g_latency_ms.load() + in + (double)g_prefs.arec_offset_ms;
}

// ---------------------------------------------------------------- recording
int64_t end_frame() {
    int64_t e = 0;
    for (const Chan& c : g_chan) for (const Take& t : c.takes) e = std::max(e, t.start + t.frames);
    return e;
}

bool any_armed() { for (const Chan& c : g_chan) if (c.armed) return true;  return false; }
bool input_active() { if (g_samp_ch >= 0) return true;  for (int i = 0; i < CHANNELS; ++i) if (g_chan[i].armed && (g_cap[i].peak(0) > 0.0005f || g_cap[i].peak(1) > 0.0005f)) return true;  return false; }
bool recording() { for (int i = 0; i < CHANNELS; ++i) if (g_cap[i].recording()) return true;  return false; }
bool loading() { return !g_pending.empty(); }

std::string folder() {
    const std::filesystem::path d = smpdir::dir();
    if (d.empty()) return "";
    std::error_code ec;
    std::filesystem::create_directories(d, ec);
    return ec ? std::string() : d.string();
}

// ---------------------------------------------------------------- a recording for the Sampler tab (a sound for a channel; not part of the song)
int sampler_channel() { return g_samp_ch; }
double sampler_seconds() { return g_samp_ch >= 0 ? (double)g_cap[g_samp_ch].frames_written() / std::max(1, g_sample_rate) : 0.0; }
bool transport_recording() { for (int i = 0; i < CHANNELS; ++i) if (g_active[i].on) return true;  return false; }
std::string sampler_start(int ch) {
    if (ch < 0 || ch >= CHANNELS) return "No such input";
    if (g_samp_ch >= 0) return "Already recording";
    if (transport_recording()) return "Stop the song's recording first";
    if (folder().empty()) return "No samples folder (there is no $HOME)";
    std::string err;
    const bool was_armed = g_chan[ch].armed && g_cap[ch].is_open();
    if (!was_armed && !arm(ch, true, err)) return err.empty() ? "The input could not be opened" : err;
    const std::filesystem::path dir = folder();
    const std::string name = smpdir::free_name(dir, "Sampler " + stamp() + ".wav");
    if (!g_cap[ch].start_file((dir / name).string(), err, g_prefs.arec_format)) { if (!was_armed) arm(ch, false, err);  return err.empty() ? "The file could not be started" : err; }
    g_samp_ch = ch;  g_samp_file = name;  g_samp_armed_by_us = !was_armed;
    return "";
}
// Ends it. cancel: the file is deleted. Otherwise `file` gets the name of the recorded file ("" when nothing was recorded); returns "" or why it failed.
std::string sampler_stop(std::string& file, bool cancel) {
    file.clear();
    if (g_samp_ch < 0) return "";
    const int ch = g_samp_ch;
    bool ok = true;
    const int64_t frames = g_cap[ch].stop_file(&ok);
    const std::string name = g_samp_file;
    g_samp_ch = -1;  g_samp_file.clear();
    std::string err;
    if (g_samp_armed_by_us) arm(ch, false, err);
    g_samp_armed_by_us = false;
    const std::filesystem::path path = std::filesystem::path(folder()) / name;
    if (cancel || frames <= 0) { std::error_code ec;  std::filesystem::remove(path, ec);  return cancel || frames <= 0 ? "" : ""; }
    if (!ok) return "The disk write failed on the way";
    file = name;
    return "";
}

std::string begin(int64_t start_frame, bool loop_on) {
    std::string msg;
    for (int ch = 0; ch < CHANNELS; ++ch) {
        if (!g_chan[ch].armed || !g_cap[ch].is_open()) continue;
        if (g_samp_ch == ch) { msg += (msg.empty() ? "" : "; ") + chan_name(ch) + " is recording a sound for the Sampler";  continue; }
        if (loop_on) { msg += (msg.empty() ? "" : "; ") + chan_name(ch) + " is not recorded while the loop is on";  continue; }
        const std::filesystem::path dir = folder();
        const std::string name = smpdir::free_name(dir, chan_name(ch) + " " + stamp() + ".wav");
        std::string err;
        if (!g_cap[ch].start_file((dir / name).string(), err, g_prefs.arec_format)) { msg += (msg.empty() ? "" : "; ") + chan_name(ch) + ": " + err;  continue; }
        g_active[ch].on = true;  g_active[ch].file = name;  g_active[ch].start_frame = start_frame;
    }
    return msg;
}

void stop_files() {
    for (int ch = 0; ch < CHANNELS; ++ch) {
        if (!g_active[ch].on) continue;
        g_active[ch].on = false;
        const double comp_ms = compensation_ms(ch);
        bool ok = true;
        const int64_t frames = g_cap[ch].stop_file(&ok);
        const int64_t dropped = g_cap[ch].frames_dropped();
        if (frames <= 0) continue;
        Pending p;
        p.ch = ch;  p.file = g_active[ch].file;
        p.start = g_active[ch].start_frame - (int64_t)std::llround(comp_ms * g_sample_rate / 1000.0);   // earlier by what the sound lagged behind the song
        if (!ok) p.warn = "the disk write failed on the way";
        else if (dropped > 0) p.warn = std::to_string(dropped) + " frames were lost (the disk was too slow)";
        const std::string path = (std::filesystem::path(folder()) / p.file).string();
        p.fut = std::async(std::launch::async, [path]() { return read_wav(path, nullptr); });
        g_pending.push_back(std::move(p));
    }
}

void undo_clear();
void undo_mark();
std::string poll(bool& changed) {
    std::string msg;
    for (size_t i = 0; i < g_pending.size();) {
        Pending& p = g_pending[i];
        if (p.fut.wait_for(std::chrono::seconds(0)) != std::future_status::ready) { ++i;  continue; }
        std::shared_ptr<smp::Data> d = p.fut.get();
        if (p.replace) {                                                       // a missing take that was relinked / reloaded
            Take* hit = nullptr;
            for (Take& t : g_chan[p.ch].takes) if (t.file == p.file && !t.data) { hit = &t;  break; }
            if (!d) msg += (msg.empty() ? "" : "; ") + chan_name(p.ch) + ": " + p.file + " is still missing or unreadable";
            else if (hit) {
                fit(*hit, d->frames());  hit->peaks = make_peaks(*d);  hit->data = d;
                changed = true;
                char b[160];
                std::snprintf(b, sizeof b, "%s: %s found (%.1f s)", chan_name(p.ch).c_str(), p.file.c_str(), (double)d->frames() / g_sample_rate);
                msg += (msg.empty() ? "" : "; ") + std::string(b);
            }
        }
        else if (!d) msg += (msg.empty() ? "" : "; ") + chan_name(p.ch) + (p.added ? ": that file could not be read (" : ": the recorded file could not be read (") + p.file + ")";
        else if (p.added) {                                                    // a sound file the user put in as a take
            Take t;
            t.file = p.file;  t.start = std::max<int64_t>(0, p.start);
            fit(t, d->frames());
            t.data = d;  t.peaks = make_peaks(*d);
            undo_mark();                                                     // (the list as it was, without this take)
            std::vector<Take>& v = g_chan[p.ch].takes;
            v.push_back(std::move(t));
            std::stable_sort(v.begin(), v.end(), [](const Take& a, const Take& b) { return a.start < b.start; });
            changed = true;
            char b[160];
            std::snprintf(b, sizeof b, "%s: %s added (%.1f s)", chan_name(p.ch).c_str(), p.file.c_str(), (double)d->frames() / g_sample_rate);
            msg += (msg.empty() ? "" : "; ") + std::string(b);
        }
        else {
            Take t;
            t.file = p.file;  t.start = p.start;
            shift_earlier(*d, 0, t.start);                                   // (the shift is already in p.start: this only trims a negative start)
            t.frames = (int64_t)d->frames();
            t.data = d;  t.peaks = make_peaks(*d);
            g_chan[p.ch].takes.push_back(std::move(t));
            undo_clear();                                                    // a step from before would lose this take
            changed = true;
            char b[160];
            std::snprintf(b, sizeof b, "%s: take recorded (%.1f s)", chan_name(p.ch).c_str(), (double)d->frames() / g_sample_rate);
            msg += (msg.empty() ? "" : "; ") + std::string(b) + (p.warn.empty() ? "" : " - " + p.warn);
        }
        g_pending.erase(g_pending.begin() + (long)i);
        push();
    }
    return msg;
}

// ---------------------------------------------------------------- takes without their file
bool take_missing(int ch, int idx) { return ch >= 0 && ch < CHANNELS && idx >= 0 && idx < (int)g_chan[ch].takes.size() && !g_chan[ch].takes[idx].data; }

int missing_count() {
    int n = 0;
    for (const Chan& c : g_chan) for (const Take& t : c.takes) if (!t.data) ++n;
    return n;
}

int reload_missing() {
    int n = 0;
    const std::string dir = folder();
    if (dir.empty()) return 0;
    for (int ch = 0; ch < CHANNELS; ++ch)
        for (const Take& t : g_chan[ch].takes) {
            if (t.data) continue;
            bool queued = false;
            for (const Pending& p : g_pending) queued = queued || (p.replace && p.ch == ch && p.file == t.file);
            if (queued) continue;
            Pending p;  p.ch = ch;  p.file = t.file;  p.start = t.start;  p.replace = true;
            const std::string path = (std::filesystem::path(dir) / t.file).string();
            p.fut = std::async(std::launch::async, [path]() { return read_wav(path, nullptr); });
            g_pending.push_back(std::move(p));
            ++n;
        }
    return n;
}

std::string relink_take(int ch, int idx, const std::filesystem::path& src) {
    if (recording()) return "Not while recording";
    if (ch < 0 || ch >= CHANNELS || idx < 0 || idx >= (int)g_chan[ch].takes.size()) return "That take is gone";
    const std::string dir = folder();
    if (dir.empty()) return "The samples folder is not available";
    std::error_code ec;
    const bool inside = std::filesystem::equivalent(src.parent_path(), std::filesystem::path(dir), ec) && !ec;
    const std::string name = inside ? src.filename().string() : smpdir::free_name(dir, src.filename().string());   // a file from elsewhere is copied into the samples folder
    if (name.empty() || name.size() > 200 || name.find('/') != std::string::npos || name.find('\\') != std::string::npos) return "That file name can not be used";
    undo_mark();
    Take& t = g_chan[ch].takes[idx];
    t.file = name;  t.data.reset();  t.peaks.reset();  t.frames = 0;  t.offset = 0;  t.length = 0;
    Pending p;  p.ch = ch;  p.file = name;  p.start = t.start;  p.replace = true;
    const std::string dst = (std::filesystem::path(dir) / name).string();
    p.fut = std::async(std::launch::async, [src, dst, inside]() -> std::shared_ptr<smp::Data> {
        if (!inside) { std::error_code e;  std::filesystem::copy_file(src, dst, std::filesystem::copy_options::skip_existing, e);  if (e) return nullptr; }
        return read_wav(dst, nullptr);
    });
    g_pending.push_back(std::move(p));
    return "";
}

std::string add_take(int ch, const std::filesystem::path& src, int64_t start) {
    if (recording()) return "Not while recording";
    if (ch < 0 || ch >= CHANNELS) return "That channel does not exist";
    const std::string dir = folder();
    if (dir.empty()) return "The samples folder is not available";
    std::error_code ec;
    const bool inside = std::filesystem::equivalent(src.parent_path(), std::filesystem::path(dir), ec) && !ec;
    const std::string name = inside ? src.filename().string() : smpdir::free_name(dir, src.filename().string());   // a file from elsewhere is copied into the samples folder
    if (name.empty() || name.size() > 200 || name.find('/') != std::string::npos || name.find('\\') != std::string::npos) return "That file name can not be used";
    Pending p;  p.ch = ch;  p.file = name;  p.start = std::max<int64_t>(0, start);  p.added = true;
    const std::string dst = (std::filesystem::path(dir) / name).string();
    p.fut = std::async(std::launch::async, [src, dst, inside]() -> std::shared_ptr<smp::Data> {
        if (!inside) { std::error_code e;  std::filesystem::copy_file(src, dst, std::filesystem::copy_options::skip_existing, e);  if (e) return nullptr; }
        return read_wav(dst, nullptr);
    });
    g_pending.push_back(std::move(p));
    return "";
}

// ---------------------------------------------------------------- takes and the project
void push() {
    for (int ch = 0; ch < CHANNELS; ++ch) {
        std::vector<AudioTake> v;
        for (const Take& t : g_chan[ch].takes) if (t.data) v.push_back({ t.start, t.data, t.offset, t.frames });
        audio_takes_set(ch, v);
        audio_chan_mix(ch, g_chan[ch].level, g_chan[ch].balance, g_chan[ch].mute);
    }
}

// ---------------------------------------------------------------- undo of the take list
namespace {
struct UndoStep {
    std::vector<Take> takes[CHANNELS];
    std::string from, to;                                       // this step renamed a file from -> to (empty = no rename)
};
std::vector<UndoStep> g_undo, g_redo;
UndoStep capture() {
    UndoStep u;
    for (int ch = 0; ch < CHANNELS; ++ch) u.takes[ch] = g_chan[ch].takes;
    return u;
}
void restore(const UndoStep& u) {
    for (int ch = 0; ch < CHANNELS; ++ch) g_chan[ch].takes = u.takes[ch];
    push();
    for (const Chan& c : g_chan) for (const Take& t : c.takes) if (!t.data) { reload_missing();  return; }   // a take that was still loading when it was saved
}
bool rename_file(const std::string& a, const std::string& b, std::string& err) {
    const std::string dir = folder();
    if (dir.empty()) { err = "The samples folder is not available";  return false; }
    std::error_code ec;
    const std::filesystem::path pa = std::filesystem::path(dir) / a, pb = std::filesystem::path(dir) / b;
    if (std::filesystem::exists(pb, ec)) { err = "A file named " + b + " is in the samples folder already";  return false; }
    std::filesystem::rename(pa, pb, ec);
    if (ec) { err = "The file could not be renamed (" + ec.message() + ")";  return false; }
    return true;
}
void rename_in_lists(const std::string& a, const std::string& b) { for (Chan& c : g_chan) for (Take& t : c.takes) if (t.file == a) t.file = b; }
}  // namespace

void undo_clear() { g_undo.clear();  g_redo.clear(); }
void undo_mark() {
    g_undo.push_back(capture());
    if (g_undo.size() > 100) g_undo.erase(g_undo.begin());
    g_redo.clear();
}
void undo_drop_last() { if (!g_undo.empty()) g_undo.pop_back(); }
bool can_undo() { return !g_undo.empty() && !recording(); }
bool can_redo() { return !g_redo.empty() && !recording(); }

std::string undo() {
    if (!can_undo()) return "Nothing to undo";
    UndoStep u = std::move(g_undo.back());
    std::string err;
    if (!u.from.empty() && !rename_file(u.to, u.from, err)) return err;              // the file gets its old name back first
    g_undo.pop_back();
    UndoStep now = capture();  now.from = u.from;  now.to = u.to;
    g_redo.push_back(std::move(now));
    restore(u);
    return "";
}

std::string redo() {
    if (!can_redo()) return "Nothing to redo";
    UndoStep u = std::move(g_redo.back());
    std::string err;
    if (!u.from.empty() && !rename_file(u.from, u.to, err)) return err;
    g_redo.pop_back();
    UndoStep now = capture();  now.from = u.from;  now.to = u.to;
    g_undo.push_back(std::move(now));
    restore(u);
    return "";
}

std::string rename_take(int ch, int idx, const std::string& stem_in) {
    if (recording()) return "Not while recording";
    if (loading()) return "Wait until the files are read";
    if (ch < 0 || ch >= CHANNELS || idx < 0 || idx >= (int)g_chan[ch].takes.size()) return "That take is gone";
    const Take& t = g_chan[ch].takes[idx];
    if (!t.data) return "The file of this take is missing: relink it first";
    std::string stem = stem_in;
    while (!stem.empty() && (stem.front() == ' ' || stem.front() == '\t')) stem.erase(stem.begin());
    while (!stem.empty() && (stem.back() == ' ' || stem.back() == '\t')) stem.pop_back();
    const std::string ext = std::filesystem::path(t.file).extension().string();
    if (stem.size() > ext.size() && stem.compare(stem.size() - ext.size(), ext.size(), ext) == 0) stem.resize(stem.size() - ext.size());   // "name.wav" typed: the extension stays
    if (stem.empty() || stem.front() == '.' || stem.size() + ext.size() > 200) return "That name can not be used";
    for (unsigned char ch2 : stem) if (ch2 < 32 || ch2 == '/' || ch2 == '\\' || ch2 == ':' || ch2 == '*' || ch2 == '?' || ch2 == '"' || ch2 == '<' || ch2 == '>' || ch2 == '|') return "A file name can not contain / \\ : * ? \" < > | or control characters";
    const std::string name = stem + ext, old = t.file;
    if (name == old) return "";
    std::string err;
    UndoStep u = capture();
    if (!rename_file(old, name, err)) return err;
    u.from = old;  u.to = name;
    g_undo.push_back(std::move(u));  g_redo.clear();
    rename_in_lists(old, name);
    return "";
}

namespace {
constexpr int64_t MIN_TAKE = 256;                                // frames: a take can not be cut shorter than about 6 ms
int index_of(const std::vector<Take>& v, int64_t start, int64_t offset) {
    for (int i = 0; i < (int)v.size(); ++i) if (v[i].start == start && v[i].offset == offset) return i;
    return -1;
}
void canonical(Take& t, size_t file_frames) {                    // no trim at all is stored as offset 0, length 0
    if (t.offset == 0 && t.length >= (int64_t)file_frames) t.length = 0;
    fit(t, file_frames);
}
}  // namespace

std::string split_take(int ch, int idx, int64_t at, int* sel) {
    if (recording()) return "Not while recording";
    if (ch < 0 || ch >= CHANNELS || idx < 0 || idx >= (int)g_chan[ch].takes.size()) return "That take is gone";
    Take a = g_chan[ch].takes[idx];
    if (!a.data) return "The file of this take is missing";
    if (at < a.start + MIN_TAKE || at > a.start + a.frames - MIN_TAKE) return "The cut has to be inside the take (not at its very edge)";
    undo_mark();
    Take b = a;
    const int64_t first = at - a.start;
    b.start = at;  b.offset = a.offset + first;  b.length = a.frames - first;
    a.length = first;
    canonical(a, a.data->frames());  canonical(b, b.data->frames());
    std::vector<Take>& v = g_chan[ch].takes;
    v[idx] = a;
    v.push_back(b);
    std::stable_sort(v.begin(), v.end(), [](const Take& x, const Take& y) { return x.start < y.start; });
    if (sel) *sel = index_of(v, b.start, b.offset);
    push();
    return "";
}

std::string trim_take(int ch, int idx, int64_t new_start, int64_t new_end, int* sel) {
    if (recording()) return "Not while recording";
    if (ch < 0 || ch >= CHANNELS || idx < 0 || idx >= (int)g_chan[ch].takes.size()) return "That take is gone";
    Take t = g_chan[ch].takes[idx];
    if (!t.data) return "The file of this take is missing";
    const int64_t file_start = t.start - t.offset, file_end = file_start + (int64_t)t.data->frames();     // where the whole file lies on the song clock
    new_start = std::max<int64_t>(0, std::clamp(new_start, file_start, file_end));        // (a moved, trimmed take can have its file reach before 0: that part is not reachable)
    new_end = std::clamp(new_end, file_start, file_end);
    if (new_end - new_start < MIN_TAKE) return "That would leave almost nothing of the take";
    if (new_start == t.start && new_end == t.start + t.frames) return "";
    undo_mark();
    t.offset = new_start - file_start;  t.length = new_end - new_start;  t.start = new_start;
    canonical(t, t.data->frames());
    std::vector<Take>& v = g_chan[ch].takes;
    v[idx] = t;
    std::stable_sort(v.begin(), v.end(), [](const Take& x, const Take& y) { return x.start < y.start; });
    if (sel) *sel = index_of(v, t.start, t.offset);
    push();
    return "";
}

std::string move_take_to(int ch, int idx, int to, int* sel) {
    if (recording()) return "Not while recording";
    if (ch < 0 || ch >= CHANNELS || to < 0 || to >= CHANNELS || idx < 0 || idx >= (int)g_chan[ch].takes.size()) return "That take is gone";
    if (to == ch) return "";
    undo_mark();
    Take t = g_chan[ch].takes[idx];
    g_chan[ch].takes.erase(g_chan[ch].takes.begin() + idx);
    std::vector<Take>& v = g_chan[to].takes;
    v.push_back(t);
    std::stable_sort(v.begin(), v.end(), [](const Take& x, const Take& y) { return x.start < y.start; });
    if (sel) *sel = index_of(v, t.start, t.offset);
    push();
    return "";
}

std::string reset_trim(int ch, int idx, int* sel) {
    if (ch < 0 || ch >= CHANNELS || idx < 0 || idx >= (int)g_chan[ch].takes.size()) return "That take is gone";
    const Take& t = g_chan[ch].takes[idx];
    if (!t.data) return "The file of this take is missing";
    if (t.offset == 0 && t.length == 0) return "";
    const int64_t file_start = t.start - t.offset;
    return trim_take(ch, idx, file_start, file_start + (int64_t)t.data->frames(), sel);
}

int remove_take(int ch, int idx) {
    if (ch < 0 || ch >= CHANNELS || recording() || idx < 0 || idx >= (int)g_chan[ch].takes.size()) return -1;
    undo_mark();
    g_chan[ch].takes.erase(g_chan[ch].takes.begin() + idx);
    push();
    return g_chan[ch].takes.empty() ? -1 : std::min(idx, (int)g_chan[ch].takes.size() - 1);
}

int move_take(int ch, int idx, int64_t start) {
    if (ch < 0 || ch >= CHANNELS || recording() || idx < 0 || idx >= (int)g_chan[ch].takes.size()) return idx;
    std::vector<Take>& v = g_chan[ch].takes;
    v[idx].start = std::max<int64_t>(0, start);
    const Take moved = v[idx];
    std::stable_sort(v.begin(), v.end(), [](const Take& a, const Take& b) { return a.start < b.start; });
    for (int i = 0; i < (int)v.size(); ++i) if (v[i].file == moved.file && v[i].start == moved.start) idx = i;
    push();
    return idx;
}

void delete_takes(int ch) {
    if (ch < 0 || ch >= CHANNELS || recording()) return;
    undo_mark();
    g_chan[ch].takes.clear();
    push();
}

void set_solo(int ch, bool on) {
    if (ch < 0 || ch >= CHANNELS) return;
    g_chan[ch].solo = on;  g_rec_solo[ch] = on;
}

bool any_solo() { for (const Chan& c : g_chan) if (c.solo) return true;  return false; }

void clear_all() {
    undo_clear();
    for (int ch = 0; ch < CHANNELS; ++ch) { set_solo(ch, false);  for (int k = 0; k < NUM_AUX; ++k) { g_rec_send[ch][k] = 0.0f;  g_rec_send_pre[ch][k] = false; }  g_rec_mon[ch] = false;  g_chan[ch].takes.clear();  g_chan[ch].level = 1.0f;  g_chan[ch].balance = 0.0f;  g_chan[ch].mute = false; }
    push();
}

std::string to_text() {
    std::ostringstream o;
    o << std::setprecision(9);
    for (int ch = 0; ch < CHANNELS; ++ch) {
        const Chan& c = g_chan[ch];
        const float sr = g_rec_send[ch][FX_REVERB].load(), sc = g_rec_send[ch][FX_CHORUS].load(), s3 = g_rec_send[ch][2].load(), s4 = g_rec_send[ch][3].load();
        int pre = 0;  for (int k = 0; k < NUM_AUX; ++k) if (g_rec_send_pre[ch][k].load()) pre |= 1 << k;
        const bool mon = g_rec_mon[ch].load();
        if (c.takes.empty() && c.level == 1.0f && c.balance == 0.0f && !c.mute && sr == 0.0f && sc == 0.0f && s3 == 0.0f && s4 == 0.0f && pre == 0 && !mon) continue;       // nothing to say: older versions skip these lines anyway
        o << "arec " << ch << " level=" << c.level << " balance=" << c.balance << " mute=" << (c.mute ? 1 : 0) << " rev=" << sr << " cho=" << sc << " send3=" << s3 << " send4=" << s4 << " sendpre=" << pre << " mon=" << (mon ? 1 : 0) << "\n";
        for (const Take& t : c.takes) {
            if (t.offset > 0 || t.length > 0) o << "atake2 " << ch << ' ' << t.start << ' ' << t.offset << ' ' << t.length << ' ' << t.file << "\n";       // a trimmed or split take (older versions skip this line)
            else                              o << "atake " << ch << ' ' << t.start << ' ' << t.file << "\n";
        }
    }
    return o.str();
}

void parse_line(const std::string& key, std::istream& in, Parsed& p) {
    int ch = -1;
    if (!(in >> ch) || ch < 0 || ch >= CHANNELS) return;
    if (key == "arec") {
        std::string kv;
        while (in >> kv) {
            const size_t e = kv.find('=');
            if (e == std::string::npos) continue;
            const std::string k = kv.substr(0, e);
            double v = 0;
            try { v = std::stod(kv.substr(e + 1)); } catch (...) { continue; }
            if (!std::isfinite(v)) continue;
            if (k == "level") p.level[ch] = (float)std::clamp(v, 0.0, 2.0);
            else if (k == "balance") p.balance[ch] = (float)std::clamp(v, -1.0, 1.0);
            else if (k == "mute") p.mute[ch] = v != 0;
            else if (k == "rev") p.send_rev[ch] = (float)std::clamp(v, 0.0, 1.0);
            else if (k == "cho") p.send_cho[ch] = (float)std::clamp(v, 0.0, 1.0);
            else if (k == "send3") p.send_x[ch][0] = (float)std::clamp(v, 0.0, 1.0);
            else if (k == "send4") p.send_x[ch][1] = (float)std::clamp(v, 0.0, 1.0);
            else if (k == "sendpre") p.send_pre[ch] = (int)std::clamp(v, 0.0, (double)((1 << NUM_AUX) - 1));
            else if (k == "mon") p.monitor[ch] = v != 0;
        }
    } else if (key == "atake" || key == "atake2") {
        int64_t start = 0, offset = 0, length = 0;
        std::string file;
        if (!(in >> start)) return;
        if (key == "atake2" && (!(in >> offset >> length) || offset < 0 || length < 0 || offset > (int64_t)1 << 40 || length > (int64_t)1 << 40)) return;
        std::getline(in >> std::ws, file);
        while (!file.empty() && (file.back() == '\r' || file.back() == ' ')) file.pop_back();
        if (file.empty() || file.size() > 200 || file.find('/') != std::string::npos || file.find('\\') != std::string::npos) return;   // a name, never a path
        if (start < 0 || start > (int64_t)1 << 40) return;
        Take t;  t.file = file;  t.start = start;  t.offset = offset;  t.length = length;
        p.takes[ch].push_back(std::move(t));
    }
}

std::string apply(Parsed& p) {
    std::string warn;
    for (int ch = 0; ch < CHANNELS; ++ch) {
        Chan& c = g_chan[ch];
        c.level = p.level[ch];  c.balance = p.balance[ch];  c.mute = p.mute[ch];
        g_rec_send[ch][FX_REVERB] = p.send_rev[ch];  g_rec_send[ch][FX_CHORUS] = p.send_cho[ch];  g_rec_mon[ch] = p.monitor[ch];
        for (int k = 2; k < NUM_AUX; ++k) g_rec_send[ch][k] = p.send_x[ch][k - 2];
        for (int k = 0; k < NUM_AUX; ++k) g_rec_send_pre[ch][k] = (p.send_pre[ch] >> k & 1) != 0;
        c.takes.clear();  undo_clear();
        for (Take& t : p.takes[ch]) {
            const std::string path = (std::filesystem::path(folder()) / t.file).string();
            std::string w;
            const Take* same = nullptr;                                          // split takes share one file: read it once
            for (const Chan& oc : g_chan) for (const Take& o : oc.takes) if (!same && o.file == t.file && o.data) same = &o;
            if (same) { t.data = same->data;  t.peaks = same->peaks; }
            else t.data = read_wav(path, &w);
            if (!t.data) warn += (warn.empty() ? "" : "; ") + t.file + " is missing or unreadable";
            else { fit(t, t.data->frames());  if (!t.peaks) t.peaks = make_peaks(*t.data);  if (!w.empty()) warn += (warn.empty() ? "" : "; ") + t.file + ": " + w; }
            c.takes.push_back(std::move(t));                         // a missing file stays in the list, so saving again keeps the line
        }
    }
    push();
    if (!warn.empty()) warn = "Audio takes: " + warn;
    return warn;
}

uint64_t fingerprint() {
    uint64_t h = 0xA5A5A5A5DEADBEEFull;
    auto mix = [&h](uint64_t v) { h = (h ^ v) * 0xFF51AFD7ED558CCDull;  h ^= h >> 32; };
    auto bits = [](float v) { uint32_t u;  std::memcpy(&u, &v, 4);  return (uint64_t)u; };
    for (int ch = 0; ch < CHANNELS; ++ch) {
        const Chan& c = g_chan[ch];
        bool any_send = false;  for (int k = 0; k < NUM_AUX; ++k) any_send = any_send || g_rec_send[ch][k].load() != 0.0f || g_rec_send_pre[ch][k].load();
        if (c.takes.empty() && c.level == 1.0f && c.balance == 0.0f && !c.mute && !any_send && !g_rec_mon[ch].load()) continue;
        for (int k = 2; k < NUM_AUX; ++k) { mix(bits(g_rec_send[ch][k].load()));  mix(g_rec_send_pre[ch][k].load() ? 1 : 0); }
        mix(g_rec_send_pre[ch][0].load() ? 3 : 0);  mix(g_rec_send_pre[ch][1].load() ? 5 : 0);
        mix(0xA00000000ull + (uint64_t)ch);  mix(bits(c.level));  mix(bits(c.balance));  mix(c.mute ? 1 : 0);  mix(bits(g_rec_send[ch][FX_REVERB].load()));  mix(bits(g_rec_send[ch][FX_CHORUS].load()));  mix(g_rec_mon[ch].load() ? 7 : 0);
        for (const Take& t : c.takes) { mix((uint64_t)t.start);  mix((uint64_t)t.offset);  mix((uint64_t)t.length);  for (unsigned char x : t.file) mix(x); }
    }
    return h;
}

}  // namespace arec
