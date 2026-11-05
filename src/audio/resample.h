// Sample-rate conversion for the .wav export (header-only, no dependencies, so it can be tested on its own).
//
// A streaming polyphase resampler for interleaved stereo: a Kaiser-windowed sinc, 48 taps (24 input samples either side of
// each output sample), about -90 dB of aliasing, flat to 20 kHz when the input is 44.1 kHz. The output sample n sits exactly at
// input time n * in / out, so nothing is shifted: the first output frame lines up with the first input frame, and the output
// is as long as the input says (ceil(frames * out / in)). Feed it any number of frames at a time, then call finish().
// When the two rates are equal it just passes the audio through.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <vector>

class Resampler {
public:
    static constexpr int HALF = 24;                          // taps either side of the centre (input samples)

    void init(int in_rate, int out_rate) {
        pass_ = in_rate == out_rate;
        if (pass_) return;
        const int g = std::gcd(in_rate, out_rate);
        a_ = (uint64_t)(in_rate / g);  b_ = (uint64_t)(out_rate / g);
        // cutoff in cycles per input sample: just under the lower Nyquist
        const double fc = 0.5 * 0.95 * std::min(1.0, (double)out_rate / (double)in_rate);
        const double beta = 9.0;
        table_.assign((size_t)b_ * 2 * HALF, 0.0f);
        for (uint64_t p = 0; p < b_; ++p) {
            const double f = (double)p / (double)b_;         // the output sample sits f of the way past input sample i
            double sum = 0.0;
            std::vector<double> h(2 * HALF);
            for (int k = 0; k < 2 * HALF; ++k) {
                const double d = (double)(k - HALF + 1) - f;   // distance from the output sample to input sample i + (k - HALF + 1)
                const double x = 2.0 * fc * d;
                const double s = std::fabs(x) < 1.0e-12 ? 1.0 : std::sin(M_PI * x) / (M_PI * x);
                const double r = d / (double)HALF;
                const double w = std::fabs(r) >= 1.0 ? 0.0 : bessel_i0(beta * std::sqrt(1.0 - r * r)) / bessel_i0(beta);
                h[(size_t)k] = 2.0 * fc * s * w;
                sum += h[(size_t)k];
            }
            for (int k = 0; k < 2 * HALF; ++k) table_[(size_t)p * 2 * HALF + (size_t)k] = (float)(h[(size_t)k] / sum);   // unity gain at DC
        }
        buf_.assign(2 * (size_t)HALF, 0.0f);                 // H frames of silence before the first input frame
        abs0_ = -(int64_t)HALF;
    }

    // Takes `frames` interleaved stereo frames; calls emit(const float* out, int frames) with the output made ready (false from emit: stop).
    template <class F> bool push(const float* in, int frames, F&& emit) {
        if (pass_) return frames <= 0 ? true : emit(in, frames);
        buf_.insert(buf_.end(), in, in + 2 * (size_t)frames);
        total_in_ += (uint64_t)frames;
        return run(false, emit);
    }
    // After the last push: flushes the tail (the input is treated as followed by silence).
    template <class F> bool finish(F&& emit) {
        if (pass_) return true;
        return run(true, emit);
    }

private:
    static double bessel_i0(double x) {
        double sum = 1.0, term = 1.0;
        for (int k = 1; k < 60; ++k) { term *= (x / (2.0 * k)) * (x / (2.0 * k));  sum += term;  if (term < 1.0e-16 * sum) break; }
        return sum;
    }

    template <class F> bool run(bool last, F& emit) {
        constexpr int OUT_CHUNK = 2048;
        float out[2 * OUT_CHUNK];
        int have = 0;
        for (;;) {
            const uint64_t i = (n_ * a_) / b_, p = (n_ * a_) % b_;       // output n lies between input i and i + 1, p / b of the way
            if (i >= total_in_) break;                                    // all the song's time has an output
            const int64_t need = (int64_t)i + HALF;                       // the last input frame this output uses
            const int64_t have_abs = abs0_ + (int64_t)(buf_.size() / 2) - 1;
            if (need > have_abs) {
                if (!last) break;
                buf_.insert(buf_.end(), 2 * (size_t)std::min<int64_t>(need - have_abs, 4096), 0.0f);   // the end: silence
                continue;
            }
            const float* t = &table_[(size_t)p * 2 * HALF];
            const float* x = &buf_[2 * (size_t)((int64_t)i - HALF + 1 - abs0_)];
            float l = 0.0f, r = 0.0f;
            for (int k = 0; k < 2 * HALF; ++k) { l += t[k] * x[2 * k];  r += t[k] * x[2 * k + 1]; }
            out[2 * have] = l;  out[2 * have + 1] = r;
            ++n_;
            if (++have == OUT_CHUNK) { if (!emit(out, have)) return false;  have = 0; }
        }
        if (have > 0 && !emit(out, have)) return false;
        // forget what no later output needs (frames before i - HALF + 1)
        const int64_t keep_from = (int64_t)((n_ * a_) / b_) - HALF + 1;
        const int64_t drop = keep_from - abs0_;
        if (drop > 4096) { buf_.erase(buf_.begin(), buf_.begin() + 2 * (size_t)drop);  abs0_ += drop; }
        return true;
    }

    bool pass_ = true;
    uint64_t a_ = 1, b_ = 1;                // in / out reduced: output n is at input time n * a / b
    uint64_t n_ = 0;                        // next output frame
    uint64_t total_in_ = 0;                 // input frames received
    int64_t  abs0_ = 0;                     // absolute input index of buf_[0]
    std::vector<float> buf_;                // interleaved stereo input, from abs0_
    std::vector<float> table_;              // b phases x 2 * HALF taps
};
