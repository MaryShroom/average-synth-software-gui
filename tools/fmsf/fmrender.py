"""Offline FM renderer: one note of a patch -> a mono float array. Sine operators only, phase modulation, exponential decays.
A patch is a list of "stacks" (a modulator that phase-modulates a carrier), the sum of the stacks is the sound.
The sound is made at `oversample` times the sample rate and filtered down, so high modulation indices do not alias.

Looped tail (patch key "loop"): the natural decay is rendered up to `length` seconds; from there the envelopes are frozen (the sound is steady
and periodic) and a loop of a whole number of cycles follows. The soundfont then holds that level for the time the natural part took and lets
it die away with its own decay envelope, so a key held for as long as you like keeps ringing and fades out like the natural sound."""
import math
import numpy as np
from scipy.signal import resample_poly, butter, sosfilt

TWO_PI = 2.0 * math.pi


def note_freq(note):
    return 440.0 * 2.0 ** ((note - 69) / 12.0)


def sample_length(patch, note):
    L = patch['length']
    sec = L['at_60'] * 2.0 ** (-(note - 60) / L.get('halve_per_semitones', 24.0))
    return min(L['max'], max(L['min'], sec))


def loop_length(sr, f0, min_seconds, multiple=1):
    """A loop of N periods whose length in samples is as close to a whole number as possible (so the jump back is seamless)."""
    p = sr / f0
    n0 = max(1, int(math.ceil(min_seconds * sr / p)))
    n0 = int(math.ceil(n0 / multiple)) * multiple               # a ratio like 1.5 or 0.5 needs an even number of cycles to be periodic too
    best = None
    for n in range(n0, n0 + 400 * multiple, multiple):
        l = n * p
        err = abs(l - round(l))
        if best is None or err < best[0] - 1e-9:
            best = (err, int(round(l)))
        if err < 0.01:
            break
    return best[1]


def tail_decay_seconds(patch, note):
    """The decay of the slowest carrier at this key, in seconds for -40 dB: what is left in the looped tail."""
    d = 0.0
    for st in patch['stacks']:
        kdec = st.get('decay_per_octave', 1.0) ** ((note - 60) / 12.0)
        d = max(d, st['car_decay'] * kdec)
    return d


def render_note(patch, note, velocity, sample_rate=None, oversample=4):
    """Returns (samples, loop): loop is None, or (start, end) in samples (the sound is steady and periodic between them)."""
    sr = sample_rate or patch['sample_rate']
    os_ = oversample
    fs = sr * os_
    f0 = note_freq(note)
    lp = patch.get('loop')
    pad = 4000                                                      # extra samples at the end, cut off after filtering (the filter is not exact at the ends)
    if lp:
        ls = int(round(sample_length(patch, note) * sr))            # where the natural part ends and the loop begins
        L = loop_length(sr, f0, lp.get('min_loop', 0.3), lp.get('cycle_multiple', 1))
        total = ls + L + 1
        t_hold = ls / sr
        Ls = L / sr
    else:
        total = int(round(sample_length(patch, note) * sr))
        t_hold = None
    n = (total + pad) * os_
    t = np.arange(n) / fs
    te = np.minimum(t, t_hold) if t_hold is not None else t        # the time the envelopes see: frozen when the loop starts
    vel_c = (velocity / 127.0) ** 2                                 # the touch curve of the patch: the index follows the velocity squared
    mix = np.zeros(n)
    fmts = patch.get('formants')                                    # vowel: [[centre Hz, width Hz, gain], ...] + 'formant_floor'
    fl = patch.get('formant_floor', 0.02)
    for st in patch['stacks']:
        kdec = st.get('decay_per_octave', 1.0) ** ((note - 60) / 12.0)
        car_env = np.exp(-4.6 * te / (st['car_decay'] * kdec))     # 4.6 = -40 dB after car_decay seconds
        mod_env = np.exp(-4.6 * te / (st['mod_decay'] * kdec))
        if st.get('mod_attack'):                                    # the brightness swells in (pads): 1 - e^(-3 t / mod_attack)
            mod_env = mod_env * (1.0 - np.exp(-3.0 * te / st['mod_attack']))
        ib, iv = st['index']
        idx = ib + iv * vel_c
        ks = st.get('key_scale')
        if ks:
            idx *= min(ks['max'], max(ks['min'], 1.0 - (note - 60) * ks['slope']))
        fm = f0 * st['mod_ratio']
        dhz = st.get('detune_hz', 0.0)
        cents = st.get('detune_cents', 0.0)
        if lp and lp.get('snap_detune'):                            # a whole number of beats in the loop, so the beat has no jump at the seam
            if cents:                                               # a detune in cents becomes Hz at this key; when it is less than one beat per loop it is left out (the pitch would only be biased)
                dhz = f0 * st['car_ratio'] * (2.0 ** (cents / 1200.0) - 1.0)
                if round(abs(dhz) * Ls) < 1: dhz = 0.0
                cents = 0.0
            if dhz: dhz = math.copysign(max(1, round(abs(dhz) * Ls)) / Ls, dhz)
        fc = f0 * st['car_ratio'] * 2.0 ** (cents / 1200.0) + dhz   # detune_hz: the same slow beat on every key; detune_cents: the same interval on every key
        mph = TWO_PI * fm * t
        y = mod_env * np.sin(mph)
        fb = st.get('mod_feedback', 0.0)
        if fb:
            for _ in range(8):                                      # y[n] = env * sin(phase + fb * y[n-1]), solved by iteration
                prev = np.concatenate(([0.0], y[:-1]))
                y = mod_env * np.sin(mph + fb * prev)
        gain = st['gain']
        if fmts and st.get('formant'):                              # the gain of a harmonic follows the vowel's formants at ITS frequency in Hz
            fh = f0 * st['car_ratio']
            gain *= fl + sum(g * math.exp(-0.5 * ((fh - fc0) / bw) ** 2) for fc0, bw, g in fmts)
        mix += gain * car_env * np.sin(TWO_PI * fc * t + idx * y)
    drv = patch.get('drive')                                        # distortion (a guitar lead): tanh waveshaping at the oversampled rate, before the filter that takes the top away
    if drv:
        mix = np.tanh(drv * mix) / math.tanh(drv)
    out = resample_poly(mix, 1, os_, window=('kaiser', 9.0))
    lpf = patch.get('lowpass_hz')
    if lpf:                                                         # a gentle low-pass: takes the edge off a harsh attack
        out = sosfilt(butter(2, lpf, 'low', fs=sr, output='sos'), out)
    out = out[:total]
    m = len(out)
    att = int(patch.get('attack_ms', 0.0) * 0.001 * sr)             # a short fade-in: no click at the start
    if att > 1:
        out[:att] *= np.linspace(0.0, 1.0, att)
    loop = None
    if lp:
        loop = (ls, m - 1)
    else:
        fade = int(patch.get('fade_out', 0.25) * sr)                # the end of the sample fades out (the voice is cut by the soundfont release anyway)
        if fade > 0:
            out[m - fade:] *= 0.5 * (1.0 + np.cos(np.linspace(0, math.pi, fade)))
    out = out - out.mean() if loop is None else out
    # equal loudness between samples: the same RMS over the first 250 ms; never above -1 dBFS
    r0, r1 = patch.get('rms_span', [0.0, 0.25])                     # the part measured (a pad: after its slow attack)
    head = out[int(r0 * sr): int(r1 * sr)]
    rms = math.sqrt(float(np.mean(head * head))) + 1e-12
    target = 10.0 ** (patch.get('target_rms_db', -20.0) / 20.0)
    out = out * (target / rms)
    peak = float(np.max(np.abs(out)))
    if peak > 0.89:
        out *= 0.89 / peak
    return out, loop


def to_int16(x):
    return np.clip(np.round(x * 32767.0), -32768, 32767).astype('<i2')
