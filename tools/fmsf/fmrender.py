"""Offline FM renderer: one note of a patch -> a mono float array. Sine operators only, phase modulation, exponential decays.
A patch is a list of "stacks" (a modulator that phase-modulates a carrier), the sum of the stacks is the sound.
The sound is made at `oversample` times the sample rate and filtered down, so high modulation indices do not alias.

Looped tail (patch key "loop"): the natural decay is rendered up to `length` seconds; from there the envelopes are frozen (the sound is steady
and periodic) and a loop of a whole number of cycles follows. The soundfont then holds that level for the time the natural part took and lets
it die away with its own decay envelope, so a key held for as long as you like keeps ringing and fades out like the natural sound."""
import math
import numpy as np
from scipy.signal import resample_poly, butter, sosfilt

DEFAULT_BRIGHT_DB = -36.0     # the energy above 3 kHz, relative to the whole sound, that every patch is brought up to (a patch can say 'bright_db': another value, or false = none)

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


def key_level(table, note):
    """'key_level_db': [[key, dB], ...], the level of a sample by its pitch (straight lines between the points, flat beyond the ends): FluidR3's winds get louder up the keyboard, its plucked notes quieter"""
    if not table: return 0.0
    ks = [float(k) for k, _ in table]; vs = [float(v) for _, v in table]
    return float(np.interp(note, ks, vs))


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
        L = int(round(lp['min_loop'] * sr)) if lp.get('exact') else loop_length(sr, f0, lp.get('min_loop', 0.3), lp.get('cycle_multiple', 1))   # exact: just min_loop seconds (a sound without a pitch)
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
        gl = st.get('glide')                                        # a pitch glide (laser): the pitch starts ratio times higher and falls to the note, tau seconds: f(t) = f0 (1 + (ratio - 1) e^(-t/tau))
        tg = t + (gl['ratio'] - 1.0) * gl['tau'] * (1.0 - np.exp(-t / gl['tau'])) if gl else t
        mph = TWO_PI * fm * tg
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
        pm = st.get('pm_idx')                                       # a vibrato / trill (a bird): phase modulation by a slow sine, pm_idx radians = deviation in Hz / pm_hz
        pmx = pm * np.sin(TWO_PI * st['pm_hz'] * t) if pm else 0.0
        ph0 = st.get('phase', 0.0)                                  # a constant phase of the carrier (radians)
        if patch.get('phase_spread') and 'phase' not in st and note < patch.get('phase_spread_below', 128):        # the same partials with Schroeder phases (pi r^2 / N): the same spectrum, a flatter wave, so more level fits under the peak limit
            ph0 = math.pi * float(st['car_ratio']) ** 2 / float(patch['phase_spread'] if patch['phase_spread'] is not True else len(patch['stacks']))
        mix += gain * car_env * np.sin(TWO_PI * fc * tg + ph0 + idx * y + pmx)
    nzs = patch.get('noise')                                        # band noise (breath, sea, reverse cymbal): [{lo, hi, gain, slope, swell: {t, p}, lfo_hz, lfo_depth}]
    if nzs:
        npd = (L if lp else total + pad) * os_                      # the noise repeats every loop length, so the loop has no seam
        rngz = np.random.default_rng(777 + note + patch.get('seed', 0))
        fq = np.fft.rfftfreq(npd, 1.0 / fs)
        for nz in nzs:
            lo_, hi_ = nz['lo'], nz['hi']
            mag = np.where((fq >= lo_) & (fq <= hi_), (np.maximum(fq, 1.0) / lo_) ** (-0.5 * nz.get('slope', 0.0)), 0.0)
            ph = np.exp(2j * np.pi * rngz.random(len(fq)))
            x = np.fft.irfft(mag * ph, npd)
            x /= math.sqrt(float(np.mean(x * x))) + 1e-20
            x = np.resize(x, n)
            e = np.ones(n)
            sw = nz.get('swell')
            if sw:
                e = np.clip(t / sw['t'], 0.0, 1.0) ** sw.get('p', 1.0)
                cut = sw['t']
                e = np.where(t > cut, np.clip(1.0 - (t - cut) / 0.03, 0.0, 1.0), e)
            if nz.get('decay'):                                    # a burst: -40 dB after `decay` seconds
                e = e * np.exp(-4.6 * t / nz['decay'])
            if nz.get('pulse_hz'):                                  # a rattle (machine gun): the noise is struck again every 1/pulse_hz seconds, each strike -40 dB after pulse_decay seconds
                ph_hz = nz['pulse_hz']
                if lp: ph_hz = max(1, round(ph_hz * L / sr)) / (L / sr)   # a whole number of strikes in the loop
                e = e * np.exp(-4.6 * ((t * ph_hz) % 1.0) / ph_hz / nz['pulse_decay'])
            if nz.get('lfo_hz') and lp:
                Lsec = L / sr
                f_l = max(1, round(nz['lfo_hz'] * Lsec)) / Lsec     # a whole number of waves in the loop
                e = e * (1.0 + nz.get('lfo_depth', 0.3) * np.sin(2 * np.pi * f_l * t))
            mix += nz['gain'] * x * e
    drv = patch.get('drive')                                        # distortion (a guitar lead): tanh waveshaping at the oversampled rate, before the filter that takes the top away
    if drv:
        mix = np.tanh(drv * mix) / math.tanh(drv)
    out = resample_poly(mix, 1, os_, window=('kaiser', 9.0))
    lpf = patch.get('lowpass_hz')
    if lpf:                                                         # a gentle low-pass: takes the edge off a harsh attack
        out = sosfilt(butter(2, lpf, 'low', fs=sr, output='sos'), out)
    bright = patch.get('bright_db', DEFAULT_BRIGHT_DB)
    if bright is not False and bright is not None:                  # the harmonic exciter: FM sounds with few sidebands have almost nothing above 3 kHz (dull), and a shelf cannot boost what is not there
        fso = sr * os_                                              # make the highs from the sound's own mids: a tanh of the part above 1.2 kHz (new harmonics of every partial), then only what is above 3 kHz of that
        b = sosfilt(butter(2, 1200.0, 'high', fs=fso, output='sos'), mix)
        env = sosfilt(butter(2, 30.0, 'low', fs=fso, output='sos'), np.abs(b))
        env = np.maximum(env, 1e-3 * float(np.max(env)) + 1e-12)
        u = np.tanh(b * (2.0 / env))                                                    # new harmonics of every partial at a level of their own (unit size)
        h = sosfilt(butter(4, 3000.0, 'high', fs=fso, output='sos'), u)
        h = sosfilt(butter(2, 10000.0, 'low', fs=fso, output='sos'), h)                # nothing above 10 kHz: highs cost file size; the soundfont's own filter (7 kHz) hides most of them until the Brightness control opens it
        h = resample_poly(h, 1, os_, window=('kaiser', 9.0))[:len(out)]
        ecut = max(5.0, min(40.0, 0.25 * f0))                                           # the loudness follower must be slower than a cycle of the note (a low note: slower)
        envh = sosfilt(butter(2, ecut, 'low', fs=sr, output='sos'), np.abs(h))          # the highs are brought to the same size at every moment (a body that is nearly a pure tone has little to distort, an attack has a lot: with one gain for the whole sound the attack was as loud as the sound itself, a spike)
        h = np.clip(h / np.maximum(envh, 1e-3 * float(np.max(envh)) + 1e-12), -4.0, 4.0)
        loud = sosfilt(butter(2, ecut, 'low', fs=sr, output='sos'), np.abs(out))       # ... and then to the loudness of the dry sound at each moment: the share of highs is the same all through the note
        h = h * loud
        i0 = int(min(0.15, 0.25 * len(out) / sr) * sr)                                  # measured after the first 0.15 s: a click at the start (a hammer, a pick) has highs already, the body of the note is what is dull
        def spec(x):                                                                    # the energy of x above 3 kHz and in all (a windowed spectrum: a filter's skirt under a strong low partial would count as highs)
            m = np.abs(np.fft.rfft(x * np.hanning(len(x)))) ** 2
            return float(np.sum(m[np.fft.rfftfreq(len(x), 1.0 / sr) > 3000.0])), float(np.sum(m)) + 1e-20
        d_hf, e_tot = spec(out[i0:])
        want = 10.0 ** (bright / 10.0) * e_tot - d_hf                                   # how much high-frequency energy is missing
        eh = spec(h[i0:])[0] + 1e-20
        if want > 0.0:
            exc = h * math.sqrt(want / eh)
            from scipy.ndimage import maximum_filter1d, uniform_filter1d                   # a limit that holds whatever else happens ('bright_limit', default 0.25): the added highs never peak above a quarter of the dry sound's own peak at any moment (a low note's attack, where a loudness follower is too slow, would otherwise get a spike)
            wl = max(8, int(2.0 * sr / f0))
            lpk = uniform_filter1d(maximum_filter1d(np.abs(out), wl), wl)
            epk = uniform_filter1d(maximum_filter1d(np.abs(exc), wl), wl)
            exc = exc * uniform_filter1d(np.minimum(1.0, patch.get('bright_limit', 0.25) * lpk / (epk + 1e-12)), wl)
            out = out + exc                                                                 # the added highs come after the low-pass (it exists to tame the dry sound's edge, not to take the highs away again)
    air = patch.get('air_db')
    if air is not None and air is not False:                        # air / breath: a soft hiss between 5 and 11 kHz that follows the loudness of the sound
        n_ = len(out)
        rngn = np.random.default_rng(1234 + note + patch.get('seed', 0))
        nz = sosfilt(butter(4, [5000.0, min(11000.0, 0.45 * sr)], 'bandpass', fs=sr, output='sos'), rngn.standard_normal(n_))
        env = sosfilt(butter(2, 25.0, 'low', fs=sr, output='sos'), np.abs(out))
        nz = nz * env
        nz *= 10.0 ** (air / 20.0) * math.sqrt(float(np.mean(out * out)) + 1e-20) / (math.sqrt(float(np.mean(nz * nz))) + 1e-20)
        out = out + nz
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
    out = out - out.mean() if (loop is None and not patch.get('noise')) else out      # (a decaying noise has no real DC: taking the mean off would leave a pedestal and a step at the end)
    # equal loudness between samples: the same RMS over the first 250 ms; never above -1 dBFS
    r0, r1 = patch.get('rms_span', [0.0, 0.25])                     # the part measured (a pad: after its slow attack)
    head = out[int(r0 * sr): int(r1 * sr)]
    rms = math.sqrt(float(np.mean(head * head))) + 1e-12
    target = 10.0 ** ((patch.get('target_rms_db', -20.0) + key_level(patch.get('key_level_db'), note)) / 20.0)
    out = out * (target / rms)
    peak = float(np.max(np.abs(out)))
    if peak > 0.89:
        out *= 0.89 / peak
    kg = key_level(patch.get('key_gain_db'), note)                   # 'key_gain_db': the same table, applied after the peak limit, so it also works on sounds the limit holds (a plucked note); a boost still stops at the limit
    if kg:
        out *= 10.0 ** (kg / 20.0)
        peak = float(np.max(np.abs(out)))
        if peak > 0.89:
            out *= 0.89 / peak
    return out, loop


def to_int16(x):
    return np.clip(np.round(x * 32767.0), -32768, 32767).astype('<i2')
