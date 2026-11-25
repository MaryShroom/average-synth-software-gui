// A sample instrument for one channel (header-only, no dependencies, so it can be tested on its own): one or more recorded or imported sounds (zones) that are
// played on the keys, speeded up or slowed down (or shifted) to make each pitch. Used by the SfInst layer (waste.cpp) instead of the soundfont voices when a channel has a Patch.
//
// Patch (what the user edits): the sound, the key where it plays at its own pitch (root) with a fine tune, an optional loop (the sound repeats a part of
// itself while a key is held; the join is crossfaded so it does not click), an attack / decay / sustain / release envelope, a volume and a key range.
// Keys (the player): 32 voices, note on / off, the sustain pedal, pitch bend and tuning, and a render() that ADDS to the buffer it is given.
// Not thread-safe: the caller (audio.cpp) holds its audio mutex around every call.
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "sampler.h"

namespace smp {

// The keys that are down on a channel, in the order they were pressed (legato portamento: when the newest one is let go while an older one is still down, the note slides back to it).
struct HeldKeys {
    int k[24];  int n = 0;
    void remove(int key) { int j = 0;  for (int i = 0; i < n; ++i) if (k[i] != key) k[j++] = k[i];  n = j; }
    void push(int key) { remove(key);  if (n == 24) { for (int i = 1; i < n; ++i) k[i - 1] = k[i];  --n; }  k[n++] = key; }
    void clear() { n = 0; }
    int  top() const { return k[n - 1]; }
};

// One sound of the instrument: the data, the part that plays, the key where it plays at its own pitch, an optional loop, a volume, and the keys it answers.
struct Zone {
    std::shared_ptr<const Data> data;               // interleaved stereo
    int    data_rate = 44100;                       // the rate the data was decoded at
    double start = 0.0, end = 0.0;                  // the part of the data that plays, in frames (end <= start: to the end of the data)
    int    root = 60;                               // MIDI key that plays the sound at its own pitch
    float  fine = 0.0f;                             // cents, -100..+100
    bool   loop = false;
    double loop_start = 0.0, loop_end = 0.0;        // frames of the data
    float  gain = 1.0f;                             // 0..4
    float  scale = 100.0f;                          // cents per key away from the root (100 normal, 0 none)
    int    lo = 0, hi = 127;                        // the keys that play it (zones may overlap: they then play together)
    int    vlo = 1, vhi = 127;                      // the velocities that play it (a soft and a hard recording of the same note: velocity layers)
    bool ok() const { return data && data->frames() > 1; }
};

// The instrument of a channel: one or more zones (a multisample: a different recording for each part of the keyboard) and what is the same for all of them.
struct Patch {
    std::vector<Zone> zones;
    bool   formant = false;                         // Shift (smooth) only: keep the sound's own spectral envelope (its formants) while the pitch moves
    int    shift = 0;                               // 0 Pitch: the sound is speeded up / slowed down to make each pitch (high keys are short). 1 Shift (fast): the pitch changes but the length stays (two grains). 2 Shift (smooth): the same with a phase vocoder
    float  attack = 0.005f, decay = 0.3f, sustain = 1.0f, release = 0.25f;   // seconds, seconds, level 0..1, seconds
    // filter and pitch envelope (the same for every sound of the channel). The filter is a resonant low pass: cutoff (Hz; 20000 and no filter envelope = off), resonance 0..1,
    // and an envelope that moves the cutoff by fenv octaves at the note start and falls back over fdec seconds. The pitch envelope bends each note by penv semitones at its start and falls back over pdec seconds.
    float  cutoff = 20000.0f, reso = 0.0f, fenv = 0.0f, fdec = 0.5f, penv = 0.0f, pdec = 0.1f;
    std::string name;
    bool ok() const { for (const Zone& z : zones) if (z.ok()) return true;  return false; }
};

// "Shift (smooth)": a phase vocoder per voice, working at the data rate. A 2048-point FFT every 512 frames (4x overlap, Hann window) gives each bin's magnitude and true
// frequency; the bins move to ratio x their place with their frequencies scaled and new phases are summed up, then the frames are overlap-added. The sound keeps
// its speed and length and holds its tone much better than the grains of "Shift (fast)" on big shifts. The input is read at random from the sound (so loops work);
// the output ring is read at the data speed. It starts 2048 frames before the sound (silence) so that the sound itself is complete from its first frame; that costs
// a burst of 5 frames at the first sample of a voice. Same scheme as the Pitch effect's Smooth mode (fx_more.h), with a per-hop leveller instead of a delay line.
struct Pv {
    static constexpr int N = 2048, OS = 4, HOP = N / OS, NB = N / 2, RING = 16384;
    static constexpr int MAXPK = NB / 2 + 2;
    float in[2][N], acc[2][2 * N], last[2][NB + 1], ob[2][RING];
    int pkp[2][MAXPK], npk[2], cp[MAXPK];  float pkt[2][MAXPK], ct[MAXPK];     // the partials of the last frame (bin, output phase) for each channel
    float ph[NB + 1], mg[NB + 1], ymg[NB + 1];
    float ws[2 * N], af[NB + 1], xre[2][NB + 1], xim[2][NB + 1], yre[2][NB + 1], yim[2][NB + 1];
    bool silent_first = true;
    long wr = 0, hop = 0;  double rp = 0.0, a0 = 0.0;  float pe_i = 0.0f, pe_o = 0.0f, g = 1.0f;
    static constexpr float PI = 3.14159265358979f;

    void reset(double start, bool silent) {
        std::memset(acc, 0, sizeof acc);  std::memset(last, 0, sizeof last);  npk[0] = npk[1] = 0;
        silent_first = silent;  wr = hop = 0;  a0 = start - N;  rp = N;  pe_i = pe_o = 0.0f;  g = 1.0f;
    }
    struct Tab { float cs[N / 2], sn[N / 2], hann[N];
        Tab() { for (int i = 0; i < N / 2; ++i) { cs[i] = std::cos(2.0f * PI * (float)i / (float)N);  sn[i] = std::sin(2.0f * PI * (float)i / (float)N); }
                for (int i = 0; i < N; ++i) hann[i] = 0.5f - 0.5f * std::cos(2.0f * PI * (float)i / (float)N); } };
    static const Tab& tab() { static const Tab t;  return t; }
    static void fft(float* d, int sign) {                           // in place, interleaved re / im, N points (sign -1 forward, +1 inverse)
        const Tab& t = tab();
        for (int i = 1, j = 0; i < N; ++i) {
            int bit = N >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) { std::swap(d[2 * i], d[2 * j]);  std::swap(d[2 * i + 1], d[2 * j + 1]); }
        }
        for (int len = 2; len <= N; len <<= 1) {
            const int half = len >> 1, step = N / len;
            for (int i = 0; i < N; i += len)
                for (int k = 0; k < half; ++k) {
                    const float wr_ = t.cs[k * step], wi = sign * t.sn[k * step];
                    const int a = 2 * (i + k), b = 2 * (i + k + half);
                    const float tr = d[b] * wr_ - d[b + 1] * wi, ti = d[b] * wi + d[b + 1] * wr_;
                    d[b] = d[a] - tr;  d[b + 1] = d[a + 1] - ti;
                    d[a] += tr;  d[a + 1] += ti;
                }
        }
    }
    static float fatan2(float y, float x) {                         // atan2 to about 1e-5
        const float ax = std::fabs(x), ay = std::fabs(y), mx = std::max(ax, ay), mn = std::min(ax, ay);
        if (mx == 0.0f) return 0.0f;
        const float a = mn / mx, s = a * a;
        float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
        if (ay > ax) r = 1.57079633f - r;
        if (x < 0.0f) r = PI - r;
        return y < 0.0f ? -r : r;
    }
    static float fsin(float x) {                                    // sin for x in -pi .. 3pi/2, to about 4e-6
        if (x > 1.57079633f) x = PI - x;  else if (x < -1.57079633f) x = -PI - x;
        const float s = x * x;
        return x * (1.0f + s * (-0.16666667f + s * (0.0083333333f + s * (-0.00019841270f + s * 0.0000027557319f))));
    }
    // one more frame: reads N input frames through at(pos, l, r), adds the shifted frame into the output and finishes HOP output frames. Both channels go through one
    // complex FFT each way (left as the real part, right as the imaginary part), so a frame costs two FFTs.
    // Formants kept (keep = true): the spectral envelope is read from the partials of the frame (their loudness, with the tiny ones next to a loud one left out, joined by
    // straight lines in dB), and every partial that is moved to ratio x its place is scaled by envelope(new place) / envelope(old place): the shifted sound has the colour of the
    // original (a voice shifted up does not turn into a chipmunk), the partials only change their pitch.
    template <class At> void run_hop(At& at, float ratio, float rate, bool keep = false) {
        const Tab& t = tab();
        const double A = a0 + (double)hop * HOP;
        float fin[2][HOP], ein = 0.0f, eout = 0.0f;
        if (hop == 0 && silent_first) {                             // the lead-in is silence: nothing to analyse (the phases start at 0)
            std::memset(fin, 0, sizeof fin);
        } else {
            for (int i = 0; i < N; ++i) { float l, r;  at(A + (double)i, l, r);  in[0][i] = l;  in[1][i] = r;  ws[2 * i] = l * t.hann[i];  ws[2 * i + 1] = r * t.hann[i]; }
            for (int c = 0; c < 2; ++c) for (int k = 0; k < HOP; ++k) ein += in[c][k] * in[c][k];
            fft(ws, -1);
            for (int k = 0; k <= NB; ++k) {                         // split the two channels
                const int j = (N - k) & (N - 1);
                const float zr = ws[2 * k], zi = ws[2 * k + 1], jr = ws[2 * j], ji = ws[2 * j + 1];
                xre[0][k] = 0.5f * (zr + jr);  xim[0][k] = 0.5f * (zi - ji);
                xre[1][k] = 0.5f * (zi + ji);  xim[1][k] = 0.5f * (jr - zr);
            }
            const float expct = 2.0f * PI / (float)OS;
            for (int c = 0; c < 2; ++c) {
                for (int k = 0; k <= NB; ++k) {                     // analysis: the true frequency of each bin (in bins)
                    const float re = xre[c][k], im = xim[c][k];
                    mg[k] = re * re + im * im;
                    const float phase = fatan2(im, re);
                    float tmp = phase - last[c][k];  last[c][k] = phase;
                    tmp -= (float)k * expct;
                    long qpd = (long)(tmp / PI);
                    qpd += qpd >= 0 ? (qpd & 1) : -(qpd & 1);
                    tmp -= PI * (float)qpd;
                    tmp = (float)OS * tmp / (2.0f * PI);
                    ph[k] = phase;  af[k] = (float)k + tmp;
                }
                int n = 0;                                          // the peaks (partials): bins louder than the two on each side
                for (int k = 2; k <= NB - 2 && n < MAXPK; ++k)
                    if (mg[k] > 1.0e-14f && mg[k] > mg[k - 1] && mg[k] > mg[k + 1] && mg[k] > mg[k - 2] && mg[k] > mg[k + 2]) cp[n++] = k;
                std::fill(yre[c], yre[c] + NB + 1, 0.0f);  std::fill(yim[c], yim[c] + NB + 1, 0.0f);  std::fill(ymg, ymg + NB + 1, 0.0f);
                float gj[MAXPK];
                for (int j = 0; j < n; ++j) gj[j] = 1.0f;
                if (keep && n > 1 && std::fabs(ratio - 1.0f) > 1.0e-3f) {
                    static constexpr float LOWEST = 0.01f;                     // (power: -20 dB) a peak this far under a loud neighbour is a side lobe or noise, not the envelope
                    const int FW = std::max(6, (int)(300.0f * (float)N / rate));      // "next to": about 300 Hz
                    float nx[MAXPK], ny[MAXPK];  int nn = 0;
                    for (int j = 0; j < n; ++j) {
                        const float a = mg[cp[j]];  float mx = a;
                        for (int i = j - 1; i >= 0 && cp[j] - cp[i] <= FW; --i) mx = std::max(mx, mg[cp[i]]);
                        for (int i = j + 1; i < n && cp[i] - cp[j] <= FW; ++i) mx = std::max(mx, mg[cp[i]]);
                        if (a >= LOWEST * mx) { nx[nn] = (float)cp[j];  ny[nn] = 0.5f * std::log(a);  ++nn; }
                    }
                    if (nn > 1) {
                        int ia = 0, ib = 0;
                        auto env = [&](float x, int& ip) {
                            if (x <= nx[0]) return ny[0];
                            if (x >= nx[nn - 1]) return ny[nn - 1];
                            while (ip + 1 < nn && nx[ip + 1] <= x) ++ip;
                            return ny[ip] + (x - nx[ip]) / (nx[ip + 1] - nx[ip]) * (ny[ip + 1] - ny[ip]);
                        };
                        for (int j = 0; j < n; ++j) {
                            const float x0 = (float)cp[j], x1 = (float)((long)((float)cp[j] * ratio + 0.5f));
                            gj[j] = std::clamp(std::exp(env(x1, ib) - env(x0, ia)), 0.05f, 20.0f);
                        }
                    }
                }
                int jp = 0;
                for (int j = 0; j < n; ++j) {
                    const int p = cp[j];
                    while (jp + 1 < npk[c] && std::abs(pkp[c][jp + 1] - p) <= std::abs(pkp[c][jp] - p)) ++jp;
                    float th = ph[p];                               // a new partial starts with the phase it has; one that goes on keeps adding its (scaled) frequency
                    if (hop > 0 && npk[c] > 0 && std::abs(pkp[c][jp] - p) <= 2) th = pkt[c][jp] + 2.0f * PI * (af[p] * ratio) / (float)OS;
                    th -= 2.0f * PI * std::floor(th / (2.0f * PI) + 0.5f);          // (kept small, so a long note does not lose its precision)
                    ct[j] = th;
                    if (hop == 0) continue;                         // the first frame only gives the start phases
                    // the partial and the bins around it (up to halfway to the next partial) move together, keeping their phases relative to the peak: that is what keeps a sine a clean sine
                    const long q = (long)((float)p * ratio + 0.5f);  const int d = (int)q - p;
                    float rot = th - ph[p];  rot -= 2.0f * PI * std::floor(rot / (2.0f * PI) + 0.5f);
                    const float cr = fsin(1.57079633f - rot), ci = fsin(rot);
                    const int lo = j == 0 ? 0 : (cp[j - 1] + p) / 2 + 1, hi = j == n - 1 ? NB : (p + cp[j + 1]) / 2;
                    for (int k = lo; k <= hi; ++k) {
                        const int k2 = k + d;
                        if (k2 < 0 || k2 > NB || mg[k] <= ymg[k2]) continue;
                        ymg[k2] = mg[k];
                        yre[c][k2] = 2.0f * gj[j] * (xre[c][k] * cr - xim[c][k] * ci);  yim[c][k2] = 2.0f * gj[j] * (xre[c][k] * ci + xim[c][k] * cr);
                    }
                }
                npk[c] = n;  for (int j = 0; j < n; ++j) { pkp[c][j] = cp[j];  pkt[c][j] = ct[j]; }
                yim[c][0] = yim[c][NB] = 0.0f;                      // (a real signal)
            }
            if (hop > 0) {
                for (int k = 0; k <= NB; ++k) { ws[2 * k] = yre[0][k] - yim[1][k];  ws[2 * k + 1] = yim[0][k] + yre[1][k]; }          // Z = YL + i YR
                for (int k = NB + 1; k < N; ++k) { const int j = N - k;  ws[2 * k] = yre[0][j] + yim[1][j];  ws[2 * k + 1] = -yim[0][j] + yre[1][j]; }   // (the mirror half)
                fft(ws, +1);
                for (int k = 0; k < N; ++k) {
                    const float w = t.hann[k] / ((float)NB * (float)OS * 1.5f);                   // (1.5 = the sum of the squared Hann windows at 4x overlap)
                    acc[0][k] += w * ws[2 * k];  acc[1][k] += w * ws[2 * k + 1];
                }
            }
        }
        for (int c = 0; c < 2; ++c) {
            for (int k = 0; k < HOP; ++k) { if (!(hop == 0 && silent_first)) fin[c][k] = acc[c][k];  eout += fin[c][k] * fin[c][k]; }
            std::memmove(acc[c], acc[c] + HOP, N * sizeof(float));
        }
        // the leveller: the finished frames are brought to the level of the input they stand for (slowly: about 150 ms)
        const float kk = 1.0f - std::exp(-(float)HOP / (0.15f * rate));
        pe_i += kk * (ein - pe_i);  pe_o += kk * (eout - pe_o);
        const float gn = std::clamp(std::sqrt((pe_i + 1.0e-9f) / (pe_o + 1.0e-9f)), 0.5f, 2.0f);
        for (int k = 0; k < HOP; ++k) {
            const float gg = g + (gn - g) * ((float)(k + 1) / (float)HOP);
            for (int c = 0; c < 2; ++c) ob[c][(wr + k) & (RING - 1)] = fin[c][k] * gg;
        }
        g = gn;  wr += HOP;  ++hop;
    }
    void get(double pos, float& l, float& r) const {                // 4-point Hermite on the ring
        const long i = (long)pos;  const float f = (float)(pos - (double)i);
        for (int c = 0; c < 2; ++c) {
            const float y0 = ob[c][(i - 1) & (RING - 1)], y1 = ob[c][i & (RING - 1)], y2 = ob[c][(i + 1) & (RING - 1)], y3 = ob[c][(i + 2) & (RING - 1)];
            const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
            (c ? r : l) = ((c3 * f + c2) * f + c1) * f + y1;
        }
    }
};

class Keys {
public:
    static constexpr int VOICES = 32;

    void set_patch(std::shared_ptr<const Patch> p) {
        for (V& v : v_) v.on = false;
        patch_ = std::move(p);
        const bool smooth = patch_ && patch_->shift == 2;                           // (allocated here, not in the audio callback)
        for (V& v : v_) { if (smooth && !v.pv) v.pv.reset(new Pv);  else if (!smooth && v.pv) v.pv.reset(); }
    }
    const std::shared_ptr<const Patch>& patch() const { return patch_; }
    bool active() const { return patch_ && patch_->ok(); }
    void set_rate(int out_rate) { out_rate_ = std::max(8000, out_rate); }
    void set_volume(float v) { vol_ = v; }
    void set_pan(float p01) { pan_ = std::clamp(p01, 0.0f, 1.0f); }
    void set_tuning(float semis) { tune_ = semis; }
    void set_bend(float semis) { bend_ = semis; }
    void set_porta(float seconds) { porta_s_ = seconds; }
    void set_next_from(int key, float seconds) { next_from_ = key;  next_from_s_ = seconds; }          // MIDI CC 84: the next note glides from this key, once
    void set_oneshot(bool on) { oneshot_ = on; }                          // one-shot keys: a key up does not end a sound that does not loop (it plays to its end); a looping one ends as usual
    void set_porta_legato(bool on) { porta_legato_ = on; }           // portamento only between overlapping keys: the held note slides, no new attack           // portamento: a new note glides from the last key in this time (0 = off)
    void set_sustain(bool on) {
        sustain_ = on;
        if (!on) for (V& v : v_) if (v.on && v.held_by_pedal) { v.held_by_pedal = false;  begin_release(v); }
    }

    // velocity 1..127
    void note_on(int key, int velocity) {
        if (!active()) return;
        int prev_key = last_key_;  last_key_ = key;
        float pt = porta_s_;
        bool from_cc = false;
        if (next_from_ >= 0) { from_cc = true;  prev_key = next_from_;  if (pt <= 0.0f) pt = next_from_s_;  next_from_ = -1; }
        held_.push(key);
        if (porta_legato_ && pt > 0.0f && prev_key >= 0 && prev_key != key) {      // legato: the last key is still down, so its note slides to this key (no new attack)
            int moved = 0;
            for (V& v : v_) if (v.on && v.key == prev_key && v.stage != REL && !v.held_by_pedal) {
                v.glide += (double)(v.key - key) * 100.0;  v.key = key;
                v.glide_step = std::fabs(v.glide) / ((double)pt * out_rate_);
                ++moved;
            }
            if (moved) return;
        }
        if (porta_legato_ && !from_cc) prev_key = -1;                                       // Legato: a key that did not slide the held note is a plain note (CC 84 still glides)
        // every zone that answers this key and this velocity (usually one). If the keys have a sound but none for this velocity (a gap between the layers), the layer nearest in velocity plays.
        const int vel_in = std::clamp(velocity, 1, 127);
        int fallback = -1, fb_dist = 1000, started = 0;
        for (int zi = 0; zi < (int)patch_->zones.size(); ++zi) {
            const Zone& z = patch_->zones[zi];
            if (!z.ok() || key < z.lo || key > z.hi) continue;
            if (vel_in < z.vlo || vel_in > z.vhi) { const int dd = vel_in < z.vlo ? z.vlo - vel_in : vel_in - z.vhi;  if (dd < fb_dist) { fb_dist = dd;  fallback = zi; }  continue; }
            ++started;  start_zone(zi, key, velocity, prev_key, pt);
        }
        if (!started && fallback >= 0) start_zone(fallback, key, velocity, prev_key, pt);
    }
private:
    void start_zone(int zi, int key, int velocity, int prev_key, float pt) {
        {
            const Zone& z = patch_->zones[zi];
            V* t = nullptr;
            for (V& v : v_) if (!v.on) { t = &v;  break; }
            if (!t) {                                                               // all busy: the quietest voice in its release, else the oldest
                for (V& v : v_) if (v.stage == REL && (!t || v.level < t->level)) t = &v;
                if (!t) for (V& v : v_) if (!t || v.age < t->age) t = &v;
            }
            V& v = *t;
            v.on = true;  v.key = key;  v.zone = zi;  v.pos = z.start > 0.0 ? std::min(z.start, (double)z.data->frames() - 2.0) : 0.0;  v.ph = 0.0;  v.stage = ATT;  v.level = 0.0f;  v.held_by_pedal = false;  v.pv_on = false;  v.age = ++age_;
            v.glide = 0.0;  v.glide_step = 0.0;  v.fe = v.pe = 1.0f;  v.ic1[0] = v.ic1[1] = v.ic2[0] = v.ic2[1] = 0.0f;
            if (pt > 0.0f && prev_key >= 0 && prev_key != key) { v.glide = (prev_key - key) * 100.0;  v.glide_step = std::fabs(v.glide) / ((double)pt * out_rate_); }
            v.vel = std::pow(std::clamp(velocity, 1, 127) / 127.0f, 1.6f);
            v.fade_in = 32;
        }
    }
public:
    void note_off(int key) {
        held_.remove(key);
        if (porta_legato_ && porta_s_ > 0.0f && held_.n > 0) {                             // legato: another key is still down, so the note slides back to it instead of ending
            const int top = held_.top();  int moved = 0;
            for (V& v : v_) if (v.on && v.key == key && v.stage != REL && !v.held_by_pedal) {
                v.glide += (double)(v.key - top) * 100.0;  v.key = top;
                v.glide_step = std::fabs(v.glide) / ((double)porta_s_ * out_rate_);
                ++moved;
            }
            if (moved) { last_key_ = top;  return; }
        }
        for (V& v : v_) if (v.on && v.key == key && v.stage != REL && !v.held_by_pedal) {
            if (oneshot_ && patch_ && v.zone >= 0 && v.zone < (int)patch_->zones.size() && !patch_->zones[v.zone].loop) continue;      // one-shot: a sound that does not loop plays out
            if (sustain_) v.held_by_pedal = true; else begin_release(v);
        }
    }
    void all_off() { held_.clear();  for (V& v : v_) if (v.on) { v.held_by_pedal = false;  begin_release(v); } }       // every key up (the sound rings out its release)
    void sounds_off() { held_.clear();  for (V& v : v_) if (v.on) { v.stage = REL;  v.fast = true;  v.held_by_pedal = false; } }   // every voice ends in about 10 ms
    void set_offline(bool on) { offline_ = on; }                       // an export renders faster or slower than real time: no start-up budget (the result must not depend on the clock)
    long deferred_starts() const { return deferred_; }               // (for tests) how many voice starts were pushed to a later block
    int  voices() const { int n = 0;  for (const V& v : v_) n += v.on ? 1 : 0;  return n; }

    void render(float* out, int frames) {
        if (!active()) return;
        const Patch& p = *patch_;
        const float sr = (float)out_rate_;
        const float a_inc = 1.0f / std::max(1.0f, p.attack * sr);
        const float kd = std::exp(-4.6f / std::max(1.0f, p.decay * sr));
        const float kr = std::exp(-4.6f / std::max(1.0f, p.release * sr)), kf = std::exp(-4.6f / (0.010f * sr));
        const float sus = std::clamp(p.sustain, 0.0f, 1.0f);
        const float ang = pan_ * 1.5707963f;
        const float gl = std::cos(ang) * 1.4142135f, gr = std::sin(ang) * 1.4142135f;
        const bool use_f = p.cutoff < 19000.0f || p.fenv != 0.0f, use_pe = p.penv != 0.0f;
        const float kfe = std::exp(-4.6f / std::max(1.0f, p.fdec * sr)), kpe_blk = std::exp(-4.6f * (float)frames / std::max(1.0f, p.pdec * sr));
        const float fres = std::clamp(p.reso, 0.0f, 0.97f), fk = 2.0f - 2.0f * fres, fmax = 0.45f * sr;
        const double tune_ratio = std::pow(2.0, (double)(tune_ + bend_) / 12.0);
        // Shift (smooth): a note's first 5 frames (about 2 FFT pairs each) are computed at its start, so a chord would put them all into one block. The first note of a block
        // starts at once; the next ones start only while the block's start-up work stays under a quarter of the block's time, otherwise they wait for the next block (a
        // few ms, a strum). A fast CPU starts the whole chord at once; a slow one spreads it instead of missing the deadline.
        const bool smooth_blk = p.shift == 2 && !offline_;
        const auto t_blk = smooth_blk ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
        const double start_budget_us = 0.25e6 * (double)frames / (double)sr;
        int starts = 0;
        for (V& v : v_) {
            if (!v.on) continue;
            if (v.zone < 0 || v.zone >= (int)p.zones.size()) { v.on = false;  continue; }
            const Zone& z = p.zones[v.zone];
            const Data& pcm = *z.data;
            const double n = (double)z.data->frames();
            const double st = std::clamp(z.start, 0.0, n - 2.0);
            const double en = z.end > st + 2.0 ? std::min(z.end, n) : n;
            const double ls = z.loop ? std::clamp(z.loop_start, st, en - 2.0) : st;
            const double le = z.loop ? std::clamp(z.loop_end, ls + 2.0, en) : en;
            const double L = le - ls;
            const double X = z.loop ? std::min({ 0.005 * z.data_rate, ls - st, L * 0.5 }) : 0.0;   // the crossfade over the join: 5 ms at most
            const double base = (double)z.data_rate / (double)out_rate_;                          // data frames per output frame at the original speed
            const float base_gain = z.gain * vol_;
            const double W = 0.045 * z.data_rate;                                                 // shift mode: the length of a grain (45 ms)
            // one reading of the sound at any position: the loop wraps (and its join is blended), outside the played part is silence
            auto at = [&](double pos, float& l, float& r) {
                if (z.loop) {
                    if (pos >= le) pos = ls + std::fmod(pos - ls, L);
                    read(pcm, n, pos, l, r);
                    if (X > 0.0 && pos >= le - X) {
                        const float m = (float)((pos - (le - X)) / X);
                        float l2, r2;  read(pcm, n, pos - L, l2, r2);
                        l = l * (1.0f - m) + l2 * m;  r = r * (1.0f - m) + r2 * m;
                    }
                } else if (pos < st || pos >= en) { l = r = 0.0f; }
                else read(pcm, n, pos, l, r);
            };
            double ratio = tune_ratio * std::pow(2.0, ((double)z.fine / 100.0 + (double)(v.key - z.root) * (double)z.scale / 100.0) / 12.0);   // the pitch ratio of this key
            if (smooth_blk && v.pv && !v.pv_on && std::fabs(ratio - 1.0) >= 1e-6) {               // a voice that has still to start its vocoder
                if (starts > 0 && std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t_blk).count() > start_budget_us) { ++deferred_;  continue; }
                ++starts;
            }
            if (v.glide != 0.0) {                                                                // portamento: a straight slide (in cents) to the key's own pitch
                ratio *= std::pow(2.0, v.glide / 1200.0);
                const double d = v.glide_step * frames;
                v.glide = std::fabs(v.glide) <= d ? 0.0 : v.glide - std::copysign(d, v.glide);
            }
            if (use_pe) { ratio *= std::pow(2.0, (double)(p.penv * v.pe) / 12.0);  v.pe *= kpe_blk; }   // the pitch envelope (per block)
            const double step = p.shift ? base : base * ratio;
            float fa1 = 0, fa2 = 0, fa3 = 0;
            auto atp = [&](double pos, float& l, float& r) { if (pos < st) l = r = 0.0f; else at(pos, l, r); };   // (the lead-in of the smooth shifter is silence)
            const float fratio = (float)ratio, orate = (float)z.data_rate;                                    // how fast the position moves
            const double dph = (ratio - 1.0) * base / W;                                          // shift mode: how fast the grains slide
            for (int i = 0; i < frames; ++i) {
                switch (v.stage) {
                    case ATT: v.level += a_inc;  if (v.level >= 1.0f) { v.level = 1.0f;  v.stage = DEC; }  break;
                    case DEC: v.level = sus + (v.level - sus) * kd;  break;
                    case REL: v.level *= v.fast ? kf : kr;  if (v.level < 1e-4f) { v.on = false; }  break;
                }
                if (!v.on) break;
                if (v.pos >= en && !z.loop) { v.on = false;  break; }
                if (z.loop && v.pos >= le) v.pos -= L;                                            // (the crossfade made the join seamless)
                float l, r;
                if (!p.shift || (std::fabs(ratio - 1.0) < 1e-6 && !v.pv_on)) at(v.pos, l, r);
                else if (p.shift == 2 && v.pv) {                                                  // smooth: the vocoder's output, read at the data speed
                    Pv& pv = *v.pv;
                    if (!v.pv_on) { pv.reset(v.pos, v.pos <= st + 0.5);  v.pv_on = true; }
                    while (pv.wr < (long)pv.rp + 3) pv.run_hop(atp, fratio, orate, p.formant);
                    pv.get(pv.rp, l, r);
                    pv.rp += base;
                } else {                                                                            // two grains half a turn apart, each fading in and out (sin^2: the two add to 1)
                    float l1, r1, l2, r2;
                    double q = v.ph + 0.5;  q -= std::floor(q);
                    at(v.pos + W * (v.ph - 0.5), l1, r1);  at(v.pos + W * (q - 0.5), l2, r2);
                    const float w1 = (float)std::sin(3.14159265358979 * v.ph), w2 = (float)std::sin(3.14159265358979 * q);
                    l = l1 * w1 * w1 + l2 * w2 * w2;  r = r1 * w1 * w1 + r2 * w2 * w2;
                    v.ph += dph;  v.ph -= std::floor(v.ph);
                }
                if (use_f) {                                                                      // resonant low pass (state variable), its cutoff follows the envelope
                    if ((i & 7) == 0) {
                        const float fc = std::clamp(p.cutoff * std::exp2(p.fenv * v.fe), 20.0f, fmax);
                        const float gg = std::tan(3.14159265f * fc / sr);
                        fa1 = 1.0f / (1.0f + gg * (gg + fk));  fa2 = gg * fa1;  fa3 = gg * fa2;
                    }
                    v.fe *= kfe;
                    float* io[2] = { &l, &r };
                    for (int c = 0; c < 2; ++c) {
                        const float x = *io[c], v3 = x - v.ic2[c], v1 = fa1 * v.ic1[c] + fa2 * v3, v2 = v.ic2[c] + fa2 * v.ic1[c] + fa3 * v3;
                        v.ic1[c] = 2.0f * v1 - v.ic1[c];  v.ic2[c] = 2.0f * v2 - v.ic2[c];  *io[c] = v2;
                    }
                }
                float g = base_gain * v.vel * v.level;
                if (v.fade_in > 0) { g *= 1.0f - (float)v.fade_in / 32.0f;  --v.fade_in; }
                if (!z.loop) { const double left = en - v.pos;  if (left < 96.0) g *= (float)(left / 96.0); }   // the end of the sound fades, no click
                out[2 * i] += l * g * gl;  out[2 * i + 1] += r * g * gr;
                v.pos += step;
            }
        }
    }

private:
    enum Stage { ATT, DEC, REL };
    struct V { float fe = 1.0f, pe = 1.0f, ic1[2] = {0, 0}, ic2[2] = {0, 0};  double glide = 0.0, glide_step = 0.0;  std::unique_ptr<Pv> pv;  bool pv_on = false;  bool on = false, held_by_pedal = false, fast = false;  int key = 0, zone = 0, fade_in = 0;  uint64_t age = 0;  double pos = 0.0, ph = 0.0;  Stage stage = ATT;  float level = 0.0f, vel = 1.0f; };
    static void read(const Data& pcm, double n, double pos, float& l, float& r) {     // 4-point Hermite between the frames
        if (pos < 0.0) pos = 0.0;
        const long i = (long)pos;
        const float f = (float)(pos - (double)i);
        const long last = (long)n - 1;
        const long i0 = std::max(0L, i - 1), i1 = std::min(i, last), i2 = std::min(i + 1, last), i3 = std::min(i + 2, last);
        for (int c = 0; c < 2; ++c) {
            const float y0 = pcm.tap((size_t)i0, c), y1 = pcm.tap((size_t)i1, c), y2 = pcm.tap((size_t)i2, c), y3 = pcm.tap((size_t)i3, c);
            const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
            const float y = ((c3 * f + c2) * f + c1) * f + y1;
            (c ? r : l) = y;
        }
    }
    void begin_release(V& v) { v.stage = REL;  v.fast = false; }
    std::shared_ptr<const Patch> patch_;
    V v_[VOICES];
    int out_rate_ = 44100;
    HeldKeys held_;  bool porta_legato_ = false, oneshot_ = false;  float vol_ = 1.0f, pan_ = 0.5f, tune_ = 0.0f, bend_ = 0.0f, porta_s_ = 0.0f;  int last_key_ = -1, next_from_ = -1;  float next_from_s_ = 0.0f;
    bool sustain_ = false;
    uint64_t age_ = 0;  long deferred_ = 0;  bool offline_ = false;
};

// The pitch of a sound as a MIDI note (a guess from the loudest stretch, by autocorrelation); -1 when it has no clear pitch (noise, drums).
inline int detect_root(const Data& d, int rate) {
    const size_t n = d.frames();
    const int W = 4096, LMIN = std::max(2, rate / 2000), LMAX = std::min(rate / 50, W);
    if (n < (size_t)(W + LMAX + 8)) return -1;
    size_t best = 0;  double be = -1.0;                                   // the loudest window (8 candidates)
    for (int k = 0; k < 8; ++k) {
        const size_t a = (n - W - LMAX) * k / 7;
        double e = 0.0;  for (int i = 0; i < W; ++i) { const float x = d.tap(a + i, 0) + d.tap(a + i, 1);  e += (double)x * x; }
        if (e > be) { be = e;  best = a; }
    }
    if (be < 1e-6) return -1;
    std::vector<float> x(W + LMAX);
    for (int i = 0; i < W + LMAX; ++i) x[i] = 0.5f * (d.tap(best + i, 0) + d.tap(best + i, 1));
    double e0 = 0.0;  for (int i = 0; i < W; ++i) e0 += (double)x[i] * x[i];
    std::vector<double> r(LMAX + 2, 0.0);
    for (int L = LMIN; L <= LMAX; ++L) {
        double c = 0.0, e1 = 0.0;
        for (int i = 0; i < W; ++i) { c += (double)x[i] * x[i + L];  e1 += (double)x[i + L] * x[i + L]; }
        r[L] = c / std::sqrt(std::max(1e-12, e0 * e1));
    }
    double top = 0.0;  for (int L = LMIN; L <= LMAX; ++L) top = std::max(top, r[L]);
    if (top < 0.6) return -1;
    int bl = -1;                                                           // the first strong peak (not a multiple of the true period)
    for (int L = LMIN + 1; L < LMAX; ++L) if (r[L] >= 0.9 * top && r[L] >= r[L - 1] && r[L] >= r[L + 1]) { bl = L;  break; }
    if (bl < 0) return -1;
    const double a = r[bl - 1], b = r[bl], c = r[bl + 1], den = a - 2.0 * b + c;
    const double L = bl + (std::fabs(den) > 1e-12 ? 0.5 * (a - c) / den : 0.0);
    const double f = (double)rate / L;
    const int m = (int)std::lround(69.0 + 12.0 * std::log2(f / 440.0));
    return m >= 0 && m <= 127 ? m : -1;
}

// A recording has silence before the sound and after it. The part that holds sound, in seconds: it starts a little before the first sound and ends a little after the last
// (so the end of a decay is not cut). false when the sound is silent.
inline bool trim_silence(const Data& d, int rate, double& start_s, double& end_s) {
    const size_t n = d.frames();
    if (n < 16 || rate <= 0) return false;
    const float pk = d.peak();
    if (pk < 1e-4f) return false;
    const float t0 = std::max(0.004f, 0.03f * pk), t1 = std::max(0.002f, 0.005f * pk);
    size_t i0 = 0, i1 = n - 1;
    while (i0 < n && std::max(std::fabs(d.tap(i0, 0)), std::fabs(d.tap(i0, 1))) < t0) ++i0;
    while (i1 > i0 && std::max(std::fabs(d.tap(i1, 0)), std::fabs(d.tap(i1, 1))) < t1) --i1;
    if (i0 >= n) return false;
    start_s = std::max(0.0, (double)i0 / rate - 0.010);
    end_s = std::min((double)n / rate, (double)i1 / rate + 0.030);
    return end_s > start_s + 0.02;
}

}  // namespace smp
