"""Rewrite the modulators of the instruments of an existing sf2/sf3 without touching the samples: python3 setmods.py in out mods.json
mods.json: {"<instrument name>": {"vel_att": cB or null, "vel_fc": cents or null}, "*": {...} for all}"""
import struct, sys, json
def chunks(b, o, end):
    while o < end:
        cid = b[o:o+4]; sz = struct.unpack('<I', b[o+4:o+8])[0]
        yield cid, o, sz
        o += 8 + sz + (sz & 1)
def run(src, dst, mods):
    d = open(src, 'rb').read()
    # find pdta
    for cid, o, sz in chunks(d, 12, len(d)):
        if cid == b'LIST' and d[o+8:o+12] == b'pdta': pstart, pend = o, o + 8 + sz
    sub = {}
    for cid, o, sz in chunks(d, pstart + 12, pend): sub[cid] = d[o+8:o+8+sz]
    inst = [(sub[b'inst'][i:i+20].split(b'\0')[0].decode(), struct.unpack('<H', sub[b'inst'][i+20:i+22])[0]) for i in range(0, len(sub[b'inst']), 22)]
    ibag = [struct.unpack('<HH', sub[b'ibag'][i:i+4]) for i in range(0, len(sub[b'ibag']), 4)]
    imod = [sub[b'imod'][i:i+10] for i in range(0, len(sub[b'imod']), 10)]
    igen = sub[b'igen']
    def gens_of(bag):
        g0 = ibag[bag][0]; g1 = ibag[bag+1][0]
        return [struct.unpack('<HH', igen[4*g:4*g+4]) for g in range(g0, g1)]
    newbags = []   # per instrument: list of (genNdx, [mod bytes])
    for i in range(len(inst) - 1):
        b0, b1 = inst[i][1], inst[i+1][1]; bags = []
        for b in range(b0, b1):
            m0, m1 = ibag[b][1], ibag[b+1][1]
            bags.append([ibag[b][0], [imod[m] for m in range(m0, m1)]])
        want = mods.get(inst[i][0], mods.get('*'))
        if want:
            new = []
            if want.get('vel_att') is not None: new.append((0x0502, 48, int(want['vel_att']), 0, 0))
            if want.get('vel_fc') is not None: new.append((0x0102, 8, int(want['vel_fc']), 0, 0))
            if new:
                first_gens = gens_of(b0)
                is_global = not any(g == 53 for g, _ in first_gens)
                if not is_global: bags.insert(0, [ibag[b0][0], []])
                keep = []
                for m in bags[0][1]:
                    s, de, a, sa, t = struct.unpack('<HHhHH', m)
                    if any((s, de, sa, t) == (x[0], x[1], x[3], x[4]) for x in new): continue
                    keep.append(m)
                bags[0][1] = keep + [struct.pack('<HHhHH', *x) for x in new]
        newbags.append(bags)
    ninst = bytearray(); nbag = bytearray(); nmod = bytearray(); bagc = 0; modc = 0
    for i, bags in enumerate(newbags):
        ninst += inst[i][0].encode().ljust(20, b'\0') + struct.pack('<H', bagc)
        for g, ms in bags:
            nbag += struct.pack('<HH', g, modc); bagc += 1
            for m in ms: nmod += m; modc += 1
    ninst += b'EOI'.ljust(20, b'\0') + struct.pack('<H', bagc)
    nbag += struct.pack('<HH', len(igen) // 4 - 1, modc)
    nmod += b'\0' * 10
    sub[b'inst'], sub[b'ibag'], sub[b'imod'] = bytes(ninst), bytes(nbag), bytes(nmod)
    order = [c for c, _, _ in chunks(d, pstart + 12, pend)]
    pd = b'pdta'
    for c in order:
        x = sub[c]; pd += c + struct.pack('<I', len(x)) + x + (b'\0' if len(x) & 1 else b'')
    plist = b'LIST' + struct.pack('<I', len(pd)) + pd
    out = d[:pstart] + plist + d[pend:]
    out = out[:4] + struct.pack('<I', len(out) - 8) + out[8:]
    open(dst, 'wb').write(out)
if __name__ == '__main__':
    run(sys.argv[1], sys.argv[2], json.load(open(sys.argv[3])))
