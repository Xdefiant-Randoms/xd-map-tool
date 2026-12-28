#!/usr/bin/env python3
import math
import os
import random
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import dxpp


def sat(x):
    return min(1.0, max(0.0, x))


def reveal_uv(uv, scale, offset, rot):
    a = (uv[0] + offset[0]) * scale[0] - 0.5
    b = (uv[1] + offset[1]) * scale[1] - 0.5
    s, c = math.sin(rot), math.cos(rot)
    return (b * s + c * a + 0.5, b * c - a * s + 0.5)


def reveal_alpha(R, v, ramp, soft, invert):
    if invert:
        R = 1.0 - R
    t = sat(v * 0.998 + 0.001)
    u = sat(1.0 - t)
    p = sat(ramp)
    lo = sat(u - (t ** p) * soft)
    hi = sat((u ** p) * soft + u)
    return sat((R - lo) / (hi - lo)) if hi != lo else (1.0 if R - lo > 0 else 0.0)


def main():
    path = sys.argv[1]
    n = int(sys.argv[sys.argv.index('--n') + 1]) if '--n' in sys.argv else 2000
    txt = open(path, encoding='latin1').read()
    pp = dxpp.PP(txt)
    cmp_ins = [i for i in pp.ins.values() if i.text.startswith('fcmp') and re.search(r', 5\.000000e-01$', i.text)]
    cmp_ins = [i for i in cmp_ins if 'olt' in i.text or 'ult' in i.text]
    if not cmp_ins:
        raise SystemExit('no `alpha < 0.5` compare found')
    ins = cmp_ins[-1]
    alpha_id = int(re.search(r'%(\d+),', ins.text).group(1))
    members = pp.members
    print('alpha value id %%%d, g_MaterialInstanceData members: %s' % (alpha_id, {k: v for k, v in members.items() if 'reveal' in v.lower() or 'Reveal' in v}))
    worst = 0.0
    worst_prod = 0.0
    rnd = random.Random(7)
    for _ in range(n):
        P = dict(revealScale=(rnd.uniform(0.3, 3), rnd.uniform(0.3, 3)), revealOffset=(rnd.uniform(-1, 1), rnd.uniform(-1, 1)),
                 revealRotation=rnd.uniform(-3, 3), invertRevealMap=rnd.random() < 0.3, alphaRevealSoftEdge=rnd.uniform(0, 1),
                 alphaRevealRamp=rnd.uniform(0, 1.2))
        uv = (rnd.uniform(-2, 2), rnd.uniform(-2, 2))
        vtx = rnd.uniform(0, 1)
        Rmap = {}

        def tex_value(coords):
            key = (round(coords[0], 6), round(coords[1], 6))
            if key not in Rmap:
                Rmap[key] = rnd.random()
            return Rmap[key]

        by_off = {}
        for off, name in members.items():
            if name in P:
                v = P[name]
                if isinstance(v, tuple):
                    by_off[off], by_off[off + 4] = v
                else:
                    by_off[off] = float(v)

        other = {}

        def leaf(kind, info):
            if kind == 'in':
                sig, comp = info
                if (sig, comp) == (2, 0):
                    return vtx
                if sig == 3:
                    return uv[comp]
                return 0.0
            if kind == 'buf':
                return by_off.get(info[0], 0.0)
            if kind == 'sample':
                name, coords, comp = info
                if members.get(name, '') == 'revealMap':
                    return tex_value(coords)
                return other.setdefault((name, comp), rnd.random())
            raise KeyError(kind)

        got = dxpp.Evalr(pp, leaf).val(alpha_id)
        want = reveal_alpha(tex_value(reveal_uv(uv, P['revealScale'], P['revealOffset'], P['revealRotation'])), vtx,
                            P['alphaRevealRamp'], P['alphaRevealSoftEdge'], P['invertRevealMap'])
        ca = [v for (k, c), v in other.items() if c == 3]
        want_prod = want * vtx * (ca[0] if ca else 1.0)
        worst = max(worst, abs(got - want))
        worst_prod = max(worst_prod, abs(got - want_prod))
    print('max |shader - reveal()|           over %d random draws: %.3g' % (n, worst))
    print('max |shader - colorMap.a*v*reveal()| over %d random draws: %.3g' % (n, worst_prod))
    print('=> formula:', 'reveal' if worst < 1e-4 else ('colorMap.a * vertexAlpha * reveal' if worst_prod < 1e-4 else 'NEITHER'))


if __name__ == '__main__':
    main()
