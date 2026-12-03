"""A small SoundFont 2 (.sf2) writer: mono 16-bit samples, instruments with key / velocity zones, presets.
No dependencies except the standard library. Written for the fmsf tools; follows the SoundFont 2.01 file format."""
import struct

# generator numbers (SoundFont 2.01 spec, section 8.1.2)
GEN_FILTER_FC = 8
GEN_CHORUS_SEND, GEN_REVERB_SEND, GEN_PAN = 15, 16, 17
GEN_ATTACK_VOL, GEN_HOLD_VOL, GEN_DECAY_VOL, GEN_SUSTAIN_VOL, GEN_RELEASE_VOL = 34, 35, 36, 37, 38
GEN_INSTRUMENT, GEN_KEY_RANGE, GEN_VEL_RANGE = 41, 43, 44
GEN_ATTENUATION, GEN_COARSE_TUNE, GEN_FINE_TUNE, GEN_SAMPLE_ID, GEN_SAMPLE_MODES = 48, 51, 52, 53, 54
GEN_SCALE_TUNING, GEN_EXCLUSIVE_CLASS, GEN_ROOT_KEY = 56, 57, 58
RANGE_GENS = (GEN_KEY_RANGE, GEN_VEL_RANGE)


def timecents(seconds):
    import math
    return int(round(1200.0 * math.log2(seconds)))


def _name(s, n=20):
    b = s.encode('ascii', 'replace')[:n - 1]
    return b + b'\0' * (n - len(b))


def _chunk(cid, data):
    if len(data) & 1:
        data += b'\0'
    return cid + struct.pack('<I', len(data)) + data


def _list(lid, payload):
    return _chunk(b'LIST', lid + payload)


def _vorbis(data, rate, quality):
    import subprocess
    r = subprocess.run(['ffmpeg', '-v', 'error', '-f', 's16le', '-ar', str(rate), '-ac', '1', '-i', 'pipe:0', '-c:a', 'libvorbis', '-q:a', str(quality),
                        '-f', 'ogg', 'pipe:1'], input=data.tobytes(), capture_output=True, check=True)
    return r.stdout


class SF2:
    def __init__(self, name='Soundfont', comment='', copyright=''):
        self.name, self.comment, self.copyright = name, comment, copyright
        self.samples = []        # (name, int16 array, rate, root key, pitch correction)
        self.instruments = []    # (name, global_gens, zones)  zone = list of (gen, value)
        self.presets = []        # (name, program, bank, instrument index)

    def add_sample(self, name, data, rate, root_key, correction=0, loop=None, vorbis_quality=None):
        """loop: None, or (start, end) in samples from the start of this sample; turn it on in the zone with the sampleModes generator."""
        self.samples.append((name, data, rate, root_key, correction, loop, vorbis_quality))
        return len(self.samples) - 1

    def add_instrument(self, name, zones, global_gens=(), global_mods=()):
        """zones: a list of dicts {'key': (lo, hi), 'vel': (lo, hi), 'sample': id, 'gens': [(gen, value), ...]}
        global_mods: modulators of the whole instrument, (source, destination, amount, amount source, transform) each; one with the identity of a default modulator replaces its amount"""
        self.instruments.append((name, list(global_gens), zones, list(global_mods)))
        return len(self.instruments) - 1

    def add_preset(self, name, program, bank, instrument):
        self.presets.append((name, program, bank, instrument))

    def tobytes(self, vorbis_quality=None):
        """vorbis_quality None: a normal .sf2 (16-bit samples). A number (-1 to 10): an .sf3, every sample an Ogg Vorbis stream made by ffmpeg (libvorbis), about 8 to 10 times smaller."""
        import numpy as np
        # ---- sample data: every sample followed by 46 zero points
        smpl = bytearray()
        shdr = bytearray()
        for (name, data, rate, root, corr, loop, vq) in self.samples:
            data = np.asarray(data, dtype='<i2')
            if vorbis_quality is not None:
                ogg = _vorbis(data, int(rate), vq if vq is not None else vorbis_quality)     # a patch can ask for its own quality (noisy sounds need more)
                start = len(smpl)
                smpl += ogg
                end = len(smpl)
                n = len(data)
                ls, le = loop if loop else (max(0, n - 48), n - 1)      # in a .sf3 the loop points count from the start of the sample
                shdr += _name(name) + struct.pack('<IIIIIBbHH', start, end, ls, le, int(rate), root, corr, 0, 1 | 0x10)
                continue
            start = len(smpl) // 2
            smpl += data.tobytes()
            end = len(smpl) // 2
            smpl += b'\0' * (46 * 2)
            n = end - start
            if loop: ls, le = start + loop[0], start + loop[1]
            else: ls, le = (start + max(0, n - 48), end - 1)       # not looped: the loop points are only there to be valid
            shdr += _name(name) + struct.pack('<IIIIIBbHH', start, end, ls, le, int(rate), root, corr, 0, 1)
        shdr += _name('EOS') + struct.pack('<IIIIIBbHH', 0, 0, 0, 0, 0, 0, 0, 0, 0)
        # ---- instruments
        inst, ibag, igen, imod = bytearray(), bytearray(), bytearray(), bytearray()
        gen_count = 0
        bag_count = 0
        mod_count = 0

        def put_gens(gens):
            nonlocal gen_count
            out = bytearray()
            for g, v in gens:
                if g in RANGE_GENS:
                    out += struct.pack('<HBB', g, v[0], v[1])
                else:
                    out += struct.pack('<Hh', g, v)
                gen_count += 1
            return out
        for (name, gglobal, zones, gmods) in self.instruments:
            inst += _name(name) + struct.pack('<H', bag_count)
            if gglobal or gmods:
                ibag += struct.pack('<HH', gen_count, mod_count)
                igen += put_gens(gglobal)
                for (ms, md, ma, mas, mt) in gmods:
                    imod += struct.pack('<HHhHH', ms, md, ma, mas, mt)
                    mod_count += 1
                bag_count += 1
            for z in zones:
                gens = []
                if 'key' in z: gens.append((GEN_KEY_RANGE, z['key']))
                if 'vel' in z: gens.append((GEN_VEL_RANGE, z['vel']))
                gens += list(z.get('gens', []))
                gens.append((GEN_SAMPLE_ID, z['sample']))          # the sample id is always the last generator
                ibag += struct.pack('<HH', gen_count, mod_count)
                igen += put_gens(gens)
                bag_count += 1
        inst += _name('EOI') + struct.pack('<H', bag_count)
        ibag += struct.pack('<HH', gen_count, mod_count)
        igen += struct.pack('<Hh', 0, 0)
        imod += b'\0' * 10
        # ---- presets: one zone each, pointing at an instrument
        phdr, pbag, pgen = bytearray(), bytearray(), bytearray()
        for i, (name, program, bank, ii) in enumerate(self.presets):
            phdr += _name(name) + struct.pack('<HHHIII', program, bank, i, 0, 0, 0)
            pbag += struct.pack('<HH', i, 0)
            pgen += struct.pack('<Hh', GEN_INSTRUMENT, ii)
        phdr += _name('EOP') + struct.pack('<HHHIII', 255, 255, len(self.presets), 0, 0, 0)
        pbag += struct.pack('<HH', len(self.presets), 0)
        pgen += struct.pack('<Hh', 0, 0)
        pmod = b'\0' * 10
        info = _chunk(b'ifil', struct.pack('<HH', 2, 1)) + _chunk(b'isng', b'EMU8000\0') + _chunk(b'INAM', self.name.encode('ascii', 'replace') + b'\0')
        if self.comment: info += _chunk(b'ICMT', self.comment.encode('ascii', 'replace') + b'\0')
        if self.copyright: info += _chunk(b'ICOP', self.copyright.encode('ascii', 'replace') + b'\0')
        info += _chunk(b'ISFT', b'fmsf (Average Synth Software)\0')
        sdta = _chunk(b'smpl', bytes(smpl))
        pdta = (_chunk(b'phdr', bytes(phdr)) + _chunk(b'pbag', bytes(pbag)) + _chunk(b'pmod', pmod) + _chunk(b'pgen', bytes(pgen)) +
                _chunk(b'inst', bytes(inst)) + _chunk(b'ibag', bytes(ibag)) + _chunk(b'imod', imod) + _chunk(b'igen', bytes(igen)) + _chunk(b'shdr', bytes(shdr)))
        body = b'sfbk' + _list(b'INFO', info) + _list(b'sdta', sdta) + _list(b'pdta', pdta)
        return b'RIFF' + struct.pack('<I', len(body)) + body

    def save(self, path, vorbis_quality=None):
        data = self.tobytes(vorbis_quality)
        with open(path, 'wb') as f:
            f.write(data)
        return len(data)
