"""The Sound Effects Kit (General Standard / GM2 drum kit 57, bank 128 program 56): one effect per key, keys 39 to 84 as in the GS SFX set
(High Q, Slap, Scratch, Sticks, Clicks, Guitar noises, Laughing, Screaming, Punch, Heart Beat, Footsteps, Applause, Door, Windchime, Car, Siren, Train, Jet,
Helicopter, Starship, Gun Shot, Machine Gun, Laser, Explosion, Dog, Horse, Birds, Rain, Thunder, Wind, Seashore, Stream, Bubble).
Every sound is made by numpy (noise, filters, sine sweeps, formants), no samples. The keys not listed are silent. The sounds play to their end."""
import math
import numpy as np
import drumkit
from drumkit import _t, ex, hp, lp, bp, sweep, sat, burst, inharmonic, woodblock, SR, TWO_PI


def nz(rng, t): return rng.standard_normal(len(t))


def swept_noise(rng, t, f0, f1, width=0.45, bands=16, shape=1.0):
    """Noise whose band moves from f0 to f1 Hz (log scale) over the sound."""
    x = nz(rng, t)
    edges = np.geomspace(150.0, 10000.0, bands + 1)
    fc = np.geomspace(f0, f1, len(t)) if shape == 1.0 else f0 * (f1 / f0) ** (np.linspace(0, 1, len(t)) ** shape)
    y = np.zeros(len(t))
    for lo, hi in zip(edges[:-1], edges[1:]):
        c = math.sqrt(lo * hi)
        w = np.exp(-(np.log(c / fc) ** 2) / (2 * width ** 2))
        if w.max() < 0.02: continue
        y += w * bp(x, lo, hi, 2)
    return y


def path_noise(rng, t, fc, width=0.45, bands=16):
    """Noise whose band follows the curve fc(t) (Hz, an array)."""
    x = nz(rng, t)
    edges = np.geomspace(150.0, 10000.0, bands + 1)
    y = np.zeros(len(t))
    for lo, hi in zip(edges[:-1], edges[1:]):
        c = math.sqrt(lo * hi)
        w = np.exp(-(np.log(c / fc) ** 2) / (2 * width ** 2))
        if w.max() < 0.02: continue
        y += w * bp(x, lo, hi, 2)
    return y


def vowel(t, f0, formants, breath=0.1, rng=None):
    """A voice: a pulse train (f0 may be a curve) through formant filters [(Hz, gain), ...]."""
    f0 = np.broadcast_to(np.asarray(f0, dtype=float), t.shape)
    ph = np.cumsum(f0) / SR
    src = sum(np.sin(TWO_PI * k * ph) / k ** 0.8 for k in range(1, 24) if k * f0.max() < 5000)
    y = sum(g * bp(src, fr * 0.8, fr * 1.2, 2) for fr, g in formants)
    if breath and rng is not None: y = y + breath * sum(g * bp(nz(rng, t), fr * 0.8, fr * 1.2, 2) for fr, g in formants)
    return y


def env_ad(t, a, d):                                             # attack a seconds, then decay (-40 dB after d seconds)
    return np.minimum(1.0, t / max(a, 1e-4)) * ex(np.maximum(t - a, 0.0), d)


def place(parts, dur):
    """Mix short sounds into one buffer: [(start seconds, array, gain), ...]."""
    out = np.zeros(int(dur * SR))
    for at, x, g in parts:
        i = int(at * SR); n = min(len(x), len(out) - i)
        if n > 0: out[i:i + n] += g * x[:n]
    return out


# ---- the sounds ----

def high_q(rng): t = _t(0.3); return np.sin(TWO_PI * 1250 * t) * ex(t, 0.08) + 0.4 * np.sin(TWO_PI * 2500 * t) * ex(t, 0.03)
def slap(rng): t = _t(0.3); return hp(nz(rng, t), 700) * ex(t, 0.05) + 0.8 * sweep(t, 420, 180, 0.03) * ex(t, 0.08)
def scratch_push(rng): t = _t(0.4); return swept_noise(rng, t, 500, 4000) * np.sin(np.pi * np.minimum(t / 0.4, 1.0)) ** 0.7 * (1 + 0.5 * np.sin(TWO_PI * 70 * t))
def scratch_pull(rng): t = _t(0.4); return swept_noise(rng, t, 4000, 500) * np.sin(np.pi * np.minimum(t / 0.4, 1.0)) ** 0.7 * (1 + 0.5 * np.sin(TWO_PI * 70 * t))
def sticks(rng): return place([(0.0, woodblock(rng, 1900), 1.0), (0.14, woodblock(rng, 1900), 0.9)], 0.6)
def square_click(rng): t = _t(0.1); return np.sign(np.sin(TWO_PI * 1000 * t)) * np.where(t < 0.008, 1.0, 0.0) * 0.8
def metro_click(rng): return inharmonic(1500, (1.0, 2.3), (1.0, 0.4), (0.02, 0.01), 0.15, rng, 0.3)
def metro_bell(rng): return inharmonic(1750, (1.0, 2.76, 5.4), (1.0, 0.5, 0.25), (0.35, 0.2, 0.1), 0.9, rng, 0.2)


def guitar_slide(rng):
    t = _t(1.1); f = 196 * 2 ** (np.minimum(t / 0.9, 1.0) * 5 / 12.0)
    ph = np.cumsum(f) / SR
    x = sum(np.sin(TWO_PI * k * ph) / k for k in range(1, 9)) * ex(t, 1.0)
    return lp(x, 3500) + 0.15 * bp(nz(rng, t), 1500, 5000) * np.minimum(t / 0.9, 1.0) * ex(t, 1.0)


def guitar_cut_up(rng): t = _t(0.4); return swept_noise(rng, t, 500, 3500, 0.35) * np.minimum(1, t / 0.01) * ex(t, 0.35)
def guitar_cut_down(rng): t = _t(0.4); return swept_noise(rng, t, 3500, 500, 0.35) * np.minimum(1, t / 0.01) * ex(t, 0.35)


def bass_slap(rng):
    t = _t(0.6)
    return lp(sum(np.sin(TWO_PI * 82 * k * t) / k for k in range(1, 6)), 900) * ex(t, 0.28) + 0.5 * hp(nz(rng, t), 1500) * ex(t, 0.02)


def flute_click(rng): t = _t(0.12); return bp(nz(rng, t), 1800, 6000) * ex(t, 0.012) + 0.4 * np.sin(TWO_PI * 950 * t) * ex(t, 0.02)


def laughing(rng):
    t = _t(1.1); parts = []
    for i in range(4):
        tt = _t(0.2); f0 = np.linspace(260, 190, len(tt)) * (1.0 - 0.06 * i)
        parts.append((0.05 + 0.22 * i, vowel(tt, f0, [(750, 1.0), (1200, 0.6), (2600, 0.2)], 0.25, rng) * env_ad(tt, 0.015, 0.11), 1.0 - 0.1 * i))
    return place(parts, 1.1)


def screaming(rng):
    t = _t(1.3); f0 = 450 + 450 * np.sin(np.pi * np.minimum(t / 1.1, 1.0)) ** 0.6
    return sat(vowel(t, f0, [(900, 1.0), (1400, 0.7), (2800, 0.4)], 0.3, rng), 2.0) * np.minimum(1, t / 0.04) * np.where(t < 1.1, 1.0, np.exp(-(t - 1.1) / 0.05))


def punch(rng): t = _t(0.35); return sweep(t, 140, 48, 0.04) * ex(t, 0.12) + 0.8 * lp(nz(rng, t), 900) * ex(t, 0.05) + 0.2 * hp(nz(rng, t), 2500) * ex(t, 0.02)
def heartbeat(rng):
    t = _t(0.3); th = sweep(t, 80, 48, 0.05) * ex(t, 0.12) + 0.3 * lp(nz(rng, t), 300) * ex(t, 0.06)
    return place([(0.0, th, 1.0), (0.24, th, 0.75)], 0.75)


def footstep(rng, hard):
    t = _t(0.25); th = sweep(t, 110, 60, 0.03) * ex(t, 0.07) * 0.7 + bp(nz(rng, t), 250, 2600) * ex(t, 0.045 if hard else 0.07)
    return place([(0.0, th, 1.0), (0.5, th, 0.9)], 1.0)


def applause(rng):
    dur = 2.6; out = np.zeros(int(dur * SR)); n = 140
    swell = np.minimum(1.0, np.arange(len(out)) / SR / 0.3) * np.where(np.arange(len(out)) / SR > 2.0, np.exp(-(np.arange(len(out)) / SR - 2.0) / 0.2), 1.0)
    clap_ = bp(nz(rng, _t(0.06)), 900, 5500) * ex(_t(0.06), 0.02)
    for _ in range(n):
        i = int(rng.uniform(0, dur - 0.07) * SR); out[i:i + len(clap_)] += rng.uniform(0.3, 1.0) * clap_ * rng.choice([-1, 1])
    return out * swell + 0.15 * bp(nz(rng, _t(dur)), 1200, 6000) * swell


def door_creak(rng):
    t = _t(1.5); f = 330 + 90 * np.sin(TWO_PI * 0.9 * t) + 40 * np.sin(TWO_PI * 5.3 * t)
    ph = np.cumsum(f) / SR; x = sum(np.sin(TWO_PI * k * ph) / k for k in range(1, 7))
    return bp(x, 400, 3000) * (0.6 + 0.4 * np.sin(TWO_PI * 13 * t)) * np.sin(np.pi * np.minimum(t / 1.4, 1.0)) ** 0.5 + 0.1 * bp(nz(rng, t), 800, 3500)


def door_knock(rng):
    t = _t(0.25); k = sweep(t, 190, 100, 0.03) * ex(t, 0.07) + 0.5 * bp(nz(rng, t), 300, 2200) * ex(t, 0.025)
    return place([(0.0, k, 1.0), (0.2, k, 0.9), (0.4, k, 1.0)], 0.7)


def record_scratch(rng):
    t = _t(0.7); fc = 1500 + 1200 * np.sin(TWO_PI * 5 * t) * np.exp(-t / 0.5); env = np.abs(np.sin(TWO_PI * 2.5 * t + 0.4)) ** 0.5 * ex(t, 0.8)
    return path_noise(rng, t, np.maximum(fc, 300), 0.4) * env + 0.3 * np.sin(TWO_PI * np.cumsum(300 + 200 * np.sin(TWO_PI * 5 * t)) / SR) * env


def windchime(rng):
    dur = 2.8; parts = []
    for i in range(9):
        f = rng.choice([1568, 1760, 2093, 2349, 2637, 3136]) * rng.uniform(0.99, 1.01); d = rng.uniform(0.8, 1.4)
        parts.append((i * 0.17 + rng.uniform(0, 0.08), inharmonic(f, (1.0, 2.76, 5.4), (1.0, 0.35, 0.15), (d, d * 0.5, d * 0.25), 1.6), rng.uniform(0.5, 1.0)))
    return place(parts, dur)


def car_engine(rng):
    t = _t(2.2); f = 38 + 30 * (1 - np.exp(-t / 0.8)); ph = np.cumsum(f) / SR
    x = sum(np.sin(TWO_PI * k * ph + k) / k ** 0.7 for k in range(1, 16))
    return (lp(x, 700) * (0.7 + 0.3 * np.sin(TWO_PI * np.cumsum(f / 2) / SR * 2)) + 0.25 * lp(nz(rng, t), 500) * np.minimum(1, t / 0.1)) * np.where(t > 1.9, np.exp(-(t - 1.9) / 0.08), 1.0)


def car_stop(rng):
    t = _t(1.1); f = 1900 - 700 * (t / 1.1); ph = np.cumsum(f) / SR
    return (bp(sum(np.sin(TWO_PI * k * ph) / k for k in range(1, 5)), 1200, 4500) * 0.6 + 0.5 * bp(nz(rng, t), 1500, 4500)) * np.exp(-t / 0.55) * np.minimum(1, t / 0.03)


def car_pass(rng):
    t = _t(2.2); fc = 250 + 1500 * np.exp(-((t - 0.9) / 0.45) ** 2) ; amp = np.exp(-((t - 0.9) / 0.5) ** 2) ** 0.7
    return path_noise(rng, t, fc, 0.5) * amp + 0.4 * lp(nz(rng, t), 250) * amp


def car_crash(rng):
    t = _t(1.8); x = bp(nz(rng, t), 200, 7000) * ex(t, 0.35) + 0.6 * lp(nz(rng, t), 250) * ex(t, 0.5)
    glass = sum(bp(nz(rng, t), 3000, 9000) * burst(t, 0.05 + 0.12 * i + rng.uniform(0, 0.05), 0.1) for i in range(8))
    return x + 0.5 * glass + 0.3 * inharmonic(620, (1.0, 1.5, 2.2, 3.1), (1.0, 0.6, 0.4, 0.3), (0.5, 0.4, 0.3, 0.2), 1.8)


def siren(rng):
    t = _t(2.6); tri = 2 * np.abs(2 * ((t / 1.3) % 1.0) - 1) - 1; f = 750 + 170 * tri; ph = np.cumsum(f) / SR
    return sat(sum(np.sin(TWO_PI * k * ph) / k for k in range(1, 4)), 1.5) * np.minimum(1, t / 0.05) * np.where(t > 2.4, np.exp(-(t - 2.4) / 0.05), 1.0)


def train(rng):
    t = _t(2.4); out = lp(nz(rng, t), 220) * 0.4 * np.minimum(1, t / 0.3)
    for i in range(10):
        a = 0.1 + i * 0.19; out += bp(nz(rng, t), 250, 2500) * burst(t, a, 0.09) * (0.5 if i % 2 else 0.9)
    return out * np.where(t > 2.0, np.exp(-(t - 2.0) / 0.12), 1.0)


def jet(rng):
    t = _t(3.2); sw = np.sin(np.pi * np.minimum(t / 3.0, 1.0)) ** 1.5
    return (path_noise(rng, t, 500 + 2500 * sw, 0.7) + 0.5 * lp(nz(rng, t), 400)) * sw


def helicopter(rng):
    t = _t(2.2); am = 1 + 0.85 * np.sin(TWO_PI * 6.7 * t); am2 = 1 + 0.9 * np.sin(TWO_PI * 6.7 * t)
    return (bp(nz(rng, t), 50, 700) * am + 0.35 * bp(nz(rng, t), 700, 4500) * am2) * np.minimum(1, t / 0.25) * np.where(t > 1.9, np.exp(-(t - 1.9) / 0.08), 1.0)


def starship(rng):
    t = _t(2.6); sw = np.minimum(t / 2.0, 1.0); f = 55 + 60 * sw; ph = np.cumsum(f) / SR
    drone = np.sin(TWO_PI * ph) + 0.5 * np.sin(TWO_PI * 2.01 * ph + 2 * np.sin(TWO_PI * 0.7 * t))
    return (drone * 0.8 + 0.8 * path_noise(rng, t, 400 + 2500 * sw ** 1.5, 0.5) * (0.6 + 0.4 * np.sin(TWO_PI * 3 * t))) * np.sin(np.pi * np.minimum(t / 2.6, 1.0)) ** 0.8


def gun_shot(rng): t = _t(1.0); return bp(nz(rng, t), 200, 10000) * ex(t, 0.12) + 0.8 * bp(nz(rng, t), 40, 300) * ex(t, 0.3)


def machine_gun(rng):
    t = _t(1.3); x = np.zeros(len(t)); n = int(1.0 * 13)
    for i in range(n): x += (bp(nz(rng, t), 150, 9000) + 0.9 * bp(nz(rng, t), 40, 250)) * burst(t, i / 13.0, 0.06)
    return x * np.where(t > 1.0, np.exp(-(t - 1.0) / 0.08), 1.0)


def laser(rng):
    t = _t(0.7); f = 300 + 2400 * np.exp(-t / 0.07); ph = np.cumsum(f) / SR
    return (np.sin(TWO_PI * ph + 2.0 * np.exp(-t / 0.15) * np.sin(TWO_PI * ph)) + 0.4 * np.sin(2 * TWO_PI * ph)) * ex(t, 0.5) + 0.2 * hp(nz(rng, t), 2000) * ex(t, 0.025)


def explosion(rng):
    t = _t(2.2); return bp(nz(rng, t), 30, 220) * ex(t, 1.4) + 0.8 * bp(nz(rng, t), 220, 3500) * ex(t, 0.6) + 0.4 * bp(nz(rng, t), 3500, 10000) * ex(t, 0.12)


def dog(rng):
    parts = []
    for i, at in enumerate((0.0, 0.32)):
        tt = _t(0.2); f0 = np.linspace(330, 210, len(tt))
        parts.append((at, sat(vowel(tt, f0, [(700, 1.0), (1150, 0.6), (2400, 0.15)], 0.35, rng), 1.6) * env_ad(tt, 0.01, 0.1), 1.0 - 0.1 * i))
    return place(parts, 0.7)


def horse_gallop(rng):
    t = _t(0.2); clop = inharmonic(520, (1.0, 1.9), (1.0, 0.4), (0.04, 0.02), 0.2) + 0.5 * bp(nz(rng, t), 400, 3000) * ex(t, 0.025)
    parts = []
    for rep in range(3):
        for k, at in enumerate((0.0, 0.1, 0.23)): parts.append((rep * 0.55 + at, clop, 1.0 if k == 2 else 0.8))
    return place(parts, 1.9)


def birds(rng):
    parts = []
    for i in range(7):
        tt = _t(0.12); f = rng.uniform(2800, 4200) * (1 + 0.5 * np.linspace(0, 1, len(tt)) ** 0.7 * rng.choice([-0.4, 0.5]))
        parts.append((0.08 + 0.17 * i + (0.45 if i > 3 else 0), np.sin(TWO_PI * np.cumsum(f) / SR) * np.sin(np.pi * np.linspace(0, 1, len(tt))) ** 0.6, rng.uniform(0.5, 1.0)))
    return place(parts, 1.9)


def rain(rng):
    t = _t(3.0); x = bp(nz(rng, t), 1500, 9000) * 0.6 + 0.3 * bp(nz(rng, t), 400, 1500)
    drops = np.zeros(len(t))
    for _ in range(260):
        i = int(rng.uniform(0, 2.95) * SR); n = int(0.012 * SR); drops[i:i + n] += rng.uniform(0.3, 1.0) * hp(nz(rng, _t(0.012)), 3000)[:n] * np.exp(-np.arange(n) / (0.003 * SR))
    return (x + 0.8 * drops) * np.minimum(1, t / 0.2) * np.where(t > 2.7, np.exp(-(t - 2.7) / 0.1), 1.0)


def thunder(rng):
    t = _t(3.6); crack = hp(nz(rng, t), 1000) * ex(t, 0.06) * 0.7
    rumble = lp(nz(rng, t), 220) * (0.6 + 0.4 * np.abs(lp(nz(rng, t), 6))) * np.minimum(1, t / 0.08) * ex(t, 2.2)
    return crack + 1.3 * rumble / (rumble.std() + 1e-9) * 0.4 * ex(t, 2.5) + lp(nz(rng, t), 600) * ex(t, 0.4) * 0.5


def wind(rng):
    t = _t(3.2); g = 1 + 0.5 * lp(nz(rng, t), 1.2) / 0.1; fc = 450 + 250 * np.sin(TWO_PI * 0.5 * t) + 120 * lp(nz(rng, t), 2) / 0.1
    return path_noise(rng, t, np.clip(fc, 200, 1500), 0.55) * np.clip(g, 0.2, 2.0) * np.sin(np.pi * np.minimum(t / 3.2, 1.0)) ** 0.5


def seashore(rng):
    t = _t(3.6); sw = np.sin(np.pi * np.minimum(t / 3.5, 1.0)) ** 2
    return (bp(nz(rng, t), 300, 3000) + 0.4 * bp(nz(rng, t), 3000, 8000) * np.sin(np.pi * np.minimum(t / 3.5, 1.0)) ** 4) * sw


def stream(rng):
    t = _t(2.6); am = np.clip(1 + 1.6 * lp(nz(rng, t), 40) / 0.15, 0.1, 3.0)
    return (bp(nz(rng, t), 800, 5500) * am + 0.4 * bp(nz(rng, t), 2000, 8000) * np.clip(1 + 1.6 * lp(nz(rng, t), 55) / 0.15, 0.1, 3.0)) * np.minimum(1, t / 0.2) * np.where(t > 2.4, np.exp(-(t - 2.4) / 0.08), 1.0)


def bubble(rng): t = _t(0.25); return sweep(t, 380, 1300, 0.035) * ex(t, 0.07) + 0.2 * sweep(t, 760, 2600, 0.035) * ex(t, 0.04)


# key: (name, function, class, loudness dB (RMS of the loudest 150 ms), soft)
SFX = {}
for key, name, fn, level in (
        (39, 'High Q', high_q, -17), (40, 'Slap', slap, -16), (41, 'Scratch Push', scratch_push, -18), (42, 'Scratch Pull', scratch_pull, -18), (43, 'Sticks', sticks, -17),
        (44, 'Square Click', square_click, -20), (45, 'Metro Click', metro_click, -18), (46, 'Metro Bell', metro_bell, -18), (47, 'Guitar Slide', guitar_slide, -19),
        (48, 'Gtr Cut Up', guitar_cut_up, -19), (49, 'Gtr Cut Down', guitar_cut_down, -19), (50, 'Bass Slap', bass_slap, -16), (51, 'Flute Key Clk', flute_click, -22),
        (52, 'Laughing', laughing, -19), (53, 'Screaming', screaming, -17), (54, 'Punch', punch, -15), (55, 'Heart Beat', heartbeat, -17),
        (56, 'Footsteps 1', lambda r: footstep(r, True), -19), (57, 'Footsteps 2', lambda r: footstep(r, False), -21), (58, 'Applause', applause, -21),
        (59, 'Door Creak', door_creak, -21), (60, 'Door Knock', door_knock, -17), (61, 'Scratch', record_scratch, -18), (62, 'Windchime', windchime, -21),
        (63, 'Car Engine', car_engine, -19), (64, 'Car Stop', car_stop, -19), (65, 'Car Pass', car_pass, -21), (66, 'Car Crash', car_crash, -17),
        (67, 'Siren', siren, -21), (68, 'Train', train, -20), (69, 'Jetplane', jet, -21), (70, 'Helicopter', helicopter, -19), (71, 'Starship', starship, -20),
        (72, 'Gun Shot', gun_shot, -15), (73, 'Machine Gun', machine_gun, -18), (74, 'Lasergun', laser, -18), (75, 'Explosion', explosion, -15),
        (76, 'Dog', dog, -18), (77, 'Horse Gallop', horse_gallop, -19), (78, 'Birds', birds, -19), (79, 'Rain', rain, -24), (80, 'Thunder', thunder, -17),
        (81, 'Wind', wind, -23), (82, 'Seashore', seashore, -22), (83, 'Stream', stream, -24), (84, 'Bubble', bubble, -20)):
    SFX[key] = (name, fn, 0, level, None)

drumkit.TABLES['sfx'] = SFX
drumkit.PREFIX['sfx'] = 'S '
