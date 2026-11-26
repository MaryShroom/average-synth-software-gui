"""Offline FM renderer: one note of a patch -> a mono float array. Sine operators only, phase modulation, exponential decays.
A patch is a list of "stacks" (a modulator that phase-modulates a carrier), the sum of the stacks is the sound.
The sound is made at `oversample` times the sample rate and filtered down, so high modulation indices do not alias."""
import math
import numpy as np
from scipy.signal import resample_poly

TWO_PI = 2.0 * math.pi


def note_freq(note):
    return 440.0 * 2.0 ** ((note - 69) / 12.0)


def sample_length(patch, note):
    L = patch['length']
    sec = L['at_60'] * 2.0 ** (-(note - 60) / L.get('halve_per_semitones', 24.0))
    return min(L['max'], max(L['min'], sec))


def render_note(patch, note, velocity, sample_rate=None, oversample=4):
    sr = sample_rate or patch['sample_rate']
    fs = sr * oversample
    seconds = sample_length(patch, note)
    n = int(round(seconds * fs))
    t = np.arange(n) / fs
    f0 = note_freq(note)
    vel_c = (velocity / 127.0) ** 2                           # the touch curve of the patch: the index follows the velocity squared
    total = np.zeros(n)
    for st in patch['stacks']:
        kdec = st.get('decay_per_octave', 1.0) ** ((note - 60) / 12.0)
        car_env = np.exp(-4.6 * t / (st['car_decay'] * kdec))        # 4.6 = -40 dB after car_decay seconds
        mod_env = np.exp(-4.6 * t / (st['mod_decay'] * kdec))
        ib, iv = st['index']
        idx = ib + iv * vel_c
        ks = st.get('key_scale')
        if ks:
            idx *= min(ks['max'], max(ks['min'], 1.0 - (note - 60) * ks['slope']))
        fm = f0 * st['mod_ratio']
        fc = f0 * st['car_ratio'] * 2.0 ** (st.get('detune_cents', 0.0) / 1200.0) + st.get('detune_hz', 0.0)   # detune_hz: the same slow beat on every key
        mph = TWO_PI * fm * t
        y = mod_env * np.sin(mph)
        fb = st.get('mod_feedback', 0.0)
        if fb:
            for _ in range(8):                                      # y[n] = env * sin(phase + fb * y[n-1]), solved by iteration
                prev = np.concatenate(([0.0], y[:-1]))
                y = mod_env * np.sin(mph + fb * prev)
        car = car_env * np.sin(TWO_PI * fc * t + idx * y)
        total += st['gain'] * car
    out = resample_poly(total, 1, oversample, window=('kaiser', 9.0))
    m = len(out)
    fade = int(patch.get('fade_out', 0.25) * sr)                    # the end of the sample fades out (the voice is cut by the soundfont release anyway)
    if fade > 0:
        out[m - fade:] *= 0.5 * (1.0 + np.cos(np.linspace(0, math.pi, fade)))
    out -= out.mean()
    # equal loudness between samples: the same RMS over the first 250 ms; never above -1 dBFS
    head = out[: int(0.25 * sr)]
    rms = math.sqrt(float(np.mean(head * head))) + 1e-12
    target = 10.0 ** (patch.get('target_rms_db', -20.0) / 20.0)
    out *= target / rms
    peak = float(np.max(np.abs(out)))
    if peak > 0.89:
        out *= 0.89 / peak
    return out


def to_int16(x):
    return np.clip(np.round(x * 32767.0), -32768, 32767).astype('<i2')
