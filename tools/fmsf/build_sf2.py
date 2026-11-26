#!/usr/bin/env python3
"""Build a SoundFont from FM patch files:  python3 build_sf2.py patches/dx_epiano.json [more.json ...] -o out.sf2 [--wav-dir DIR]
One preset per patch file (its bank and program), one sample per (root key, velocity layer), zones split at the middle between two root keys."""
import argparse, json, os, sys
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fmrender import render_note, to_int16
from sf2write import SF2, GEN_RELEASE_VOL, GEN_ROOT_KEY, GEN_SAMPLE_MODES, timecents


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
    a = ap.parse_args()
    sf = SF2(a.name, a.comment, a.copyright)
    for pf in a.patches:
        p = json.load(open(pf))
        zones = []
        for (root, klo, khi) in key_zones(p['keys']['first'], p['keys']['last'], p['keys']['step']):
            for li, layer in enumerate(p['velocity_layers']):
                x = render_note(p, root, layer['velocity'])
                sid = sf.add_sample('%s %d v%d' % (p['name'][:10], root, li + 1), to_int16(x), p['sample_rate'], root)
                zones.append({'key': (klo, khi), 'vel': (layer['lo'], layer['hi']), 'sample': sid, 'gens': [(GEN_ROOT_KEY, root)]})
                if a.wav_dir:
                    import wave
                    os.makedirs(a.wav_dir, exist_ok=True)
                    with wave.open(os.path.join(a.wav_dir, '%s_%03d_v%d.wav' % (os.path.splitext(os.path.basename(pf))[0], root, li + 1)), 'wb') as w:
                        w.setnchannels(1); w.setsampwidth(2); w.setframerate(p['sample_rate']); w.writeframes(to_int16(x).tobytes())
        gl = [(GEN_RELEASE_VOL, timecents(p.get('release', 0.4))), (GEN_SAMPLE_MODES, 0)]
        ii = sf.add_instrument(p['name'], zones, gl)
        sf.add_preset(p['name'], p['program'], p.get('bank', 0), ii)
        print('%-14s %d samples' % (p['name'], len(zones)))
    n = sf.save(a.output)
    print('%s: %.2f MB' % (a.output, n / 1e6))


if __name__ == '__main__':
    main()
