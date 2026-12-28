#!/usr/bin/env python3
import os
import re
import struct
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bcdec
import terrain


def lin(c8):
    c = np.asarray(c8, np.float32) / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def srgb8(c):
    c = np.clip(c, 0, 1)
    return np.floor(np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055) * 255 + 0.5).astype(np.uint8)


class Terrain:
    def __init__(self, folder):
        self.folder = folder
        header = open(os.path.join(folder, 'header.terraingfx.bin'), 'rb').read()
        roots = open(os.path.join(folder, 'mapping_root_0010.bin'), 'rb').read()
        self.maps = terrain.parse_roots(header, roots)
        self.images = {}
        for sub in ('terrain_layers', 'terrain_images'):
            for f in os.listdir(os.path.join(folder, sub)):
                m = re.match(r'binding_(\d+)_ximage_([0-9a-f]+)\.', f)
                if m:
                    self.images[int(m.group(1))] = os.path.join(folder, sub, f)
        self._cache = {}

    def load(self, binding, dxgi_hint=None):
        if binding not in self._cache:
            from PIL import Image
            p = self.images[binding]
            if p.endswith('.png'):
                self._cache[binding] = np.array(Image.open(p).convert('RGBA'))
            else:
                d = open(p, 'rb').read()
                h, w = struct.unpack_from('<II', d, 12)
                fmt = struct.unpack_from('<I', d, 128)[0] if d[84:88] == b'DX10' else None
                off = 148 if fmt is not None else 128
                if fmt in (77, 78):
                    self._cache[binding] = bcdec.decode_bc3(d[off:], w, h)
                else:
                    self._cache[binding] = (fmt, w, h, d[off:])
        return self._cache[binding]

    def cell_coords(self, m, x, y):
        r = self.maps[m]
        return (x - r['origin'][0]) / r['cell'], (y - r['origin'][1]) / r['cell']

    def groups(self, index_map, m, x, y):
        fx, fy = self.cell_coords(m, x, y)
        gx, gy = fx - 0.5, fy - 0.5
        i0, j0 = int(np.floor(gx)), int(np.floor(gy))
        tx, ty = gx - i0, gy - j0
        h, w = index_map.shape
        out = {}
        for di, dj, wt in ((0, 0, (1 - tx) * (1 - ty)), (1, 0, tx * (1 - ty)), (0, 1, (1 - tx) * ty), (1, 1, tx * ty)):
            i, j = min(max(i0 + di, 0), w - 1), min(max(j0 + dj, 0), h - 1)
            k = int(index_map[j, i])
            out[k] = out.get(k, 0.0) + wt
        return sorted(out.items())

    def combined(self, comb_colour, m, x, y):
        r = self.maps[m]
        side = comb_colour.shape[0]
        u = (x - r['origin'][0]) / (r['cell'] * r['cells'][0]) * side - 0.5
        v = (y - r['origin'][1]) / (r['cell'] * r['cells'][1]) * side - 0.5
        i0, j0 = int(np.floor(u)), int(np.floor(v))
        tx, ty = u - i0, v - j0
        acc = np.zeros(4, np.float32)
        for di, dj, wt in ((0, 0, (1 - tx) * (1 - ty)), (1, 0, tx * (1 - ty)), (0, 1, (1 - tx) * ty), (1, 1, tx * ty)):
            px = comb_colour[min(max(j0 + dj, 0), side - 1), min(max(i0 + di, 0), side - 1)].astype(np.float32)
            acc += wt * np.array([*lin(px[:3]), px[3] / 255.0], np.float32)
        return acc[:3], acc[3]


def selftest(folder):
    t = Terrain(folder)
    ids = sorted(t.images)
    comb = {0: 169, 1: 245}
    idxb = {0: 173, 1: 248}
    for m in (0, 1):
        idx = t.load(idxb[m])[..., 0]
        col = t.load(comb[m])
        cells = t.maps[m]['cells'][0]
        k = col.shape[0] // cells
        print('mapping %d: cells %d, index map %s, combined map %s -> %dx%d texels per cell' % (m, cells, idx.shape, col.shape[:2], k, k))
        lum = (col[..., :3].astype(np.float32).mean(2)).reshape(cells, k, cells, k).mean((1, 3))
        print('  class: cells  mean luminance of the combined texels in those cells')
        for c in np.unique(idx):
            sel = idx == c
            if sel.sum() > 20:
                print('   %2d %8d  %.0f' % (c, sel.sum(), lum[sel].mean()))
    idx = t.load(idxb[1])[..., 0]
    rs = np.random.RandomState(1)
    worst = 0.0
    for _ in range(2000):
        x, y = rs.uniform(-4000, 4000, 2)
        g = t.groups(idx, 1, x, y)
        worst = max(worst, abs(sum(w for _, w in g) - 1.0))
        assert [a for a, _ in g] == sorted(a for a, _ in g)
    print('group weights sum to 1 (max error %.2g), indices ascending' % worst)


if __name__ == '__main__':
    folder = sys.argv[1]
    if len(sys.argv) >= 4:
        t = Terrain(folder)
        x, y = float(sys.argv[2]), float(sys.argv[3])
        m = 1 if abs(x) < 4096 and abs(y) < 4096 else 0
        print('mapping', m, 'groups', t.groups(t.load({0: 173, 1: 248}[m])[..., 0], m, x, y))
        rgb, gloss = t.combined(t.load({0: 169, 1: 245}[m]), m, x, y)
        print('combined linear rgb', np.round(rgb, 4), 'sRGB8', srgb8(rgb), 'gloss', round(float(gloss), 3))
    else:
        selftest(folder)
