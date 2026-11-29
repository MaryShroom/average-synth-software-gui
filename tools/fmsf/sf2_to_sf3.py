#!/usr/bin/env python3
"""Convert any .sf2 (16-bit samples) to an .sf3 (every sample Ogg Vorbis), e.g. FluidR3_GM.sf2 (141 MB) -> about 25 MB.

    python3 sf2_to_sf3.py FluidR3_GM.sf2 FluidR3_GM.sf3 [quality]      (quality -1..10, default 4)

Needs numpy and ffmpeg with libvorbis (the same as build_sf2.py --sf3). Presets, instruments and
modulators are copied untouched; only the sample chunk and the sample headers are rewritten
(loop points become relative to the start of each sample, as the .sf3 format wants).
24-bit extras (sm24) are dropped."""
import sys, struct, subprocess
from concurrent.futures import ThreadPoolExecutor
import numpy as np


def riff(buf):
    """-> {'INFO','sdta','pdta'} -> {chunk id: bytes}"""
    assert buf[:4] == b'RIFF' and buf[8:12] == b'sfbk', 'not a soundfont'
    out, pos = {}, 12
    while pos + 8 <= len(buf):
        cid, size = buf[pos:pos + 4], struct.unpack('<I', buf[pos + 4:pos + 8])[0]
        if cid == b'LIST':
            lid, sub, p, end = buf[pos + 8:pos + 12], {}, pos + 12, pos + 8 + size
            while p + 8 <= end:
                c, s = buf[p:p + 4], struct.unpack('<I', buf[p + 4:p + 8])[0]
                sub[c] = buf[p + 8:p + 8 + s]
                p += 8 + s + (s & 1)
            out[lid] = sub
        pos += 8 + size + (size & 1)
    return out


def chunk(cid, data):
    return cid + struct.pack('<I', len(data)) + data + (b'\0' if len(data) & 1 else b'')


def vorbis(pcm, rate, q):
    return subprocess.run(['ffmpeg', '-v', 'error', '-f', 's16le', '-ar', str(rate), '-ac', '1', '-i', 'pipe:0', '-c:a', 'libvorbis',
                           '-q:a', str(q), '-f', 'ogg', 'pipe:1'], input=pcm, capture_output=True, check=True).stdout


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    src, dst = sys.argv[1], sys.argv[2]
    q = float(sys.argv[3]) if len(sys.argv) > 3 else 4
    buf = open(src, 'rb').read()
    sf = riff(buf)
    smpl, shdr = sf[b'sdta'][b'smpl'], sf[b'pdta'][b'shdr']
    if sf[b'INFO'].get(b'ifil', b'\2\0')[:2] == b'\3\0':
        sys.exit('already an sf3')
    recs = [shdr[i:i + 46] for i in range(0, len(shdr), 46)]
    heads = []
    for r in recs[:-1]:                                    # last one is EOS
        name = r[:20]
        start, end, ls, le, rate, key, corr, link, typ = struct.unpack('<IIIIIBbHH', r[20:46])
        heads.append((name, start, end, ls, le, rate, key, corr, link, typ))
    jobs = {}
    for h in heads:
        if h[9] & 0x8000 == 0 and h[2] > h[1]:             # not a ROM sample, not empty
            jobs[(h[1], h[2])] = h[5]
    print('%d samples, %d distinct, %.1f MB of 16-bit data' % (len(heads), len(jobs), len(smpl) / 1e6), flush=True)

    def enc(k):
        s, e = k
        return k, vorbis(smpl[s * 2:e * 2], max(jobs[k], 8000), q)
    ogg, done = {}, 0
    with ThreadPoolExecutor(max_workers=8) as ex:
        for k, o in ex.map(enc, jobs):
            ogg[k] = o
            done += 1
            if done % 100 == 0:
                print('  %d / %d' % (done, len(jobs)), flush=True)
    out, new_hdr, where = bytearray(), bytearray(), {}
    for (name, start, end, ls, le, rate, key, corr, link, typ) in heads:
        if (start, end) not in ogg:
            new_hdr += name + struct.pack('<IIIIIBbHH', 0, 0, 0, 0, rate, key, corr, link, typ)
            continue
        if (start, end) not in where:
            where[(start, end)] = (len(out), len(out) + len(ogg[(start, end)]))
            out += ogg[(start, end)]
        a, b = where[(start, end)]
        n = end - start
        rl, rh = min(max(ls - start, 0), n - 1), min(max(le - start, 0), n)     # loop points relative to the sample
        new_hdr += name + struct.pack('<IIIIIBbHH', a, b, rl, rh, rate, key, corr, link, (typ & 0x7fff) | 0x10)
    new_hdr += recs[-1]
    info = b''.join(chunk(c, d) for c, d in sf[b'INFO'].items())
    info += chunk(b'ISFT', b'sf2_to_sf3 (Average Synth Software)\0')
    pdta = b''.join(chunk(c, (bytes(new_hdr) if c == b'shdr' else d)) for c, d in sf[b'pdta'].items())
    body = (b'sfbk' + chunk(b'LIST', b'INFO' + info) + chunk(b'LIST', b'sdta' + chunk(b'smpl', bytes(out))) + chunk(b'LIST', b'pdta' + pdta))
    open(dst, 'wb').write(b'RIFF' + struct.pack('<I', len(body)) + body)
    print('%s: %.1f MB (was %.1f MB)' % (dst, (len(body) + 8) / 1e6, len(buf) / 1e6))


main()
