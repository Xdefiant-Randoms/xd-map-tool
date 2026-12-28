import numpy as np
from scipy.ndimage import map_coordinates

_SIZE = 64


def _rotations(rng, count):
    out = []
    for _ in range(count):
        q, _r = np.linalg.qr(rng.normal(size=(3, 3)))
        out.append(q.astype(np.float32))
    return out


class Noise:
    def __init__(self, seed):
        rng = np.random.default_rng(seed)
        self.lattice = rng.random((_SIZE, _SIZE, _SIZE), dtype=np.float32)
        self.rot = _rotations(rng, 10)
        self.off = rng.random((10, 3)).astype(np.float32) * _SIZE

    def value(self, p):
        cell = np.floor(p)
        frac = p - cell
        frac = frac * frac * frac * (frac * (frac * 6.0 - 15.0) + 10.0)
        coords = (cell + frac).T
        return map_coordinates(self.lattice, coords, order=1, mode="grid-wrap", prefilter=False)

    def fbm(self, p, freq, octaves=5, gain=0.5, lacunarity=2.07):
        p = np.asarray(p, np.float32) * np.float32(freq)
        total = np.zeros(len(p), np.float32)
        amp = 1.0
        norm = 0.0
        for o in range(octaves):
            q = p @ self.rot[o % 10].T + self.off[o % 10]
            total += np.float32(amp) * self.value(q)
            norm += amp
            amp *= gain
            p = p * np.float32(lacunarity)
        return total / np.float32(norm)

    def ridged(self, p, freq, octaves=4, gain=0.55, lacunarity=2.1, sharp=1.0):
        p = np.asarray(p, np.float32) * np.float32(freq)
        total = np.zeros(len(p), np.float32)
        amp = 1.0
        norm = 0.0
        for o in range(octaves):
            q = p @ self.rot[(o + 5) % 10].T + self.off[(o + 5) % 10]
            ridge = 1.0 - np.abs(self.value(q) * 2.0 - 1.0)
            total += np.float32(amp) * ridge ** np.float32(2.0 * sharp)
            norm += amp
            amp *= gain
            p = p * np.float32(lacunarity)
        return total / np.float32(norm)

    def warp(self, p, freq, amount, octaves=3):
        d = np.stack([self.fbm(p + np.float32(17.0 * k), freq, octaves) for k in range(3)], 1) - 0.5
        return np.asarray(p, np.float32) + d.astype(np.float32) * np.float32(2.0 * amount)


def smoothstep(lo, hi, x):
    span = np.asarray(hi - lo, np.float32)
    span = np.where(np.abs(span) < 1e-9, 1e-9, span)
    t = np.clip((x - lo) / span, 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)
