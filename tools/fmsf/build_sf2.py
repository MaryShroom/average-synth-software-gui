#!/usr/bin/env python3
"""Build a SoundFont from FM patch files:  python3 build_sf2.py patches/dx_epiano.json [more.json ...] -o out.sf2 [--wav-dir DIR]
One preset per patch file (its bank and program), one sample per (root key, velocity layer), zones split at the middle between two root keys."""
import argparse, json, os, sys
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fmrender import render_note, to_int16, tail_decay_seconds
import drumkit
from sf2write import SF2, GEN_FILTER_FC, GEN_SCALE_TUNING, GEN_EXCLUSIVE_CLASS, GEN_RELEASE_VOL, GEN_ROOT_KEY, GEN_SAMPLE_MODES, GEN_HOLD_VOL, GEN_DECAY_VOL, GEN_SUSTAIN_VOL, timecents


DEFAULT_FILTER_FC = 11700      # cents (7.0 kHz): the soundfont's own low-pass. 13500 (the default) means no filter at all, and then the player's Brightness / Resonance controls (CC 74 / 71) have nothing to move


ARGS = argparse.Namespace(cap_quality=None)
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


def vq(p):
    q = p.get('vorbis_quality')
    cap = ARGS.cap_quality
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
    ap.add_argument('--lite', action='store_true', help='a smaller build for RAM: about 35 percent fewer samples (one touch layer for most patches, see lite())')
    ap.add_argument('--cap-quality', type=float, metavar='Q', help='with --sf3: no patch is encoded above this Vorbis quality (a patch may ask for more, for a smaller or a cleaner file)')
    ap.add_argument('--sf3', type=float, metavar='QUALITY', help='write an .sf3: every sample Ogg Vorbis at this libvorbis quality (-1 to 10; 4 is a good start). Needs ffmpeg with libvorbis. Name the output .sf3')
    a = ap.parse_args()
    ARGS.cap_quality = a.cap_quality
    sf = SF2(a.name, a.comment, a.copyright)
    presets = []
    kit_samples = {}
    for pf in a.patches:
        p = json.load(open(pf))
        if p.get('kit'):                                           # the drum kit: one sample per key, the key never changes the pitch
            zones = []
            power = p.get('kit') in ('power', 'room')              # the Power / Room Kit: its own kicks, snares and toms; every other key shares the sample of the 80s kit
            ktab = drumkit.ROOM if p.get('kit') == 'room' else drumkit.POWER
            k808 = p.get('kit') == '808'                           # the TR-808 kit: all its own sounds, only the keys of K808
            table = drumkit.K808 if k808 else drumkit.KIT
            for note in sorted(table):
                layers = [(False, (1, 127))] if table[note][4] is None else [(True, (1, 84)), (False, (85, 127))]   # soft and hard hit where the key has both
                for soft, vel in layers:
                    own = k808 or (power and note in ktab)
                    if power and not own:                          # same sample as the 80s kit (it must be built first: its file name sorts first)
                        sid, nm, cls, rel = kit_samples[(note, soft)]
                    else:
                        x, nm, cls, rel = drumkit.render(note, soft, '808' if k808 else (p['kit'] if own else None))
                        sid = sf.add_sample('%s %d%s' % ((('R ' if p['kit'] == 'room' else 'P ') if power and own else '') + nm[:10], note, ' s' if soft else ''), to_int16(x), drumkit.SR, note, vorbis_quality=vq(p))
                        if not power and not k808: kit_samples[(note, soft)] = (sid, nm, cls, rel)
                    zg = [(GEN_ROOT_KEY, note), (GEN_SCALE_TUNING, 0), (GEN_RELEASE_VOL, timecents(rel))]
                    if cls: zg.append((GEN_EXCLUSIVE_CLASS, cls))
                    zones.append({'key': (note, note), 'vel': vel, 'sample': sid, 'gens': zg})
                    if a.wav_dir and not (power and not own):
                        import wave
                        os.makedirs(a.wav_dir, exist_ok=True)
                        with wave.open(os.path.join(a.wav_dir, 'drum_%s%03d_%s%s.wav' % (p['kit'] + '_' if power else ('808_' if k808 else ''), note, nm.replace(' ', '_'), '_soft' if soft else '')), 'wb') as w:
                            w.setnchannels(1); w.setsampwidth(2); w.setframerate(drumkit.SR); w.writeframes(to_int16(x).tobytes())
            ii = sf.add_instrument(p['name'], zones, [])
            presets.append((p.get('bank', 128), p.get('program', 0), p['name'], ii))
            print('%-14s %d samples' % (p['name'], len(zones)))
            continue
        if a.lite: p = lite(p)
        zones = []; longest = 0.0
        for (root, klo, khi) in key_zones(p['keys']['first'], p['keys']['last'], p['keys']['step']):
            for li, layer in enumerate(p['velocity_layers']):
                x, loop = render_note(p, root, layer['velocity'])
                longest = max(longest, len(x) / p['sample_rate'])
                sid = sf.add_sample('%s %d v%d' % (p['name'][:10], root, li + 1), to_int16(x), p['sample_rate'], root, loop=loop, vorbis_quality=vq(p))
                zg = [(GEN_ROOT_KEY, root)]
                if loop:   # hold the level while the natural decay is in the sample, then let it die away at the decay of the slowest carrier (100 dB take 2.5 x the time of 40 dB)
                    zg += [(GEN_SAMPLE_MODES, 1), (GEN_HOLD_VOL, timecents(loop[0] / p['sample_rate'])),
                           (GEN_DECAY_VOL, timecents(min(100.0, 2.5 * tail_decay_seconds(p, root)))), (GEN_SUSTAIN_VOL, int(p['loop'].get('floor_db', 90) * 10))]
                zones.append({'key': (klo, khi), 'vel': (layer['lo'], layer['hi']), 'sample': sid, 'gens': zg})
                if a.wav_dir:
                    import wave
                    os.makedirs(a.wav_dir, exist_ok=True)
                    with wave.open(os.path.join(a.wav_dir, '%s_%03d_v%d.wav' % (os.path.splitext(os.path.basename(pf))[0], root, li + 1)), 'wb') as w:
                        w.setnchannels(1); w.setsampwidth(2); w.setframerate(p['sample_rate']); w.writeframes(to_int16(x).tobytes())
        rel = p.get('release', 0.4)
        if p.get('one_shot'): rel = max(rel, drumkit.release_seconds(longest))      # a one-shot sound plays to its end, the key being let go does not cut it
        gl = [(GEN_RELEASE_VOL, timecents(rel))]
        if p.get('filter_fc', DEFAULT_FILTER_FC) is not False: gl.append((GEN_FILTER_FC, int(p.get('filter_fc', DEFAULT_FILTER_FC))))
        ii = sf.add_instrument(p['name'], zones, gl)
        presets.append((p.get('bank', 0), p['program'], p['name'], ii))
        print('%-14s %d samples' % (p['name'], len(zones)))
    for bank, program, name, ii in sorted(presets):                 # presets in bank / program order, as the format asks
        sf.add_preset(name, program, bank, ii)
    n = sf.save(a.output, a.sf3)
    print('%s: %.2f MB' % (a.output, n / 1e6))


if __name__ == '__main__':
    main()
