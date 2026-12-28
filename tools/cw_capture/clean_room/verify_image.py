import os
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bcdec
from xpak import Xpak

PNG_DIR = r'E:\Tools\Tools\Greyhound-kxboo\exports\nuketown84\world\images\black_ops_cw\ximages'

CASES = [
    ('i_t9_nt6_dirt_rocky_sand_c', 'wzmp_hd', 0x33b38b84631b8017, 99, 2048, 2048),
    ('i_cp_rave_wood_planks_worn_c', 'wzmp', 0x08201fd71cb9c19b, 72, 1024, 1024),
    ('i_cp_rave_wood_planks_worn_g', 'wzmp', 0x21370f57f928d97b, 80, 1024, 1024),
    ('i_cp_rave_wood_planks_worn_n', 'wzmp', 0x5d440db2e4e2e71f, 98, 1024, 1024),
]


def run(name, pack, key, fmt, w, h):
    x = Xpak(pack)
    rec = x.find(key)
    if rec is None:
        return '%s: key %016x not in %s' % (name, key, pack)
    raw = x.read_blob(rec)
    need = bcdec.mip_bytes(fmt, w, h)
    img = bcdec.decode_mip(fmt, w, h, raw[:need])
    png = np.asarray(Image.open(os.path.join(PNG_DIR, name + '.png')).convert('RGBA'))
    if png.shape != img.shape:
        return '%s: shape png %s decoded %s' % (name, png.shape, img.shape)
    diff = np.abs(png.astype(int) - img.astype(int))
    per_ch = diff.reshape(-1, 4).max(0)
    exact = float((diff.max(-1) == 0).mean())
    return ('%s  %s key %016x dxgi %d %dx%d  raw %d (mip0 needs %d, blob %d B on disk)\n'
            '    max abs err per channel RGBA %s, exact pixels %.4f%%'
            % (name, pack, key, fmt, w, h, len(raw), need, rec.blob_bytes, per_ch.tolist(), exact * 100))


if __name__ == '__main__':
    if len(sys.argv) == 7:
        cases = [(sys.argv[1], sys.argv[2], int(sys.argv[3], 0), int(sys.argv[4]), int(sys.argv[5]), int(sys.argv[6]))]
    else:
        cases = CASES
    for c in cases:
        print(run(*c))
