#!/usr/bin/env python3
"Cold War (T9) spline-model deformation: the vertex shader's maths, re-implemented from its DXIL disassembly."
import argparse
import itertools
import json
import math
import os
import re
import struct
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

EXPORT = r"E:\Tools\Tools\Greyhound-kxboo\exports\nuketown84"
DEF_SPLINES = os.path.join(EXPORT, r"splines\black_ops_cw\xrawfiles\cw_pool_01B_167112765\splined_models.json")
DEF_ROWS = os.path.join(EXPORT, r"black_ops_cw\placements\run_01\models\spline.json")
DEF_MODELS = os.path.join(EXPORT, r"assets\models")
DXC = r"C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\dxc.exe"
REF_ZONE = "techset_mp_nuketown6.ff"
REF_HASH = bytes.fromhex("f31aad4a4c7ec093cd471aacf01bd344")

C90 = -4.371138828673793e-08
S180 = 8.742277657347586e-08
VERTICAL_EPS = 0.009999999776482582
NORMAL_SCALE, NORMAL_BIAS = 2.0019569396972656, -1.0019569396972656

AXIS = {
    0: ((1, 0, 0), (0, 1, 0), (0, 0, 1)),
    1: ((-1, S180, 0), (-S180, -1, 0), (0, 0, 1)),
    2: ((C90, -1, 0), (1, C90, 0), (0, 0, 1)),
    3: ((C90, 1, 0), (-1, C90, 0), (0, 0, 1)),
    4: ((C90, 0, -1), (0, 1, 0), (1, 0, C90)),
    5: ((C90, 0, 1), (0, 1, 0), (-1, 0, C90)),
}


def axis_matrix(t):
    return np.array(AXIS.get(int(t), AXIS[0]), dtype=np.float64)


class Splines:

    def __init__(self, path):
        d = json.load(open(path))
        segs = d['Segments']
        self.nseg = len(segs)
        self.seg_dist = np.array([s['distFromStartNode'] for s in segs])
        self.seg_len = np.array([s['length'] for s in segs])
        self.bez = np.array([s['bezierEval'] for s in segs]).reshape(-1, 4, 3)
        self.der = np.array([s['entBezierDerEval'] for s in segs]).reshape(-1, 3, 3)
        self.ent2al = np.array([s['entToAlignedRowMajor'] for s in segs]).reshape(-1, 3, 3)
        self.m2w = np.array([s['modelToWldRowMajor'] for s in segs]).reshape(-1, 3, 3)
        self.m2w_o = np.array([s['modelToWld_origin'] for s in segs])
        self.bank = np.array([s['bankAngleBezierEval'] for s in segs])
        self.inst = {r['SplineInstanceIndex']: r for r in d['Instances']}


def select_segment(sp, begin, end, d):
    d = np.asarray(d, dtype=np.float64)
    if end - begin <= 1:
        return np.full(d.shape, end - 1, dtype=np.int64)
    dist = sp.seg_dist[begin + 1:end]
    return begin + np.searchsorted(dist, d, side='right')


def select_segment_scalar(sp, begin, end, d):
    first = end
    i = begin + 1
    while i < end:
        if sp.seg_dist[i] > d:
            first = i
            break
        i += 1
    return first - 1


def segment_frames(sp, k, tclamp):
    t = tclamp[:, None]
    T = sp.der[k, 2] + t * sp.der[k, 1] + t * t * sp.der[k, 0]
    f = T / np.linalg.norm(T, axis=1, keepdims=True)
    vertical = np.hypot(f[:, 0], f[:, 1]) <= VERTICAL_EPS
    z = np.zeros_like(f[:, 0])
    v = np.where(vertical[:, None],
                 np.stack([f[:, 2], z, -f[:, 0]], 1),
                 np.stack([-f[:, 1], f[:, 0], z], 1))
    s = v / np.linalg.norm(v, axis=1, keepdims=True)
    u = np.cross(f, s)
    E = sp.ent2al[k]
    F = np.einsum('ni,nij->nj', f, E)
    S = np.einsum('ni,nij->nj', s, E)
    U = np.einsum('ni,nij->nj', u, E)
    b = sp.bank[k]
    th = ((b[:, 3] * tclamp + b[:, 2]) * tclamp + b[:, 1]) * tclamp + b[:, 0]
    c, sn = np.cos(th)[:, None], np.sin(th)[:, None]
    return F, c * S - sn * U, sn * S + c * U


def to_r(inst, pos):
    PA = np.array(inst['prefabAxisRowMajor']).reshape(3, 3)
    q = np.array(inst['prefabOrigin']) + inst['prefabScale'] * (np.asarray(pos, dtype=np.float64) @ PA)
    return q @ axis_matrix(inst['spliningAxisType'])


def deform_r(sp, inst, r, n1=None):
    sc = inst['modelScale']
    org = np.array(inst['modelSplineOrigin'])
    along = r[:, 0] * sc - org[0]
    lateral = inst['leftRightOffset'] + r[:, 1] * sc - org[1]
    up = inst['upDownOffset'] + r[:, 2] * sc - org[2]
    d = along / inst['modelXExtent'] * inst['instanceLength'] + inst['distFromStartNode']
    k = select_segment(sp, int(inst['segmentBegin']), int(inst['segmentEnd']), d)
    traw = (d - sp.seg_dist[k]) / sp.seg_len[k]
    tc = np.minimum(traw, 1.0)
    F, S, U = segment_frames(sp, k, tc)
    c0, c1, c2, c3 = (sp.bez[k, i] for i in range(4))
    tt = traw[:, None]
    P_in = ((c3 * tt + c2) * tt + c1) * tt + c0
    P_out = c0 + c1 + c2 + c3 + F * ((traw - 1.0) * sp.seg_len[k])[:, None]
    P = np.where((traw > 1.0)[:, None], P_out, P_in)
    A = P + lateral[:, None] * S + up[:, None] * U
    W = sp.m2w[k]
    world = np.einsum('ni,nij->nj', A, W) + sp.m2w_o[k]
    if n1 is None:
        return world
    n2 = n1[:, 0:1] * F + n1[:, 1:2] * S + n1[:, 2:3] * U
    n3 = np.einsum('ni,nij->nj', n2, W)
    return world, n3 / np.linalg.norm(n3, axis=1, keepdims=True)


def deform(sp, inst, pos, nrm=None):
    r = to_r(inst, pos)
    if nrm is None:
        return deform_r(sp, inst, r)
    PA = np.array(inst['prefabAxisRowMajor']).reshape(3, 3)
    n1 = (np.asarray(nrm, dtype=np.float64) @ PA) @ axis_matrix(inst['spliningAxisType'])
    return deform_r(sp, inst, r, n1)


def inverse_to_model(inst, r):
    PA = np.array(inst['prefabAxisRowMajor']).reshape(3, 3)
    q = r @ np.linalg.inv(axis_matrix(inst['spliningAxisType']))
    return ((q - np.array(inst['prefabOrigin'])) / inst['prefabScale']) @ np.linalg.inv(PA)


def box_stations(inst, P, mode='rule'):
    r = to_r(inst, P)
    if mode == 'verts':
        return r
    lo, hi = r.min(0), r.max(0)
    nseg = int(inst['segmentEnd'] - inst['segmentBegin'])
    n = 1 if mode == 'corners' else max(4, 2 * nseg)
    xs = np.linspace(lo[0], hi[0], n + 1)
    return np.array([(x, a, c) for x in xs for a in (lo[1], hi[1]) for c in (lo[2], hi[2])])


_models = {}


def load_model(models_dir, name):
    if name in _models:
        return _models[name]
    import castref
    meshes, _ = castref.load_meshes(os.path.join(models_dir, name, name + '.cast'))
    P = np.concatenate([np.array(m.positions, dtype=np.float64) for m in meshes]) / 2.54
    N = np.concatenate([np.array(m.normals, dtype=np.float64) if m.normals else np.zeros((len(m.positions), 3)) for m in meshes])
    _models[name] = (P, N)
    return _models[name]


def row_bounds(row):
    return (np.array([row['BoundsMin'][c] for c in 'XYZ']), np.array([row['BoundsMax'][c] for c in 'XYZ']))


def aabb_error(row, w):
    gmin, gmax = row_bounds(row)
    return max(np.abs(w.min(0) - gmin).max(), np.abs(w.max(0) - gmax).max())


def compare(args):
    sp = Splines(args.splines)
    rows = json.load(open(args.spline_rows))
    if args.only_model:
        rows = [r for r in rows if r['Name'] == args.only_model]
    if args.rows:
        rows = rows[:args.rows]
    tols = sorted({0.001, 0.01, 0.1, 0.5, 1.0, 2.0, 5.0, args.tol})
    errs, info, skipped = [], [], 0
    for row in rows:
        inst = sp.inst.get(row['SplineInstanceIndex'])
        name = row['Name']
        if inst is None or not os.path.exists(os.path.join(args.models, name, name + '.cast')):
            skipped += 1
            continue
        P, _N = load_model(args.models, name)
        w = deform_r(sp, inst, box_stations(inst, P, args.bounds))
        errs.append(aabb_error(row, w))
        info.append((row['SplineInstanceIndex'], name, int(inst['spliningAxisType']), int(inst['segmentEnd'] - inst['segmentBegin'])))
    errs = np.array(errs)
    n = len(errs)
    print('bounds mode %s: rows compared %d (skipped %d)' % (args.bounds, n, skipped))
    for t in tols:
        mark = '  <== --tol' if t == args.tol else ''
        print('  max |game - mine| over the 6 AABB faces <= %-6g in : %5d / %d  (%.2f%%)%s' % (t, (errs <= t).sum(), n, 100.0 * (errs <= t).sum() / max(n, 1), mark))
    print('  median %.5f in, p99 %.4f in, max %.3f in' % (np.median(errs), np.percentile(errs, 99), errs.max()))
    print('per spliningAxisType (within --tol / rows, median error):')
    for ax in range(6):
        sel = np.array([i[2] == ax for i in info])
        if sel.any():
            print('  type %d: %4d / %4d   median %.5f' % (ax, (errs[sel] <= args.tol).sum(), sel.sum(), np.median(errs[sel])))
    order = np.argsort(-errs)[:8]
    print('worst rows:')
    for j in order:
        print('  err %.3f  instance %d  %s  axisType %d  segments %d' % ((errs[j],) + info[j]))
    return float((errs <= args.tol).mean())


def one(args):
    sp = Splines(args.splines)
    row = next(r for r in json.load(open(args.spline_rows)) if r['SplineInstanceIndex'] == args.index)
    inst = sp.inst[args.index]
    P, _N = load_model(args.models, row['Name'])
    w = deform_r(sp, inst, box_stations(inst, P, args.bounds))
    gmin, gmax = row_bounds(row)
    print('model %s  verts %d  axisType %d  segments %d..%d' % (row['Name'], len(P), inst['spliningAxisType'], inst['segmentBegin'], inst['segmentEnd']))
    print('mine (%s)  min %s  max %s' % (args.bounds, np.round(w.min(0), 4), np.round(w.max(0), 4)))
    print('game          min %s  max %s' % (np.round(gmin, 4), np.round(gmax, 4)))
    print('error %.5f in' % aabb_error(row, w))


def extract_vs(args):
    import ffread
    st = ffread.Stream(os.path.join(ffread.ZONE, REF_ZONE))
    os.makedirs(args.out, exist_ok=True)
    found = None
    for ci, (raw0, rs, _pos, _cs) in enumerate(st.index):
        c = st.chunk(ci)
        for m in re.finditer(b'DXBC', c):
            off = raw0 + m.start()
            ver, total = struct.unpack_from('<II', st.read(off, 32), 20)
            if ver != 1 or not (64 < total < (1 << 21)):
                continue
            blob = st.read(off, total)
            nparts = struct.unpack_from('<I', blob, 28)[0]
            for i in range(min(nparts, 32)):
                po = struct.unpack_from('<I', blob, 32 + 4 * i)[0]
                if blob[po:po + 4] == b'HASH' and blob[po + 12:po + 28] == REF_HASH:
                    found = (off, blob)
        if found:
            break
    if not found:
        raise SystemExit('reference shader not found in ' + REF_ZONE)
    fn = os.path.join(args.out, 'vs_%s.dxil' % REF_HASH.hex()[:8])
    open(fn, 'wb').write(found[1])
    txt = fn[:-5] + '.txt'
    open(txt, 'wb').write(subprocess.run([DXC, '-dumpbin', fn], capture_output=True).stdout)
    print('stream offset 0x%x, %d bytes -> %s and %s' % (found[0], len(found[1]), fn, txt))


class VsText:

    def __init__(self, text):
        self.text = text
        self.sig_in = self._sig('Input')
        self.sig_out = self._sig('Output')
        i = text.find('; Resource Bindings:')
        self.res = {}
        for ln in text[i:text.find('; ViewId state:', i)].splitlines():
            m = re.match(r';\s*(\S+)\s+(sampler|texture|cbuffer|UAV)\s+\S+\s+\S+\s+([TSC]B?|U)(\d+)\s', ln)
            if m:
                self.res[(m.group(3)[0], int(m.group(4)))] = m.group(1)
        i = text.find('define void @vs_main')
        body = text[i:text.find('\n}\n', i)]
        self.blocks, cur = {0: []}, 0
        for ln in body.splitlines()[1:]:
            m = re.match(r'; <label>:(\d+)', ln)
            if m:
                cur = int(m.group(1))
                self.blocks[cur] = []
            elif ln.strip() and not ln.strip().startswith(';'):
                self.blocks[cur].append(ln.split('  ; ')[0].strip())

    def _sig(self, title):
        i = self.text.find('; %s signature:' % title)
        rows = []
        for ln in self.text[i:self.text.find(';\n;\n', i + 5)].splitlines():
            m = re.match(r';\s*(\w+)\s+(\d+)\s+(\w+)\s+(\d+)\s+(\w+)\s+(\w+)', ln)
            if m and m.group(1) != 'Name':
                rows.append((m.group(1), int(m.group(2))))
        return rows

    def run(self, inputs, bufs, cbufs):
        vals, outs = {}, {}
        M32 = 0xFFFFFFFF

        def val(tok):
            tok = tok.strip().split(' ')[-1]
            if tok.startswith('%'):
                return vals[int(tok[1:])]
            if tok in ('true', 'false'):
                return int(tok == 'true')
            if tok in ('undef', 'poison'):
                return 0
            if tok.startswith('0x'):
                return struct.unpack('>d', bytes.fromhex(tok[2:].zfill(16)))[0]
            return int(tok) if re.fullmatch(r'-?\d+', tok) else float(tok)

        label, prev = 0, None
        while True:
            nxt = None
            for s in self.blocks[label]:
                m = re.match(r'%(\d+) = (.*)$', s)
                dst, e = (int(m.group(1)), m.group(2)) if m else (None, s)
                if e.startswith('phi '):
                    inc = {int(a.group(2)): a.group(1) for a in re.finditer(r'\[\s*([^,\]]+),\s*%(\d+)\s*\]', e)}
                    vals[dst] = val(inc[prev])
                elif e.startswith('br '):
                    mm = re.match(r'br i1 %(\d+), label %(\d+), label %(\d+)', e)
                    nxt = (int(mm.group(2)) if vals[int(mm.group(1))] else int(mm.group(3))) if mm else int(re.match(r'br label %(\d+)', e).group(1))
                    break
                elif e.startswith('ret'):
                    return outs
                else:
                    self._exec(dst, e, vals, outs, val, inputs, bufs, cbufs, M32)
            prev, label = label, nxt

    def _exec(self, dst, e, vals, outs, val, inputs, bufs, cbufs, M32):
        m = re.match(r'call (\S+) @dx\.op\.(\w+)(?:\.(\w+))?\((.*)\)$', e)
        if m:
            _rty, op, ty, args = m.groups()
            a = [x.strip() for x in args.split(',')]
            if op == 'createHandle':
                vals[dst] = ('H', {0: 'T', 1: 'U', 2: 'C', 3: 'S'}[int(a[1].split()[1])], int(a[2].split()[1]))
            elif op == 'loadInput':
                nm, ix = self.sig_in[int(a[1].split()[1])]
                vals[dst] = inputs.get((nm, ix, int(a[3].split()[1])), 0)
            elif op == 'bufferLoad':
                h = vals[int(a[1].split('%')[-1])]
                fn = bufs.get(self.res[(h[1], h[2])])
                vals[dst] = ('RR', fn(val(a[2]), val(a[3]), 'f' if ty == 'f32' else 'i', 4) if fn else [0] * 4)
            elif op == 'cbufferLoadLegacy':
                h = vals[int(a[1].split('%')[-1])]
                fn = cbufs.get(self.res[(h[1], h[2])])
                vals[dst] = ('RR', fn(val(a[2])) if fn else [0.0] * 4)
            elif op == 'storeOutput':
                outs[(val(a[1]), val(a[3]))] = val(a[4])
            elif op == 'tertiary':
                assert val(a[0]) == 46
                vals[dst] = val(a[1]) * val(a[2]) + val(a[3])
            elif op == 'binary':
                vals[dst] = {35: max, 36: min}[val(a[0])](val(a[1]), val(a[2]))
            elif op == 'unary':
                f = {12: math.cos, 13: math.sin, 24: math.sqrt, 25: lambda v: 1.0 / math.sqrt(v)}[val(a[0])]
                vals[dst] = f(val(a[1]))
            elif op == 'dot3':
                assert val(a[0]) == 55
                x = [val(t) for t in a[1:]]
                vals[dst] = x[0] * x[3] + x[1] * x[4] + x[2] * x[5]
            else:
                raise NotImplementedError(op)
            return
        m = re.match(r'extractvalue \S+ %(\d+), (\d+)', e)
        if m:
            vals[dst] = vals[int(m.group(1))][1][int(m.group(2))]
            return
        m = re.match(r'(fadd|fsub|fmul|fdiv)(?: fast)? float (\S+), (\S+)', e)
        if m:
            op, x, y = m.group(1), val(m.group(2)), val(m.group(3))
            vals[dst] = x + y if op == 'fadd' else x - y if op == 'fsub' else x * y if op == 'fmul' else x / y
            return
        m = re.match(r'(add|and) i32 (\S+), (\S+)', e)
        if m:
            x, y = val(m.group(2)), val(m.group(3))
            vals[dst] = ((x + y) & M32) if m.group(1) == 'add' else (x & y & M32)
            return
        m = re.match(r'icmp (eq|ult) i32 (\S+), (\S+)', e)
        if m:
            x, y = val(m.group(2)) & M32, val(m.group(3)) & M32
            vals[dst] = int(x == y) if m.group(1) == 'eq' else int(x < y)
            return
        m = re.match(r'fcmp(?: fast)? (ogt|ole|ugt) float (\S+), (\S+)', e)
        if m:
            x, y = val(m.group(2)), val(m.group(3))
            vals[dst] = int({'ogt': x > y, 'ole': x <= y, 'ugt': x > y or x != x or y != y}[m.group(1)])
            return
        m = re.match(r'select i1 (\S+), \S+ (\S+), \S+ (\S+)', e)
        if m:
            vals[dst] = val(m.group(2)) if val(m.group(1)) else val(m.group(3))
            return
        raise NotImplementedError(e)


def pack_instance(i):
    f = lambda *v: struct.pack('<%df' % len(v), *v)
    return (f(i['modelXExtent'], i['instanceLength'], *i['modelSplineOrigin'], i['distFromStartNode'], i['modelScale'],
              i['upDownOffset'], i['leftRightOffset'])
            + struct.pack('<III', int(i['segmentBegin']), int(i['segmentEnd']), int(i['spliningAxisType']))
            + f(i['prefabScale'], *i['prefabOrigin'], *i['prefabAxisRowMajor']))


def pack_segment(sp, k):
    f = lambda *v: struct.pack('<%df' % len(v), *v)
    return f(sp.seg_dist[k], sp.seg_len[k], *sp.bez[k].ravel(), *sp.der[k].ravel(), *sp.ent2al[k].ravel(),
             *sp.m2w[k].ravel(), *sp.m2w_o[k], *sp.bank[k])


def selftest(args):
    sh = VsText(open(args.vs_text, errors='replace').read())
    sp = Splines(args.splines)
    ib = {idx: pack_instance(i) for idx, i in sp.inst.items()}
    sb = [pack_segment(sp, k) for k in range(sp.nseg)]
    assert all(len(b) == 100 for b in ib.values()) and all(len(b) == 192 for b in sb)
    cur = {}

    def words(blob_of, kind, off, n):
        b = blob_of
        return [struct.unpack_from('<I' if kind == 'i' else '<f', b, off + 4 * j)[0] if off + 4 * j + 4 <= len(b) else 0 for j in range(n)]

    bufs = {
        'g_IndirectInstanceAndMaterialIds': lambda idx, off, kind, n: words(struct.pack('<II', 0, 7), kind, off, n),
        'modelInstanceBuffer': lambda idx, off, kind, n: words(struct.pack('<9I', 0, 0, 0, 0, 0, 0, 0, cur['inst'], 0), kind, off, n),
        'boneMatrixBuffer': lambda idx, off, kind, n: words(struct.pack('<12f', 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0), kind, off, n),
        'splinedModelInstanceBuffer': lambda idx, off, kind, n: words(ib[idx], kind, off, n),
        'splineSegmentBuffer': lambda idx, off, kind, n: words(sb[idx], kind, off, n),
    }
    eye = [[1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, 0], [0, 0, 0, 1]]
    cbufs = {'PerSceneConsts': lambda reg: eye[reg - 8] if 8 <= reg <= 11 else [0.0] * 4}
    pos_id = sh.sig_out.index(('OFFPOSITION', 0))
    nrm_id = sh.sig_out.index(('TEXCOORD', 1))
    picks, seen = [], set()
    for idx, i in sorted(sp.inst.items()):
        key = (i['spliningAxisType'], int(i['segmentEnd'] - i['segmentBegin']))
        if key not in seen:
            seen.add(key)
            picks.append(idx)
    rng = np.random.default_rng(1234)
    worst_p = worst_n = 0.0
    for idx in picks:
        inst = sp.inst[idx]
        cur['inst'] = idx
        sc = inst['modelScale']
        x0, x1 = inst['modelSplineOrigin'][0] / sc, (inst['modelSplineOrigin'][0] + inst['modelXExtent']) / sc
        n = args.verts
        r = np.stack([x0 - 0.25 * (x1 - x0) + rng.random(n) * 1.5 * (x1 - x0), rng.uniform(-30, 30, n), rng.uniform(-30, 30, n)], 1)
        pts = inverse_to_model(inst, r)
        nr = rng.normal(size=(n, 3))
        nr /= np.linalg.norm(nr, axis=1, keepdims=True)
        w, wn = deform(sp, inst, pts, nr)
        ep = en = 0.0
        for v in range(n):
            enc = (nr[v] - NORMAL_BIAS) / NORMAL_SCALE
            inp = {('POSITION', 0, c): float(pts[v, c]) for c in range(3)}
            inp.update({('NORMAL', 0, c): float(enc[c]) for c in range(3)})
            out = sh.run(inp, bufs, cbufs)
            ep = max(ep, max(abs(out[(pos_id, c)] - w[v, c]) for c in range(3)))
            en = max(en, max(abs(out[(nrm_id, c)] - wn[v, c]) for c in range(3)))
        worst_p, worst_n = max(worst_p, ep), max(worst_n, en)
        print('instance %5d  axisType %d  segments %d   max |shader - python|: position %.2e  normal %.2e' % (
            idx, inst['spliningAxisType'], inst['segmentEnd'] - inst['segmentBegin'], ep, en))
    print('worst over %d instances x %d vertices: position %.2e  normal %.2e  (float64, so 1e-9 would already be a failure)' % (len(picks), args.verts, worst_p, worst_n))
    return worst_p < 1e-9 and worst_n < 1e-9


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('cmd', choices=['compare', 'one', 'extract-vs', 'selftest'])
    ap.add_argument('index', nargs='?', type=int)
    ap.add_argument('--splines', default=DEF_SPLINES)
    ap.add_argument('--spline-rows', default=DEF_ROWS)
    ap.add_argument('--models', default=DEF_MODELS)
    ap.add_argument('--rows', type=int, default=0)
    ap.add_argument('--only-model')
    ap.add_argument('--bounds', choices=['rule', 'corners', 'verts'], default='rule')
    ap.add_argument('--tol', type=float, default=0.1, help='inches; pass = all six AABB faces within tol of the game')
    ap.add_argument('--out', default='.')
    ap.add_argument('--vs-text')
    ap.add_argument('--verts', type=int, default=40)
    args = ap.parse_args()
    if args.cmd == 'compare':
        compare(args)
    elif args.cmd == 'one':
        one(args)
    elif args.cmd == 'extract-vs':
        extract_vs(args)
    else:
        sys.exit(0 if selftest(args) else 1)


if __name__ == '__main__':
    main()
