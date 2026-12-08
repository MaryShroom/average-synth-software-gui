"""An 80s-style drum kit (General MIDI percussion map, keys 35-81), made from scratch: sine sweeps, noise, and square-wave oscillators
(the six detuned squares that give the metallic sound of 80s hi-hats and cymbals).  One sample per key, no pitch change (scaleTuning 0).
Everything is deterministic (the noise is seeded per key), so the same command always makes the same file."""
import math
import numpy as np
from scipy.signal import butter, sosfilt, resample_poly

TWO_PI = 2.0 * math.pi
SR = 32000
OS = 4                                                           # oversampling for the square-wave oscillators (no aliasing)
METAL = (205.3, 304.4, 369.6, 522.7, 540.0, 800.0)               # the six square-wave frequencies of the classic 80s metallic sound


def _t(dur, sr=SR):
    return np.arange(int(dur * sr)) / sr


def ex(t, d):                                                    # exponential decay: -40 dB after d seconds
    return np.exp(-4.6 * t / d)


def hp(x, f, o=2): return sosfilt(butter(o, f, 'high', fs=SR, output='sos'), x)
def lp(x, f, o=2): return sosfilt(butter(o, f, 'low', fs=SR, output='sos'), x)
def bp(x, lo, hi, o=2): return sosfilt(butter(o, [lo, hi], 'band', fs=SR, output='sos'), x)


def sweep(t, f_start, f_end, tau):                               # a sine whose pitch glides from f_start to f_end
    f = f_end + (f_start - f_end) * np.exp(-t / tau)
    return np.sin(TWO_PI * np.cumsum(f) / SR)


def metal(t, scale=1.0, freqs=METAL):                            # sum of square waves, made at 4x oversampling
    tt = np.arange(len(t) * OS) / (SR * OS)
    x = sum(np.sign(np.sin(TWO_PI * f * scale * tt)) for f in freqs)
    return resample_poly(x, 1, OS, window=('kaiser', 9.0))[:len(t)] / len(freqs)


def burst(t, at, d):                                             # a short decaying pulse starting at `at` seconds
    return np.where(t >= at, ex(np.maximum(t - at, 0), d), 0.0)


def sat(x, k): return np.tanh(k * x) / math.tanh(k)


# ---- the sounds: each returns the samples of one hit (a float array) ----

def kick(rng, f0=150, f1=48, tau=0.04, d=0.35, click=0.2, drive=1.6, dur=0.55):
    t = _t(dur)
    x = sweep(t, f0, f1, tau) * ex(t, d)
    x += click * lp(rng.standard_normal(len(t)), 3000) * ex(t, 0.012)
    return sat(x, drive)


def snare(rng, tone=190, tone_d=0.12, noise_d=0.18, noise_hp=1500, tg=0.6, ng=0.4, dur=0.45, sweep_from=1.3, noise_hi=4500):
    t = _t(dur)
    x = tg * sweep(t, tone * sweep_from, tone, 0.02) * ex(t, tone_d)
    x += tg * 0.4 * np.sin(TWO_PI * tone * 1.5 * t) * ex(t, tone_d * 0.6)
    x += ng * bp(rng.standard_normal(len(t)), noise_hp, noise_hi) * ex(t, noise_d)
    return x


def side_stick(rng):
    t = _t(0.5)
    x = np.sin(TWO_PI * 1900 * t) * ex(t, 0.2) + 0.7 * np.sin(TWO_PI * 3000 * t) * ex(t, 0.14) + 0.4 * np.sin(TWO_PI * 4300 * t) * ex(t, 0.09)
    x += 0.5 * hp(rng.standard_normal(len(t)), 1500) * ex(t, 0.02)
    return x


def clap(rng):
    t = _t(0.45)
    n = bp(rng.standard_normal(len(t)), 1000, 3600)
    x = sum(burst(t, a, 0.008) for a in (0.0, 0.010, 0.021, 0.033)) * n * 0.8
    x += burst(t, 0.033, 0.16) * n * 0.9
    return x


def tom(rng, f, d, dur=0.7, soft=False):                         # a soft hit: less pitch drop, no stick click, no drive
    t = _t(dur)
    x = sweep(t, f * (1.25 if soft else 1.6), f, 0.045) * ex(t, d * (0.9 if soft else 1.0))
    if not soft: x += 0.12 * hp(rng.standard_normal(len(t)), 800) * ex(t, 0.02)
    return sat(x, 1.0 if soft else 1.4)


def hat(rng, d, dur, scale=1.0, lo=6500, gain_tick=0.5):
    t = _t(dur)
    x = hp(metal(t, scale), lo, 3) * ex(t, d)
    x += gain_tick * hp(rng.standard_normal(len(t)), 8000) * ex(t, d * 0.5)
    return x


def cymbal(rng, d, dur, scale=1.7, lo=3500, hi=13000, noise=1.0, attack=0.0):
    t = _t(dur)
    m = bp(metal(t, scale), lo, hi, 2)
    n = bp(rng.standard_normal(len(t)), lo, hi, 2)
    x = (0.7 * m + noise * n) * ex(t, d)
    x += 0.5 * hp(rng.standard_normal(len(t)), 5000) * ex(t, 0.06)                 # the stick strike
    if attack > 0: x *= np.minimum(1.0, t / attack)
    return x


def ride(rng, scale=1.0, d=1.1, dur=1.6):
    t = _t(dur)
    x = 0.55 * bp(metal(t, 2.6 * scale), 3000, 11000) * ex(t, d)
    x += 0.35 * bp(rng.standard_normal(len(t)), 5000, 12000) * ex(t, d * 0.45)
    x += 0.6 * hp(rng.standard_normal(len(t)), 6000) * ex(t, 0.035)
    return x


def inharmonic(base, ratios, gains, decays, dur, rng=None, tick=0.0):
    t = _t(dur)
    x = sum(g * np.sin(TWO_PI * base * r * t) * ex(t, d) for r, g, d in zip(ratios, gains, decays))
    if tick and rng is not None: x += tick * hp(rng.standard_normal(len(t)), 5000) * ex(t, 0.025)
    return x


def tambourine(rng):
    t = _t(0.4)
    x = hp(rng.standard_normal(len(t)), 7000) * (burst(t, 0.0, 0.08) + 0.7 * burst(t, 0.028, 0.12))
    jing = sum(np.sin(TWO_PI * f * t) for f in (6200, 7100, 8300, 9400)) * 0.15
    return x + jing * (0.6 + 0.4 * np.sign(np.sin(TWO_PI * 75 * t))) * ex(t, 0.16)


def cowbell(rng):
    t = _t(0.6)
    x = bp(np.sign(np.sin(TWO_PI * 540 * t)) + np.sign(np.sin(TWO_PI * 800 * t)), 400, 2500)
    return sat(x * (0.7 * ex(t, 0.55) + 0.3 * ex(t, 0.05)), 1.8)


def vibraslap(rng):
    t = _t(1.6)
    rate = 28 + 70 * (1 - np.exp(-t / 0.35))                                          # the rattle speeds up
    gate = 0.5 + 0.5 * np.sign(np.sin(TWO_PI * np.cumsum(rate) / SR))
    n = bp(rng.standard_normal(len(t)), 2000, 9000)
    return (0.8 * n * gate + 0.5 * np.sin(TWO_PI * 3200 * t)) * ex(t, 1.2) * np.minimum(1.0, t / 0.01)


def drum_pitched(rng, f0, f1, tau, d, click=0.2, dur=0.5, drive=1.2):
    t = _t(dur)
    x = sweep(t, f0, f1, tau) * ex(t, d)
    x += click * hp(rng.standard_normal(len(t)), 1500) * ex(t, 0.012)
    return sat(x, drive)


def conga(rng, f0, f1, d, slap=0.0, dur=0.6):
    x = drum_pitched(rng, f0, f1, 0.02, d, click=0.18, dur=dur)
    if slap:
        t = _t(dur)
        x += slap * bp(rng.standard_normal(len(t)), 1200, 4500) * ex(t, 0.03)
    return x


def timbale(rng, f, d):
    t = _t(0.6)
    x = sweep(t, f * 1.12, f, 0.01) * ex(t, d) + 0.35 * np.sin(TWO_PI * f * 2.45 * t) * ex(t, d * 0.4)
    x += 0.5 * hp(rng.standard_normal(len(t)), 2500) * ex(t, 0.06)
    return x


def shaker(rng, d, dur, lo, attack):
    t = _t(dur)
    return hp(rng.standard_normal(len(t)), lo) * ex(t, d) * np.minimum(1.0, t / attack)


def whistle(rng, long):
    dur = 0.8 if long else 0.2
    t = _t(dur)
    f = 2450 + (250 * (1 - np.exp(-t / 0.04))) + 35 * np.sin(TWO_PI * 6 * t) * np.minimum(1.0, t / 0.15)
    x = np.sin(TWO_PI * np.cumsum(f) / SR) + 0.25 * np.sin(TWO_PI * np.cumsum(2 * f) / SR)
    x += 0.12 * bp(rng.standard_normal(len(t)), 2000, 4000)
    env = np.minimum(1.0, t / 0.02) * (1 - (t / dur) ** 3)
    return x * env


def guiro(rng, long):
    dur = 0.55 if long else 0.18
    t = _t(dur)
    teeth = 0.5 + 0.5 * np.sign(np.sin(TWO_PI * (55 if long else 70) * t))
    env = np.minimum(1.0, t / 0.01) * (1 - (t / dur) ** 2)
    return bp(rng.standard_normal(len(t)), 2500, 7000) * teeth * env


def cuica(rng, open_):
    dur = 0.5 if open_ else 0.15
    t = _t(dur)
    f = (230 + 420 * (t / dur) ** 1.5) if open_ else (300 + 120 * (t / dur))
    ph = np.cumsum(f) / SR
    x = np.sin(TWO_PI * ph + 1.2 * np.sin(TWO_PI * 2.0 * ph))
    return x * np.minimum(1.0, t / 0.01) * (ex(t, 0.35) if open_ else ex(t, 0.08))


def claves(rng):
    return inharmonic(2500, (1.0, 1.52), (1.0, 0.4), (0.04, 0.02), 0.2)


def woodblock(rng, f):
    return inharmonic(f, (1.0, 1.6), (1.0, 0.5), (0.06, 0.03), 0.25, rng, 0.2)


def high_q(rng):
    t = _t(0.12)
    return (sweep(t, 300, 125, 0.015) * ex(t, 0.04) + 0.2 * lp(rng.standard_normal(len(t)), 1500) * ex(t, 0.006))


def slap(rng):
    t = _t(0.5)
    return 0.8 * bp(rng.standard_normal(len(t)), 2500, 9500) * ex(t, 0.12) + 0.5 * bp(rng.standard_normal(len(t)), 600, 1500) * ex(t, 0.03) + 0.3 * np.sin(TWO_PI * 900 * t) * ex(t, 0.02)


def scratch(rng, push):
    t = _t(0.2)
    f = (450 + 1500 * np.minimum(1.0, t / 0.1)) if push else (1950 - 1500 * np.minimum(1.0, t / 0.1))
    x = sat(np.sin(TWO_PI * np.cumsum(f) / SR), 3.0) + 0.7 * bp(rng.standard_normal(len(t)), 500, 4000)
    return x * ex(t, 0.07) * np.minimum(1.0, t / 0.004)


def sticks(rng):
    t = _t(0.12)
    x = hp(rng.standard_normal(len(t)), 2500) * ex(t, 0.006) + 0.7 * np.sin(TWO_PI * 3600 * t) * ex(t, 0.012)
    return x + 0.8 * np.roll(x, int(0.02 * SR)) * (t > 0.02)


def square_click(rng):
    t = _t(0.05)
    return np.sign(np.sin(TWO_PI * 620 * t)) * ex(t, 0.012)


def metronome_click(rng):
    t = _t(0.05)
    return np.sin(TWO_PI * 3300 * t) * ex(t, 0.006) + 0.3 * hp(rng.standard_normal(len(t)), 3000) * ex(t, 0.003)


def belltree(rng):
    t = _t(2.2)
    x = np.zeros(len(t))
    for i, r in enumerate((1, 1.19, 1.41, 1.68, 1.98, 2.38, 2.8, 3.3)):
        d = int(0.03 * i * SR)
        x[d:] += 0.6 * np.sin(TWO_PI * 3800 * r * t[: len(t) - d]) * ex(t[: len(t) - d], 1.4)
    return x + 0.3 * hp(rng.standard_normal(len(t)), 6000) * ex(t, 0.05)


# note: (name, function, exclusive class (0 = none), loudness in dB (RMS of the first 100 ms), soft-hit function or None)
def _kit():
    R = {}
    def add(n, name, fn, cls=0, level=-16.0, rel=None, soft=None): R[n] = (name, fn, cls, level, soft)   # (rel: no longer used, see release_seconds)
    add(35, 'Acoustic Bass Drum', lambda r: kick(r, 115, 55, 0.03, 0.2, 0.4, 1.4, 0.5), level=-14, soft=lambda r: kick(r, 95, 55, 0.04, 0.22, 0.12, 1.0, 0.45))
    add(36, 'Bass Drum 1',        lambda r: kick(r, d=0.25), level=-14, soft=lambda r: kick(r, 120, 50, 0.05, 0.28, 0.04, 1.0))
    add(37, 'Side Stick',         side_stick, level=-20)
    add(38, 'Acoustic Snare',     lambda r: snare(r), level=-15, soft=lambda r: snare(r, 185, 0.1, 0.13, 1400, 0.6, 0.45, 0.4, 1.15, 6000))
    add(39, 'Hand Clap',          clap, level=-17)
    add(40, 'Electric Snare',     lambda r: snare(r, 225, 0.1, 0.13, 1500, 0.6, 0.4, 0.35, 1.15), level=-15, soft=lambda r: snare(r, 215, 0.09, 0.1, 1800, 0.6, 0.5, 0.3, 1.1, 6000))
    for n, f, d in ((41, 78, 1.05), (43, 92, 0.9), (45, 100, 1.0), (47, 108, 0.9), (48, 116, 0.9), (50, 150, 0.9)):     # audio286: decays x1.3 (FluidR3's toms ring about 1 s)
        add(n, 'Tom %d Hz' % f, (lambda r, f=f, d=d: tom(r, f, d, 1.1)), level=-15, soft=(lambda r, f=f, d=d: tom(r, f, d, 0.9, True)))
    add(42, 'Closed Hi-Hat',  lambda r: hat(r, 0.25, 0.4), 1, -21, 0.05)
    add(44, 'Pedal Hi-Hat',   lambda r: hat(r, 0.22, 0.36, 0.9, 6000, 0.35), 1, -23, 0.05)
    add(46, 'Open Hi-Hat',    lambda r: hat(r, 2.2, 4.5), 1, -21, 0.08)
    add(49, 'Crash Cymbal 1', lambda r: cymbal(r, 1.6, 2.6), level=-19, rel=0.5)
    add(51, 'Ride Cymbal 1',  lambda r: ride(r, 1.0, 1.8, 2.6), level=-21, rel=0.4)
    add(52, 'Chinese Cymbal', lambda r: cymbal(r, 1.5, 2.4, 1.3, 2500, 11000, 1.3, 0.004), level=-19, rel=0.4)
    add(53, 'Ride Bell',      lambda r: inharmonic(1050, (1, 2.76, 5.4, 8.9), (1, 0.6, 0.35, 0.2), (1.2, 0.7, 0.4, 0.2), 1.6, r, 0.3), level=-20, rel=0.4)
    add(54, 'Tambourine',     tambourine, level=-21)
    add(55, 'Splash Cymbal',  lambda r: cymbal(r, 0.95, 1.6, 2.1, 4500, 14000), level=-20, rel=0.3)
    add(56, 'Cowbell',        cowbell, level=-18, rel=0.15)
    add(57, 'Crash Cymbal 2', lambda r: cymbal(r, 1.7, 2.6, 1.5, 3000, 12000, 0.9), level=-19, rel=0.5)
    add(58, 'Vibraslap',      vibraslap, level=-20)
    add(59, 'Ride Cymbal 2',  lambda r: ride(r, 1.12, 1.5, 2.4), level=-21, rel=0.4)
    add(60, 'Hi Bongo',       lambda r: conga(r, 560, 450, 0.10, 0.7, 0.4), level=-16)
    add(61, 'Low Bongo',      lambda r: conga(r, 440, 350, 0.13, 0.7, 0.4), level=-16)
    add(62, 'Mute Hi Conga',  lambda r: conga(r, 540, 490, 0.08, 0.8, 0.3), level=-16)
    add(63, 'Open Hi Conga',  lambda r: conga(r, 380, 325, 0.28), level=-16)
    add(64, 'Low Conga',      lambda r: conga(r, 270, 235, 0.32), level=-16)
    add(65, 'High Timbale',   lambda r: timbale(r, 730, 0.28), level=-17)
    add(66, 'Low Timbale',    lambda r: timbale(r, 530, 0.32), level=-17)
    add(67, 'High Agogo',     lambda r: inharmonic(1420, (1, 1.5), (1, 0.55), (0.35, 0.15), 0.6, r, 0.15), level=-19)
    add(68, 'Low Agogo',      lambda r: inharmonic(1050, (1, 1.5), (1, 0.55), (0.4, 0.18), 0.6, r, 0.15), level=-19)
    add(69, 'Cabasa',         lambda r: shaker(r, 0.09, 0.25, 6000, 0.008), level=-22)
    add(70, 'Maracas',        lambda r: shaker(r, 0.035, 0.15, 7000, 0.003), level=-22)
    add(71, 'Short Whistle',  lambda r: whistle(r, False), 4, -21)
    add(72, 'Long Whistle',   lambda r: whistle(r, True), 4, -21)
    add(73, 'Short Guiro',    lambda r: guiro(r, False), 5, -21)
    add(74, 'Long Guiro',     lambda r: guiro(r, True), 5, -21)
    add(75, 'Claves',         claves, level=-19)
    add(76, 'Hi Wood Block',  lambda r: woodblock(r, 1100), level=-18)
    add(77, 'Low Wood Block', lambda r: woodblock(r, 800), level=-18)
    add(78, 'Mute Cuica',     lambda r: cuica(r, False), 3, -19)
    add(79, 'Open Cuica',     lambda r: cuica(r, True), 3, -19)
    add(80, 'Mute Triangle',  lambda r: inharmonic(7500, (1, 2.76, 5.4), (1, 0.5, 0.3), (0.09, 0.05, 0.03), 0.3, r, 0.15), 2, -23, 0.05)
    add(81, 'Open Triangle',  lambda r: inharmonic(7500, (1, 2.76, 5.4), (1, 0.5, 0.3), (1.4, 0.8, 0.45), 2.2, r, 0.15), 2, -23, 0.3)
    # the keys under the GM range and above it (GM2 percussion, used by the Roland/GM2 files: 27 to 34 and 82 to 84)
    add(27, 'High Q',           high_q, level=-19)
    add(28, 'Slap',             slap, level=-18)
    add(29, 'Scratch Push',     lambda r: scratch(r, True), 6, -19)
    add(30, 'Scratch Pull',     lambda r: scratch(r, False), 6, -19)
    add(31, 'Sticks',           sticks, level=-20)
    add(32, 'Square Click',     square_click, level=-20)
    add(33, 'Metronome Click',  metronome_click, level=-21)
    add(34, 'Metronome Bell',   lambda r: inharmonic(5200, (1, 2.76), (1, 0.4), (0.4, 0.2), 0.8, r, 0.1), level=-20)
    add(82, 'Shaker',           lambda r: shaker(r, 0.12, 0.35, 8000, 0.012), level=-22)
    add(83, 'Jingle Bell',      lambda r: inharmonic(6800, (1, 1.31, 1.77, 2.2), (1, 0.7, 0.6, 0.5), (0.4, 0.35, 0.3, 0.25), 0.8, r, 0.2), level=-22)
    add(84, 'Belltree',         belltree, level=-22)
    return R


KIT = _kit()


def room(x, rng, tail=0.35, amt=0.4, top=4500):
    """A big-room reverb: the hit convolved with a decaying noise (a made-up room), mixed in. It adds the length and weight of a power kit."""
    from scipy.signal import fftconvolve
    t = _t(tail * 1.6)
    ir = lp(rng.standard_normal(len(t)), top) * ex(t, tail)
    ir[: int(0.004 * SR)] *= np.linspace(0.0, 1.0, int(0.004 * SR))
    ir /= math.sqrt(float(np.sum(ir * ir))) + 1e-12
    wet = fftconvolve(x, ir)[: len(x)]
    wet *= math.sqrt(float(np.sum(x * x)) / (float(np.sum(wet * wet)) + 1e-12))       # the same energy as the dry hit
    return x + amt * wet


def gate(x, t_gate, fall=0.02):
    """A gated reverb: the sound is cut at t_gate seconds (with a short fall), the 80s 'power' snare."""
    n = int(t_gate * SR); f = max(1, int(fall * SR))
    y = x.copy()
    if n + f < len(y):
        y[n:n + f] *= np.linspace(1.0, 0.0, f)
        y[n + f:] = 0.0
    return y


def power_snare(rng, tone, body, noise_hp, gate_s, soft=False):
    t = _t(0.6)
    x = snare(rng, tone, 0.2 if not soft else 0.14, 0.5 if not soft else 0.25, noise_hp, 0.7, 1.0 if not soft else 0.5, 0.6, 1.4 if not soft else 1.15, 10000 if not soft else 7000)
    x += body * np.sin(TWO_PI * tone * 0.55 * t) * ex(t, 0.15)                             # a low body under the crack
    x += (0.55 if not soft else 0.2) * bp(rng.standard_normal(len(t)), 400, 6000) * ex(t, 0.28)      # the room
    if not soft: x = room(x, rng, 0.3, 0.8, 7000)
    x = gate(x, gate_s if not soft else gate_s * 0.7)
    return sat(x, 2.6 if not soft else 1.2)                                                # flattens the crack: more weight at the same peak


def power_kick(rng, f0, f1, d, click, drive, soft=False):
    t = _t(1.0)
    x = kick(rng, f0, f1, 0.035 if not soft else 0.05, d, click, drive, 1.0)
    if not soft: x += 0.35 * np.sin(TWO_PI * f1 * 1.0 * t) * ex(t, d * 0.9)             # a longer sub boom
    if not soft: x = room(x, rng, 0.25, 0.35, 900)
    return sat(x, 2.4 if not soft else 1.0)                                                # squashed: the peaks come down, the boom comes up


def power_tom(rng, f, d):
    x = tom(rng, f, d, 1.4)
    return sat(room(x, rng, 0.45, 0.6, 3500), 2.2)


def _power():
    """The Power Kit (GM drum kit 17): bigger, deeper and louder kicks, gated-reverb snares and claps, long toms, big crashes and a long open hi-hat; every other key is the same sample as the 80s kit (shared in the soundfont, so it costs no space)."""
    R = {}
    def add(n, name, fn, level=-14.0, soft=None, cls=0): R[n] = (name, fn, cls, level, soft)
    add(35, 'Power Kick 2', lambda r: power_kick(r, 150, 40, 0.65, 0.5, 2.6), -11, lambda r: power_kick(r, 125, 46, 0.4, 0.12, 1.2, True))
    add(36, 'Power Kick 1', lambda r: power_kick(r, 185, 38, 0.75, 0.6, 3.0), -11, lambda r: power_kick(r, 140, 44, 0.42, 0.1, 1.2, True))
    add(38, 'Power Snare 1', lambda r: power_snare(r, 175, 0.5, 1200, 0.36), -11.5, lambda r: power_snare(r, 170, 0.3, 1300, 0.36, True))
    add(40, 'Power Snare 2', lambda r: power_snare(r, 200, 0.4, 1800, 0.3), -11.5, lambda r: power_snare(r, 195, 0.25, 1700, 0.3, True))
    for n, f, d in ((41, 62, 1.0), (43, 74, 0.92), (45, 88, 0.85), (47, 104, 0.78), (48, 124, 0.7), (50, 148, 0.65)):
        add(n, 'Power Tom %d Hz' % f, (lambda r, f=f, d=d: power_tom(r, f, d)), -10.5, (lambda r, f=f, d=d: tom(r, f, d, 1.0, True)))
    add(39, 'Power Clap', lambda r: gate(clap(r) * 1.0 + 0.35 * bp(r.standard_normal(len(_t(0.45))), 500, 5000) * ex(_t(0.45), 0.2), 0.3), -13)
    add(46, 'Power Open Hat', lambda r: hat(r, 2.0, 4.5), -19, cls=1)
    add(49, 'Power Crash 1', lambda r: sat(cymbal(r, 2.3, 3.4, 1.8, 3000, 13000, 1.1), 1.8), -14)
    add(57, 'Power Crash 2', lambda r: sat(cymbal(r, 2.7, 3.8, 1.5, 2800, 12500, 1.0), 1.8), -14)
    return R


POWER = _power()


def _room():
    """The Room Kit (GM2 drum kit 9): the acoustic kit played in a live room - the same hits, with a natural room around them (no gate, no squash); keys it does not list are the 80s kit samples."""
    R = {}
    def add(n, name, fn, level=-14.0, soft=None, cls=0): R[n] = (name, fn, cls, level, soft)
    def rm(fn, tail, amt, top): return lambda r: room(fn(r), r, tail, amt, top)
    add(35, 'Room Kick 2', rm(lambda r: kick(r, 115, 55, 0.03, 0.25, 0.4, 1.4, 0.8), 0.28, 0.5, 2500), -13, rm(lambda r: kick(r, 95, 55, 0.04, 0.22, 0.12, 1.0, 0.8), 0.28, 0.5, 2500))
    add(36, 'Room Kick 1', rm(lambda r: kick(r, 140, 50, 0.04, 0.3, 0.3, 1.3, 0.8), 0.3, 0.5, 2500), -13, rm(lambda r: kick(r, 120, 50, 0.05, 0.28, 0.04, 1.0, 0.8), 0.3, 0.5, 2500))
    add(37, 'Room Side Stick', rm(side_stick, 0.25, 0.6, 5000), -19)
    add(38, 'Room Snare 1', rm(lambda r: snare(r, dur=0.8), 0.4, 0.7, 6500), -14, rm(lambda r: snare(r, 185, 0.1, 0.13, 1400, 0.6, 0.45, 0.8, 1.15, 6000), 0.4, 0.7, 6500))
    add(40, 'Room Snare 2', rm(lambda r: snare(r, 225, 0.1, 0.13, 2200, 0.55, 0.85, 0.8, 1.15), 0.4, 0.7, 6500), -14, rm(lambda r: snare(r, 215, 0.09, 0.1, 1800, 0.6, 0.5, 0.8, 1.1, 6000), 0.4, 0.7, 6500))
    add(39, 'Room Clap', rm(clap, 0.45, 0.8, 6000), -16)
    for n, f, d in ((41, 78, 1.08), (43, 92, 0.95), (45, 100, 1.0), (47, 108, 0.95), (48, 116, 0.95), (50, 150, 0.95)):     # audio286: decays x1.35
        add(n, 'Room Tom %d Hz' % f, (lambda r, f=f, d=d: room(tom(r, f, d, 1.4), r, 0.45, 0.6, 3500)), -14, (lambda r, f=f, d=d: room(tom(r, f, d, 1.1, True), r, 0.45, 0.6, 3500)))
    return R


ROOM = _room()


def kick808(rng, f1, d, dur, drive):
    """The 808 kick: a nearly pure sine that starts a little high and settles on f1, rings for about a second; a very small click."""
    t = _t(dur)
    x = sweep(t, f1 * 3.2, f1, 0.012) * ex(t, d)
    x += 0.06 * lp(rng.standard_normal(len(t)), 2500) * ex(t, 0.006)
    return sat(x, drive)


def snare808(rng, soft=False):
    t = _t(0.45)
    x = 0.55 * (np.sin(TWO_PI * 180 * t) * ex(t, 0.09) + 0.6 * np.sin(TWO_PI * 330 * t) * ex(t, 0.06))
    x += (0.9 if not soft else 0.5) * bp(rng.standard_normal(len(t)), 1200, 9000) * ex(t, 0.16)
    return sat(x, 2.2)


def cowbell808(rng):
    t = _t(0.5)
    x = bp(metal(t, 1.0, (540, 800)), 350, 2600, 2) * (0.6 * ex(t, 0.35) + 0.4 * ex(t, 0.05))
    return x


def _808():
    """The TR-808 kit (GM kit 26): the analog drum machine's sounds, made from sines (kick, toms, congas), noise (snare, clap) and the six-square-wave metal (hats, cymbal, cowbell). One kit of its own: no sample is shared with the 80s kit."""
    R = {}
    def add(n, name, fn, level=-14.0, soft=None, cls=0): R[n] = (name, fn, cls, level, soft)
    add(35, '808 Kick 2', lambda r: kick808(r, 52, 0.7, 1.2, 1.6), -6.5, lambda r: kick808(r, 55, 0.5, 0.9, 1.0))
    add(36, '808 Kick 1', lambda r: kick808(r, 46, 1.3, 2.0, 1.8), -6.5, lambda r: kick808(r, 50, 0.8, 1.4, 1.0))
    add(37, '808 Rim Shot', side_stick, -17)
    add(38, '808 Snare 1', lambda r: snare808(r), -9.5, lambda r: snare808(r, True))
    add(39, '808 Clap', clap, -14)
    add(40, '808 Snare 2', lambda r: sat(snare(r, 200, 0.07, 0.2, 1500, 0.5, 0.9, 0.4, 1.0, 9000), 1.8), -9.5, lambda r: snare(r, 195, 0.06, 0.12, 1500, 0.5, 0.5, 0.35, 1.0, 7000))
    for n, f, d in ((41, 70, 0.7), (43, 88, 0.62), (45, 110, 0.55), (47, 135, 0.5), (48, 165, 0.45), (50, 200, 0.4)):
        add(n, '808 Tom %d Hz' % f, (lambda r, f=f, d=d: sat(tom(r, f, d, 0.9, True), 1.6)), -8.5)
    add(42, '808 Closed Hat', lambda r: hat(r, 0.07, 0.2, 1.0, 7000, 0.3), -19, cls=1)
    add(44, '808 Pedal Hat',  lambda r: hat(r, 0.3, 0.6, 0.9, 6500, 0.25), -21, cls=1)
    add(46, '808 Open Hat',   lambda r: hat(r, 1.5, 4.0, 1.0, 7000, 0.3), -19, cls=1)
    add(49, '808 Crash',      lambda r: cymbal(r, 1.2, 2.0, 2.1, 4000, 14000, 0.9), -17)
    add(51, '808 Ride',       lambda r: ride(r, 1.05, 0.8), -20)
    add(56, '808 Cowbell',    cowbell808, -15)
    add(57, '808 Crash 2',    lambda r: cymbal(r, 1.6, 2.4, 1.9, 3500, 13000, 0.9), -17)
    add(59, '808 Ride 2',     lambda r: ride(r, 1.15, 0.7), -20)
    add(62, '808 Hi Conga',   lambda r: conga(r, 450, 400, 0.12, 0.2, 0.4), -13)
    add(63, '808 Mid Conga',  lambda r: conga(r, 340, 300, 0.16, 0.0, 0.5), -13)
    add(64, '808 Low Conga',  lambda r: conga(r, 250, 220, 0.2, 0.0, 0.55), -13)
    add(70, '808 Maracas',    lambda r: shaker(r, 0.035, 0.15, 7000, 0.003), -22)
    add(75, '808 Claves',     claves, -17)
    return R


K808 = _808()


def brush_swish(rng, d=0.25, lo=2500, hi=9000, att=0.02, gain=1.0, dur=0.5, tap=0.0):
    """A brush on a drum head: a band of noise that swells in and fades out, with (tap) the soft thud of the head under it."""
    t = _t(dur)
    x = gain * bp(rng.standard_normal(len(t)), lo, hi) * np.minimum(1.0, t / att) * ex(t, d)
    if tap: x += tap * sweep(t, 260, 190, 0.02) * ex(t, 0.07)
    return x


def timp(rng, f, d, dur=2.2):
    """A timpani: the pitch dips a little after the mallet, a fifth and an octave above it ring shorter."""
    t = _t(dur)
    x = sweep(t, f * 1.12, f, 0.12) * ex(t, d) + 0.4 * np.sin(TWO_PI * f * 1.5 * t + 0.3) * ex(t, d * 0.6) + 0.25 * np.sin(TWO_PI * f * 2.0 * t) * ex(t, d * 0.4)
    return x + 0.25 * lp(rng.standard_normal(len(t)), 1500) * ex(t, 0.02)


def concert_bd(rng):
    t = _t(1.6)
    return sat(sweep(t, 80, 52, 0.08) * ex(t, 0.6) + 0.15 * lp(rng.standard_normal(len(t)), 500) * ex(t, 0.03), 1.0)


def castanets(rng):
    return inharmonic(2300, (1, 1.9, 3.1), (1, 0.5, 0.3), (0.03, 0.018, 0.012), 0.18, rng, 0.4)


def synth_tom(rng, f, d, dur=0.8):
    t = _t(dur)
    return sat(sweep(t, f * 2.4, f, 0.07) * ex(t, d), 1.1)


def _partial(spec):
    """Build a kit table from spec: (key, name, hit, soft hit or None, level, class)."""
    R = {}
    for n, name, fn, soft, level, cls in spec:
        if soft is None and KIT[n][4] is not None: soft = fn               # the 80s kit has a soft layer on this key: the same hit, 3 dB lower
        R[n] = (name, fn, cls, level, soft)
    return R


def _jazz():
    """The Jazz Kit (GM2 drum kit 33): a small kit played lightly - higher tuned, shorter kick and toms, a thin snare, a long ride; other keys are the 80s kit samples."""
    S = []
    rm = lambda fn, tail=0.22, amt=0.3, top=4500: (lambda r: room(fn(r), r, tail, amt, top))
    S += [(35, 'Jazz Kick 2', rm(lambda r: kick(r, 100, 62, 0.03, 0.2, 0.25, 1.1, 0.45)), rm(lambda r: kick(r, 90, 62, 0.04, 0.18, 0.08, 1.0, 0.4)), -14, 0),
          (36, 'Jazz Kick 1', rm(lambda r: kick(r, 118, 58, 0.035, 0.22, 0.3, 1.1, 0.45)), rm(lambda r: kick(r, 104, 58, 0.045, 0.2, 0.06, 1.0, 0.4)), -14, 0),
          (37, 'Jazz Side Stick', rm(side_stick, 0.2, 0.3, 5000), None, -19, 0),
          (38, 'Jazz Snare 1', rm(lambda r: snare(r, 215, 0.08, 0.2, 2200, 0.35, 0.9, 0.4, 1.12, 10000)), rm(lambda r: snare(r, 205, 0.07, 0.15, 2000, 0.4, 0.5, 0.35, 1.1, 8000)), -15, 0),
          (40, 'Jazz Snare 2', rm(lambda r: snare(r, 240, 0.07, 0.17, 2600, 0.35, 0.9, 0.35, 1.12, 10000)), rm(lambda r: snare(r, 230, 0.06, 0.13, 2200, 0.4, 0.5, 0.3, 1.1, 8000)), -15, 0)]
    for n, f, d in ((41, 100, 1.05), (43, 120, 0.9), (45, 143, 0.88), (47, 170, 0.78), (48, 200, 0.72), (50, 238, 0.62)):     # audio286: FluidR3's jazz toms ring as long as its standard toms
        S.append((n, 'Jazz Tom %d Hz' % f, rm(lambda r, f=f, d=d: tom(r, f, d, 1.2)), rm(lambda r, f=f, d=d: tom(r, f, d, 1.0, True)), -15, 0))
    S += [(42, 'Jazz Closed Hat', lambda r: hat(r, 0.07, 0.2, 0.95, 5500, 0.3), None, -22, 1), (44, 'Jazz Pedal Hat', lambda r: hat(r, 0.04, 0.12, 0.9, 5000, 0.25), None, -23, 1),
          (46, 'Jazz Open Hat', lambda r: hat(r, 1.1, 3.0, 0.95, 5500, 0.3), None, -22, 1),
          (49, 'Jazz Crash', lambda r: cymbal(r, 1.1, 1.8, 1.4, 3000, 11000, 0.8), None, -20, 0),
          (51, 'Jazz Ride 1', lambda r: ride(r, 0.95, 1.8), None, -19, 0), (59, 'Jazz Ride 2', lambda r: ride(r, 1.05, 1.5), None, -19, 0),
          (53, 'Jazz Ride Bell', lambda r: inharmonic(980, (1, 2.76, 5.4, 8.9), (1, 0.6, 0.35, 0.2), (1.4, 0.8, 0.45, 0.2), 1.8, r, 0.25), None, -21, 0)]
    return _partial(S)


def _brush():
    """The Brush Kit (GM2 drum kit 41): the drums played with wire brushes - the snare is a swish and a soft tap, the cymbals are brushed; other keys are the 80s kit samples."""
    S = []
    S += [(35, 'Brush Kick 2', lambda r: kick(r, 95, 58, 0.04, 0.2, 0.05, 1.0, 0.45), None, -15, 0), (36, 'Brush Kick 1', lambda r: kick(r, 108, 55, 0.045, 0.24, 0.06, 1.0, 0.5), None, -15, 0),
          (37, 'Brush Tap', lambda r: brush_swish(r, 0.05, 2000, 8000, 0.004, 1.0, 0.2, 0.8), None, -21, 0),
          (38, 'Brush Slap', lambda r: brush_swish(r, 0.12, 2200, 9000, 0.008, 1.0, 0.4, 0.5), None, -17, 0),
          (39, 'Brush Tap 2', lambda r: brush_swish(r, 0.08, 3000, 9000, 0.003, 1.0, 0.25, 0.3), None, -20, 0),
          (40, 'Brush Swirl', lambda r: brush_swish(r, 0.55, 2500, 9500, 0.12, 1.0, 1.2, 0.2), None, -18, 0)]
    for n, f, d in ((41, 78, 1.08), (43, 92, 0.95), (45, 100, 1.0), (47, 108, 0.95), (48, 116, 0.95), (50, 150, 0.95)):     # audio286: decays x1.35
        S.append((n, 'Brush Tom %d Hz' % f, (lambda r, f=f, d=d: tom(r, f, d, 1.1, True) + 0.2 * brush_swish(r, 0.15, 2500, 8000, 0.01, 1.0, 1.1)), None, -16, 0))
    S += [(42, 'Brush Hat', lambda r: brush_swish(r, 0.07, 6000, 12000, 0.004, 1.0, 0.2), None, -24, 1), (44, 'Brush Pedal Hat', lambda r: brush_swish(r, 0.04, 5000, 11000, 0.003, 1.0, 0.15), None, -25, 1),
          (46, 'Brush Open Hat', lambda r: brush_swish(r, 0.6, 5500, 12000, 0.03, 1.0, 1.4), None, -24, 1),
          (49, 'Brush Crash', lambda r: brush_swish(r, 1.2, 3500, 12500, 0.05, 1.0, 2.4), None, -23, 0), (57, 'Brush Crash 2', lambda r: brush_swish(r, 1.0, 3500, 12500, 0.04, 1.0, 2.0), None, -23, 0),
          (51, 'Brush Ride 1', lambda r: brush_swish(r, 0.7, 4000, 11000, 0.06, 1.0, 1.6), None, -23, 0), (59, 'Brush Ride 2', lambda r: brush_swish(r, 0.55, 4500, 11500, 0.05, 1.0, 1.3), None, -23, 0)]
    return _partial(S)


def _electronic():
    """The Electronic Kit (GM2 drum kit 25): the 80s drum machine - a tight punchy kick, a gated noise snare, a layered clap, synth toms that fall in pitch; other keys are the 80s kit samples."""
    S = []
    gs = lambda r, soft=False: gate(snare(r, 200, 0.07, 0.2, 1200, 0.5, 1.0, 0.4, 1.4, 9500), 0.14 if not soft else 0.1, 0.03)
    S += [(35, 'Elec Kick 2', lambda r: kick(r, 190, 48, 0.025, 0.28, 0.5, 2.2, 0.4), lambda r: kick(r, 150, 50, 0.03, 0.25, 0.15, 1.4, 0.4), -14, 0),
          (36, 'Elec Kick 1', lambda r: kick(r, 220, 46, 0.03, 0.34, 0.6, 2.4, 0.45), lambda r: kick(r, 170, 48, 0.035, 0.3, 0.2, 1.5, 0.45), -14, 0),
          (37, 'Elec Rim', lambda r: sat(side_stick(r) * 1.3, 1.5), None, -19, 0),
          (38, 'Elec Snare 1', gs, lambda r: gs(r, True), -14, 0),
          (40, 'Elec Snare 2', lambda r: gate(snare(r, 260, 0.06, 0.16, 2000, 0.6, 1.0, 0.35, 1.5, 10000), 0.11, 0.03), lambda r: gate(snare(r, 250, 0.05, 0.12, 1800, 0.6, 0.6, 0.3, 1.4, 8000), 0.08, 0.03), -14, 0),
          (39, 'Elec Clap', lambda r: clap(r) + 0.5 * gate(clap(r), 0.12, 0.02), None, -16, 0)]
    for n, f, d in ((41, 80, 0.85), (43, 100, 0.76), (45, 125, 0.68), (47, 150, 0.63), (48, 180, 0.57), (50, 215, 0.51)):     # audio286: FluidR3's electronic toms ring about twice as long
        S.append((n, 'Elec Tom %d Hz' % f, (lambda r, f=f, d=d: synth_tom(r, f, d, 1.3)), (lambda r, f=f, d=d: synth_tom(r, f * 0.95, d * 0.8, 1.0)), -14, 0))
    return _partial(S)


def _orchestra():
    """The Orchestra Kit (GM2 drum kit 49): timpani on the toms, a concert bass drum, a marching snare, concert cymbals and castanets; other keys are the 80s kit samples."""
    S = []
    S += [(35, 'Concert BD 2', concert_bd, concert_bd, -14, 0), (36, 'Concert BD 1', lambda r: concert_bd(r) * 1.0, lambda r: concert_bd(r), -14, 0),
          (38, 'Concert Snare', lambda r: snare(r, 200, 0.09, 0.3, 1800, 0.35, 0.8, 0.6, 1.1, 10000), lambda r: snare(r, 195, 0.08, 0.2, 1700, 0.4, 0.5, 0.5, 1.1, 9000), -15, 0),
          (40, 'Snare Roll', lambda r: snare(r, 210, 0.09, 0.45, 1800, 0.3, 0.9, 0.8, 1.1, 10000), lambda r: snare(r, 205, 0.08, 0.3, 1700, 0.35, 0.5, 0.6, 1.1, 9000), -15, 0),
          (39, 'Castanets', castanets, None, -19, 0), (37, 'Wood Tap', lambda r: woodblock(r, 1500), None, -20, 0)]
    for n, f, d in ((41, 87, 1.6), (43, 98, 1.5), (45, 110, 1.4), (47, 123, 1.3), (48, 131, 1.2), (50, 147, 1.1)):
        S.append((n, 'Timpani %d Hz' % f, (lambda r, f=f, d=d: timp(r, f, d)), (lambda r, f=f, d=d: timp(r, f, d * 0.8) * 0.8), -14, 0))
    S += [(49, 'Concert Cymbal 1', lambda r: cymbal(r, 2.4, 3.6, 1.25, 2500, 12000, 0.8, 0.003), None, -19, 0), (57, 'Concert Cymbal 2', lambda r: cymbal(r, 2.0, 3.2, 1.35, 2800, 12000, 0.8, 0.003), None, -19, 0),
          (51, 'Suspended Cymbal', lambda r: cymbal(r, 2.8, 4.0, 1.1, 2500, 11000, 0.9, 0.12), None, -20, 0), (52, 'Gong', lambda r: inharmonic(180, (1, 1.47, 2.09, 2.56, 3.0, 4.2), (1, 0.7, 0.6, 0.45, 0.35, 0.25), (3.0, 2.4, 2.0, 1.6, 1.3, 1.0), 4.0, r, 0.1), None, -19, 0)]
    return _partial(S)


JAZZ, BRUSH, ELECTRONIC, ORCHESTRA = _jazz(), _brush(), _electronic(), _orchestra()
TABLES = {None: KIT, 'power': POWER, 'room': ROOM, 'jazz': JAZZ, 'brush': BRUSH, 'electronic': ELECTRONIC, 'orchestra': ORCHESTRA, '808': K808}
PREFIX = {'power': 'P ', 'room': 'R ', 'jazz': 'J ', 'brush': 'B ', 'electronic': 'E ', 'orchestra': 'O '}   # sample-name prefix of the keys a partial kit makes itself


import json as _json, os as _os
try: TRIM = _json.load(open(_os.path.join(_os.path.dirname(_os.path.abspath(__file__)), 'drumtrim.json')))
except OSError: TRIM = {}

def release_seconds(length_s):
    """A drum is not stopped by the key: the sample plays to its end. A release 12 times the sample length takes only about 8 dB off a hit that is let go at once."""
    return min(100.0, max(2.0, 12.0 * length_s))


def render(note, soft=False, kit=None, extra_db=0.0):
    """One hit of the kit: (samples as float, name, class, release seconds). soft=True: the soft-hit sample (only some keys have one). kit='power': the Power Kit table (only its own keys)."""
    name, fn, cls, level, softfn = TABLES[kit][note]
    level += TRIM.get(kit or 'std', {}).get(str(note), 0.0) + extra_db       # drumtrim.json: the per-key level of each kit matched to FluidR3 (audio266)
    if soft: fn, level = softfn, level - 3.0
    x = fn(np.random.default_rng(1000 + note))
    x = x - x.mean()
    fade = int(0.012 * SR)
    x[-fade:] *= np.linspace(1.0, 0.0, fade)
    head = x[: int(0.1 * SR)]
    if kit == 'sfx':                                              # the effects start slowly or are long: the loudest 150 ms count, not the first 100
        w = min(int(0.15 * SR), len(x) - 1); c = np.concatenate(([0.0], np.cumsum(x * x))); head = np.sqrt(np.max((c[w:] - c[:-w]) / w)) * np.ones(2)
    x = x * (10 ** (level / 20.0) / (math.sqrt(float(np.mean(head * head))) + 1e-12))
    pk = float(np.max(np.abs(x)))
    if pk > 0.89:                                                 # a peaky hit that wants more level: soft-clip the peaks (a plain scale-down would make the whole hit quieter than its key's level)
        x = 0.89 * np.tanh(x / 0.89); pk = float(np.max(np.abs(x)))
        if pk > 0.89: x *= 0.89 / pk
    return x, name, cls, release_seconds(len(x) / SR)
