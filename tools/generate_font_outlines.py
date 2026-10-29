"""Generates Resources/fonts/outlines.json from the four bundled TrueType fonts.

The lettering feature builds its geometry from these glyph outlines directly (see Source/CadText.cpp) instead of asking the
operating system to load the fonts, so the result is identical on every machine and no system font code runs.

Usage:  python tools/generate_font_outlines.py
Reads Resources/fonts/{sans,condensed,mono,stencil}.ttf (SIL Open Font License, see the OFL-*.txt files beside them).
Characters: printable ASCII and Latin-1 where the font has them. Each glyph stores its advance width and its contours as
flattened x, y, on-curve triplets in font units (TrueType quadratic outlines, composites resolved, kerning not used).
"""
import json
import os
import struct

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'Resources', 'fonts')
FONTS = {'sans': 'sans.ttf', 'condensed': 'condensed.ttf', 'monospaced': 'mono.ttf', 'stencil': 'stencil.ttf'}


class Font:
    def __init__(self, data):
        self.d = data
        count = struct.unpack_from('>H', data, 4)[0]
        self.tables = {}
        for i in range(count):
            tag, _, off, length = struct.unpack_from('>4sIII', data, 12 + 16 * i)
            self.tables[tag.decode('latin-1')] = (off, length)
        head = self.tables['head'][0]
        self.upm = struct.unpack_from('>H', data, head + 18)[0]
        self.loca_long = struct.unpack_from('>h', data, head + 50)[0]
        self.num_glyphs = struct.unpack_from('>H', data, self.tables['maxp'][0] + 4)[0]
        self.num_hmetrics = struct.unpack_from('>H', data, self.tables['hhea'][0] + 34)[0]
        self.cmap = self._cmap()
        self.loca = self._loca()

    def _loca(self):
        off = self.tables['loca'][0]
        n = self.num_glyphs + 1
        if self.loca_long:
            return list(struct.unpack_from('>%dI' % n, self.d, off))
        return [v * 2 for v in struct.unpack_from('>%dH' % n, self.d, off)]

    def _cmap(self):
        base = self.tables['cmap'][0]
        n = struct.unpack_from('>H', self.d, base + 2)[0]
        best = None
        for i in range(n):
            pid, eid, off = struct.unpack_from('>HHI', self.d, base + 4 + 8 * i)
            fmt = struct.unpack_from('>H', self.d, base + off)[0]
            if fmt == 4 and (pid, eid) in ((3, 1), (0, 3), (0, 4), (3, 10)) and best is None:
                best = base + off
        if best is None:
            raise RuntimeError('no format 4 cmap')
        seg = struct.unpack_from('>H', self.d, best + 6)[0] // 2
        ends = struct.unpack_from('>%dH' % seg, self.d, best + 14)
        starts = struct.unpack_from('>%dH' % seg, self.d, best + 16 + 2 * seg)
        deltas = struct.unpack_from('>%dh' % seg, self.d, best + 16 + 4 * seg)
        range_off_pos = best + 16 + 6 * seg
        offsets = struct.unpack_from('>%dH' % seg, self.d, range_off_pos)
        out = {}
        for i in range(seg):
            for c in range(starts[i], ends[i] + 1):
                if c == 0xFFFF:
                    continue
                if offsets[i] == 0:
                    g = (c + deltas[i]) & 0xFFFF
                else:
                    p = range_off_pos + 2 * i + offsets[i] + 2 * (c - starts[i])
                    g = struct.unpack_from('>H', self.d, p)[0]
                    if g:
                        g = (g + deltas[i]) & 0xFFFF
                if g:
                    out[c] = g
        return out

    def advance(self, g):
        off = self.tables['hmtx'][0]
        i = min(g, self.num_hmetrics - 1)
        return struct.unpack_from('>H', self.d, off + 4 * i)[0]

    def glyph(self, g, depth=0):
        """Contours as lists of (x, y, on) in font units."""
        start, end = self.loca[g], self.loca[g + 1]
        if end == start:
            return []
        p = self.tables['glyf'][0] + start
        d = self.d
        n = struct.unpack_from('>h', d, p)[0]
        p += 10
        if n >= 0:
            ends = struct.unpack_from('>%dH' % n, d, p); p += 2 * n
            ilen = struct.unpack_from('>H', d, p)[0]; p += 2 + ilen
            count = ends[-1] + 1 if n else 0
            flags = []
            while len(flags) < count:
                f = d[p]; p += 1; flags.append(f)
                if f & 8:
                    r = d[p]; p += 1; flags.extend([f] * r)
            xs, ys, v = [], [], 0
            for f in flags:
                if f & 2:
                    dx = d[p]; p += 1; v += dx if f & 16 else -dx
                elif not f & 16:
                    v += struct.unpack_from('>h', d, p)[0]; p += 2
                xs.append(v)
            v = 0
            for f in flags:
                if f & 4:
                    dy = d[p]; p += 1; v += dy if f & 32 else -dy
                elif not f & 32:
                    v += struct.unpack_from('>h', d, p)[0]; p += 2
                ys.append(v)
            contours, s = [], 0
            for e in ends:
                contours.append([(xs[i], ys[i], flags[i] & 1) for i in range(s, e + 1)])
                s = e + 1
            return contours
        if depth > 4:
            return []
        contours = []
        while True:
            flags, index = struct.unpack_from('>HH', d, p); p += 4
            if flags & 1:
                a, b = struct.unpack_from('>hh', d, p); p += 4
            else:
                a, b = struct.unpack_from('>bb', d, p); p += 2
            m = [1.0, 0.0, 0.0, 1.0]
            if flags & 8:
                m[0] = m[3] = struct.unpack_from('>h', d, p)[0] / 16384.0; p += 2
            elif flags & 0x40:
                m[0], m[3] = [x / 16384.0 for x in struct.unpack_from('>hh', d, p)]; p += 4
            elif flags & 0x80:
                m = [x / 16384.0 for x in struct.unpack_from('>hhhh', d, p)]; p += 8
            dx, dy = (a, b) if flags & 2 else (0, 0)
            for c in self.glyph(index, depth + 1):
                contours.append([(round(m[0] * x + m[2] * y + dx), round(m[1] * x + m[3] * y + dy), on) for x, y, on in c])
            if not flags & 0x20:
                break
        return contours


def main():
    out = {}
    for key, name in FONTS.items():
        font = Font(open(os.path.join(ROOT, name), 'rb').read())
        glyphs = {}
        for code in list(range(32, 127)) + list(range(161, 256)):
            g = font.cmap.get(code)
            if g is None:
                continue
            flat = [[v for (x, y, on) in c for v in (x, y, on)] for c in font.glyph(g)]
            glyphs[str(code)] = {'a': font.advance(g), 'c': flat}
        cap = max((y for c in font.glyph(font.cmap[ord('H')]) for (x, y, on) in c), default=font.upm * 0.7)
        out[key] = {'upm': font.upm, 'cap': cap, 'glyphs': glyphs}
        print(key, len(glyphs), 'glyphs, cap height', cap, 'of', font.upm)
    path = os.path.join(ROOT, 'outlines.json')
    with open(path, 'w') as f:
        json.dump(out, f, separators=(',', ':'))
    print('wrote', os.path.getsize(path), 'bytes')


main()
