#!/usr/bin/env python3
"""Build a SoundFont from FM patch files:  python3 build_sf2.py patches/dx_epiano.json [more.json ...] -o out.sf2 [--wav-dir DIR]
One preset per patch file (its bank and program), one sample per (root key, velocity layer), zones split at the middle between two root keys."""
import argparse, json, os, sys
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fmrender import render_note, to_int16, tail_decay_seconds
import drumkit
import sfxkit                                                   # registers the SFX kit table in drumkit
from sf2write import SF2, GEN_FILTER_FC, GEN_SCALE_TUNING, GEN_EXCLUSIVE_CLASS, GEN_RELEASE_VOL, GEN_ROOT_KEY, GEN_SAMPLE_MODES, GEN_HOLD_VOL, GEN_DECAY_VOL, GEN_SUSTAIN_VOL, GEN_PAN, GEN_FINE_TUNE, GEN_COARSE_TUNE, timecents


DEFAULT_FILTER_FC = 11700      # cents (7.0 kHz): the soundfont's own low-pass. 13500 (the default) means no filter at all, and then the player's Brightness / Resonance controls (CC 74 / 71) have nothing to move


ARGS = argparse.Namespace(cap_quality=None, cap_quality_drums=None)
LITE_KEEP_TOUCH = ('FM Grand Piano', 'FM Bright Piano', 'FM Electric Grand', 'FM Honky-tonk', 'FM Wurlitzer', 'FM Rhodes', 'DX E.Piano')   # the keyboards keep two touch layers in the lite build


def lite(p):
    """The lite build for a small RAM: a soundfont is decoded into memory at load (16 bit per sample), and the sample count is the cost. One touch layer (rendered at the mean velocity) for every patch but the keyboards, which keep two; the e-pianos with 6 semitones between samples; a 24 kHz rate where the sound is low-passed anyway."""
    p = dict(p)
    L = p['velocity_layers']
    if p['name'] in LITE_KEEP_TOUCH:
        if len(L) > 2: L = [dict(L[0], hi=L[1]['hi']), L[2]]
    elif len(L) > 1:
        L = [{'velocity': int(round(sum(l['velocity'] for l in L) / len(L))), 'lo': 1, 'hi': 127}]
    p['velocity_layers'] = L
    if p['name'] in ('FM Rhodes', 'DX E.Piano'): p['keys'] = dict(p['keys'], step=max(6, p['keys']['step']))
    if p.get('lowpass_hz') and p['lowpass_hz'] <= 7500 and p.get('sample_rate', 44100) > 24000: p['sample_rate'] = 24000
    return p


# Stereo: the samples are mono, so the width is made by the zones. (detune cents, spread 0..1, key pan 0..1[, pair, mono_below]), by General MIDI program:
#   detune+spread: every zone is played twice from the same sample (no extra memory), one copy left and one right, tuned a few cents apart (a slow chorus beat; the samples of such a patch are made 3 dB quieter, so the loudness stays: attenuation is not used, players scale it differently).
#   pair: instead of the same sample twice, a second sample is rendered with other noise (the tonal part stays the same, the noise is different on each side): a real stereo noise, for sea, rain, applause, gunshots (costs the memory of a second sample).
#   mono_below: the zones whose root key is below it stay in the centre (a bass).
#   key pan: the pan follows the key (low notes left, high notes right, like the instrument on a stage); one voice only.
STEREO = [((0, 2), (2.2, 0.65, 0.30)), ((3, 3), (3.5, 0.7, 0.30)), ((4, 5), (2.5, 0.6, 0.20)), ((6, 7), (0, 0, 0.30)), ((8, 15), (0, 0, 0.50)), ((16, 23), (4.0, 0.7, 0)),
          ((24, 26), (0, 0, 0.35)), ((27, 27), (4.0, 0.8, 0)), ((28, 28), (0, 0, 0.30)), ((29, 30), (4.0, 0.8, 0)), ((31, 31), (0, 0, 0.30)),
          ((32, 39), (3.0, 0.5, 0, False, 48)),
          ((40, 47), (0, 0, 0.35)), ((48, 55), (6.0, 0.85, 0)), ((56, 60), (0, 0, 0.20)), ((61, 63), (4.0, 0.7, 0)), ((64, 79), (0, 0, 0.20)),
          ((80, 87), (5.0, 0.7, 0)), ((88, 95), (7.0, 0.85, 0)), ((96, 103), (5.0, 0.8, 0)), ((104, 119), (0, 0, 0.30)),
          ((120, 120), (0, 0, 0.30)), ((123, 123), (6.0, 0.8, 0)), ((124, 124), (0, 0, 0)), ((121, 127), (0, 1.0, 0, True))]

# The drum kits: the pan of every key in percent (- left, + right), the kit as the drummer plays it seen from the audience; other keys (percussion) by the key.
DRUM_PAN = {27: -14, 28: 0, 29: 0, 30: -1, 31: -5, 32: 2, 33: 0, 34: -1, 35: 0, 36: 0, 37: 2, 38: 0, 39: 1, 40: 1, 41: 0, 42: 92, 43: 0, 44: 97, 45: 0, 46: 92, 47: 0, 48: 0, 49: -1, 50: 0, 51: -6, 52: 1, 53: -15, 54: 4, 55: 3, 56: 22, 57: 7, 58: 0, 59: 3, 60: 0, 61: 1, 62: 0, 63: 0, 64: 0, 65: -31, 66: 3, 67: 3, 68: 2, 69: 6, 70: 5, 71: 0, 72: 0, 73: 99, 74: 99, 75: 2, 76: 1, 77: 1, 78: -100, 79: -100, 80: 0, 81: 0, 82: 9, 83: 0, 84: 0, 85: 0, 86: -96, 87: -99}   # audio285: FluidR3 pan of every key (measured from its standard kit): everything centred, the hi-hats hard right (the 808 kit has them centred, see drum_pan)


KIT_PAN = {'808': {42: 0, 44: 0, 46: 0, 56: 0, 62: -95, 63: -95, 64: -95}, 'orchestra': {42: 0, 44: 12, 46: 12}, 'brush': {58: -98}}   # FluidR3's kits that differ from its standard kit: the 808 has its hats centred and its congas hard left, the orchestra kit has its hats in the centre


def drum_pan(note, kit=None):
    ko = KIT_PAN.get(kit)
    if ko and note in ko: return int(round(5 * ko[note]))
    return int(round(5 * DRUM_PAN.get(note, 0)))


def stereo_of(p):
    s = None
    if 'stereo' in p:
        s = p['stereo']
        if not s: return (0, 0, 0, False, 0)
        return (s.get('detune', 0), s.get('spread', 0), s.get('key_pan', 0), bool(s.get('pair')), s.get('mono_below', 0))
    for (lo, hi), v in STEREO:
        if lo <= p['program'] <= hi:
            v = tuple(v)
            return v + {3: (False, 0), 4: (0,), 5: ()}[len(v)]
    return (0, 0, 0, False, 0)


def emit_zones(raw, st):
    """The zones of a preset from the raw zones (one per key range and velocity layer): one voice, or a pair of voices (left and right) as `st` says."""
    detune, spread, key_pan, pair, mono_below = st
    out = []
    for r in raw:
        z = {'key': (r['klo'], r['khi']), 'vel': r['vel']}
        kp = key_pan * 500.0 * max(-1.0, min(1.0, ((r['klo'] + min(r['khi'], 100)) / 2.0 - 60.0) / 30.0)) if key_pan else 0.0
        if spread and (pair or detune) and r['root'] >= mono_below:
            for sgn in (-1, 1):
                pan = max(-500, min(500, int(round(sgn * spread * 500 + kp))))
                gens = r['gens'] + [(GEN_PAN, pan)]
                if not pair: gens.append((GEN_FINE_TUNE, int(round(sgn * detune / 2.0))))
                out.append(dict(z, sample=(r['sid2'] if pair and sgn > 0 else r['sid']), gens=gens))
        else: out.append(dict(z, sample=r['sid'], gens=r['gens'] + ([(GEN_PAN, int(round(kp)))] if kp else [])))
    return out


def doubled(st, root):
    return bool(st[1]) and bool(st[3] or st[0]) and root >= st[4]


def vq(p):
    q = p.get('vorbis_quality')
    cap = ARGS.cap_quality
    if cap is not None and ARGS.cap_quality_drums is not None and p.get('bank') == 128: cap = max(cap, ARGS.cap_quality_drums)   # noise (hats, shakers) is the hardest thing for Vorbis
    return min(q, cap) if (q is not None and cap is not None) else q


def key_zones(first, last, step):
    roots = list(range(first, last + 1, step))
    if roots[-1] != last and last - roots[-1] > step // 2:
        roots.append(last)
    zones = []
    for i, r in enumerate(roots):
        lo = 0 if i == 0 else (roots[i - 1] + r) // 2 + 1
        hi = 127 if i == len(roots) - 1 else (r + roots[i + 1]) // 2
        zones.append((r, lo, hi))
    return zones


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('patches', nargs='+')
    ap.add_argument('-o', '--output', required=True)
    ap.add_argument('--wav-dir', help='also write every rendered sample as a .wav (to listen to them)')
    ap.add_argument('--name', default='ASS FM Soundfont')
    ap.add_argument('--comment', default='Sounds made by offline FM synthesis (sine operators) with the fmsf tools of Average Synth Software.')
    ap.add_argument('--copyright', default='Average Synth Software contributors, MIT License')
    ap.add_argument('--mono', action='store_true', help='no stereo widening (see STEREO)')
    ap.add_argument('--lite', action='store_true', help='a smaller build for RAM: about 35 percent fewer samples (one touch layer for most patches, see lite())')
    ap.add_argument('--cap-quality', type=float, metavar='Q', help='with --sf3: no patch is encoded above this Vorbis quality (a patch may ask for more, for a smaller or a cleaner file)')
    ap.add_argument('--cap-quality-drums', type=float, metavar='Q', help='with --cap-quality: the drum kits (bank 128) may be encoded up to this quality instead (noise needs more bits)')
    ap.add_argument('--sf3', type=float, metavar='QUALITY', help='write an .sf3: every sample Ogg Vorbis at this libvorbis quality (-1 to 10; 4 is a good start). Needs ffmpeg with libvorbis. Name the output .sf3')
    a = ap.parse_args()
    ARGS.cap_quality = a.cap_quality; ARGS.cap_quality_drums = a.cap_quality_drums
    sf = SF2(a.name, a.comment, a.copyright)
    presets = []
    kit_samples = {}
    built = {}                                                     # name -> (patch, raw zones, longest): the presets that others are made of (alias)
    plist = [(pf, json.load(open(pf))) for pf in a.patches]
    plist.sort(key=lambda t: (bool(t[1].get('alias')), t[1].get('kit') is not True))   # the 80s kit first: the other kits share its samples                # a preset made of another one is built after it
    for pf, p in plist:
        if p.get('kit'):                                           # the drum kit: one sample per key, the key never changes the pitch
            zones = []
            power = p.get('kit') in drumkit.PREFIX              # the Power / Room Kit: its own kicks, snares and toms; every other key shares the sample of the 80s kit
            ktab = drumkit.TABLES.get(p.get('kit'))
            k808 = p.get('kit') == '808'                           # the TR-808 kit: all its own sounds, only the keys of K808
            table = {**drumkit.KIT, **drumkit.K808} if k808 else (ktab if p.get('kit') == 'sfx' else drumkit.KIT)   # the 808 kit: its own sounds, every other key is the 80s kit's sample (the 808 has no bongos, whistles ...)   # the SFX kit has only its own keys
            for note in sorted(table):
                layers = [(False, (1, 127))] if table[note][4] is None else [(True, (1, 84)), (False, (85, 127))]   # soft and hard hit where the key has both
                for soft, vel in layers:
                    own = (k808 and note in drumkit.K808) or (power and note in ktab)
                    if (power or k808) and not own:                   # same sample as the 80s kit (it must be built first: its file name sorts first)
                        satt = drumkit.TRIM.get('_shared_atten', {}).get(p['kit'], {}).get(str(note))       # a shared key that is too loud in this kit: its own, quieter copy of the sample (drumtrim.json _shared_atten); a zone attenuation would cut by different amounts in different players
                        if satt:
                            x, nm, cls, rel = drumkit.render(note, soft, None, -satt)
                            sid = sf.add_sample('%s %d%s' % ((drumkit.PREFIX.get(p['kit'], '8 ') + nm)[:20], note, ' s' if soft else ''), to_int16(x), drumkit.SR, note, vorbis_quality=vq(p))
                        else:
                            sid, nm, cls, rel = kit_samples[(note, soft)]
                    else:
                        x, nm, cls, rel = drumkit.render(note, soft, '808' if k808 else (p['kit'] if own else None))
                        sid = sf.add_sample('%s %d%s' % ((drumkit.PREFIX[p['kit']] if power and own else '') + nm[:10], note, ' s' if soft else ''), to_int16(x), drumkit.SR, note, vorbis_quality=vq(p))
                        if not power and not k808: kit_samples[(note, soft)] = (sid, nm, cls, rel)
                    zg = [(GEN_ROOT_KEY, note), (GEN_SCALE_TUNING, 0), (GEN_RELEASE_VOL, timecents(rel))]
                    if not a.mono and p.get('kit') != 'sfx' and drum_pan(note, p.get('kit')): zg.append((GEN_PAN, drum_pan(note, p.get('kit'))))
                    if cls: zg.append((GEN_EXCLUSIVE_CLASS, cls))
                    zones.append({'key': (note, note), 'vel': vel, 'sample': sid, 'gens': zg})
                    if a.wav_dir and not ((power or k808) and not own):
                        import wave
                        os.makedirs(a.wav_dir, exist_ok=True)
                        with wave.open(os.path.join(a.wav_dir, 'drum_%s%03d_%s%s.wav' % (p['kit'] + '_' if power else ('808_' if k808 else ''), note, nm.replace(' ', '_'), '_soft' if soft else '')), 'wb') as w:
                            w.setnchannels(1); w.setsampwidth(2); w.setframerate(drumkit.SR); w.writeframes(to_int16(x).tobytes())
            ii = sf.add_instrument(p['name'], zones, [])
            presets.append((p.get('bank', 128), p.get('program', 0), p['name'], ii))
            print('%-14s %d samples' % (p['name'], len(zones)))
            continue
        if p.get('alias'):                                         # a preset made of the samples of another one (no extra memory): other stereo, filter, tuning
            bp, braw, blongest = built[p['alias']]
            st = (0, 0, 0, False, 0) if a.mono else stereo_of(p if 'stereo' in p else bp)
            bst = (0, 0, 0, False, 0) if a.mono else stereo_of(bp)
            assert all(doubled(st, r['root']) == doubled(bst, r['root']) for r in braw), '%s: the stereo must be doubled (or not) like %s, the samples are made for it' % (p['name'], p['alias'])
            zones = emit_zones(braw, st);  longest = blongest
            if p.get('coarse'): zones = [dict(z, gens=z['gens'] + [(GEN_COARSE_TUNE, int(p['coarse']))]) for z in zones]
            p = dict(bp, **p)                                      # what the alias patch says (name, bank, program, release, filter_fc ...) over the base patch
        else:
            if a.lite: p = lite(p)
            st = (0, 0, 0, False, 0) if a.mono else stereo_of(p)
            raw = []; longest = 0.0
            for (root, klo, khi) in key_zones(p['keys']['first'], p['keys']['last'], p['keys']['step']):
                pz = dict(p, target_rms_db=p['target_rms_db'] - 3.0) if doubled(st, root) else p
                for li, layer in enumerate(p['velocity_layers']):
                    x, loop = render_note(pz, root, layer['velocity'])
                    longest = max(longest, len(x) / p['sample_rate'])
                    sid = sf.add_sample('%s %d v%d' % (p['name'][:10], root, li + 1), to_int16(x), p['sample_rate'], root, loop=loop, vorbis_quality=vq(p))
                    sid2 = None
                    if st[3] and doubled(st, root):                # a second sample with other noise for the right side
                        x2, loop2 = render_note(dict(pz, seed=1000), root, layer['velocity'])
                        sid2 = sf.add_sample('%s %d r%d' % (p['name'][:10], root, li + 1), to_int16(x2), p['sample_rate'], root, loop=loop2, vorbis_quality=vq(p))
                    zg = [(GEN_ROOT_KEY, root)]
                    if loop:   # hold the level while the natural decay is in the sample, then let it die away at the decay of the slowest carrier (100 dB take 2.5 x the time of 40 dB)
                        zg += [(GEN_SAMPLE_MODES, 3 if p['loop'].get('stop_on_release') else 1), (GEN_HOLD_VOL, timecents(max(0.001, loop[0] / p["sample_rate"]))),
                               (GEN_DECAY_VOL, timecents(min(100.0, 2.5 * tail_decay_seconds(p, root)))), (GEN_SUSTAIN_VOL, int(p['loop'].get('floor_db', 90) * 10))]
                    raw.append({'root': root, 'klo': klo, 'khi': khi, 'vel': (layer['lo'], layer['hi']), 'sid': sid, 'sid2': sid2, 'gens': zg})
                    if a.wav_dir:
                        import wave
                        os.makedirs(a.wav_dir, exist_ok=True)
                        with wave.open(os.path.join(a.wav_dir, '%s_%03d_v%d.wav' % (os.path.splitext(os.path.basename(pf))[0], root, li + 1)), 'wb') as w:
                            w.setnchannels(1); w.setsampwidth(2); w.setframerate(p['sample_rate']); w.writeframes(to_int16(x).tobytes())
            zones = emit_zones(raw, st)
            built[p['name']] = (p, raw, longest)
        rel = p.get('release', 0.4)
        if p.get('one_shot'): rel = max(rel, drumkit.release_seconds(longest))      # a one-shot sound plays to its end, the key being let go does not cut it
        gl = [(GEN_RELEASE_VOL, timecents(rel))]
        if p.get('filter_fc', DEFAULT_FILTER_FC) is not False: gl.append((GEN_FILTER_FC, int(p.get('filter_fc', DEFAULT_FILTER_FC))))
        gm = []                                                     # the touch of the patch: the standard says a soft note is quieter by up to 96 dB (the velocity curve) and darker by up to 2400 cents; a patch sets its own amounts (the engine reads them)
        if p.get('vel_att') is not None: gm.append((0x0502, 48, int(p['vel_att']), 0, 0))     # centibels at velocity 1 (the standard: 960)
        if p.get('vel_fc') is not None: gm.append((0x0102, 8, int(p['vel_fc']), 0, 0))        # cents at velocity 1 (the standard: -2400)
        ii = sf.add_instrument(p['name'], zones, gl, gm)
        presets.append((p.get('bank', 0), p['program'], p['name'], ii))
        print('%-14s %d samples' % (p['name'], len(zones)))
    for bank, program, name, ii in sorted(presets):                 # presets in bank / program order, as the format asks
        sf.add_preset(name, program, bank, ii)
    n = sf.save(a.output, a.sf3)
    print('%s: %.2f MB' % (a.output, n / 1e6))


if __name__ == '__main__':
    main()
