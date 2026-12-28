#!/usr/bin/env python
"Cold War (T9) xcollision decoder: per-model collision payload -> model-local triangles."
import argparse
import json
import os
import struct
import sys
from dataclasses import dataclass, field

import numpy as np

NT84 = r'E:\Tools\Tools\Greyhound-kxboo\exports\nuketown84'
DEFAULT_DIAG = NT84 + r'\collision\black_ops_cw\brushes\.pending_165235968\diagnostics'
DEFAULT_GT = NT84 + r'\collision\models.bin'

MASK60 = (1 << 60) - 1

BLOCK_HEADER = 0x100
CONTAINER_OFF = 0x108
CONTAINER_SIZE = 40
SHAPE_SIZE = 80
ITEM_SIZE = 24
BRUSH_SIZE = 184
HULL_PART_SIZE = 28

SHAPE_SOURCE, HULL_SOURCE = 0, 1


class PayloadError(ValueError):
    pass


def align(x, a):
    return (x + a - 1) & ~(a - 1)


def fnv1a64(data, basis=0xcbf29ce484222325):
    h = basis
    for ch in data:
        h ^= ch
        h = (h * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return h


def name_hash60(name):
    return fnv1a64(name.lower().encode()) & MASK60


@dataclass
class XCollisionRecord:
    name_hash: int
    xskeleton: int
    streamkey: int
    container: int
    count20: int
    physpreset: int
    triggeractions: int
    physconstraints: int
    mins: tuple
    maxs: tuple
    flags58: int

    @property
    def brush_trace(self):
        return bool(self.flags58 >> 58 & 1)

    @property
    def hash60(self):
        return self.name_hash & MASK60


def parse_record(b):
    if len(b) < 96:
        raise PayloadError('record too short')
    q = struct.unpack_from('<4Q', b, 0)
    count20, = struct.unpack_from('<I', b, 0x20)
    p28, p30, p38 = struct.unpack_from('<3Q', b, 0x28)
    mins = struct.unpack_from('<3f', b, 0x40)
    maxs = struct.unpack_from('<3f', b, 0x4C)
    f58, = struct.unpack_from('<Q', b, 0x58)
    return XCollisionRecord(q[0], q[1], q[2], q[3], count20, p28, p30, p38, mins, maxs, f58)


@dataclass
class StreamKey:
    key: int
    data_ptr: int
    size: int
    flags: int


def parse_streamkey(b):
    key, = struct.unpack_from('<Q', b, 0)
    ptr, = struct.unpack_from('<Q', b, 0x20)
    size, = struct.unpack_from('<I', b, 0x30)
    return StreamKey(key, ptr, size, b[0x37])


@dataclass
class Shape:
    index: int
    hdr_off: int
    bvh_bytes: int
    bone: int
    n_batches: int
    n8: int
    n16: int
    mins: tuple
    maxs: tuple
    contents: int
    surface: int
    o8: int = 0
    o16: int = 0
    o_batch: int = 0
    o_bvh: int = 0


@dataclass
class HullPart:
    k: int
    verts_first: int
    verts_count: int
    plane_first: int
    plane_count: int
    face_first: int
    face_count: int
    mins: tuple
    maxs: tuple
    mask: int


@dataclass
class Brush:
    off: int
    aabb: tuple
    n_planes: int
    n_verts: int
    n_parts: int
    mask24: int
    n40: int
    n44: int
    n48: int
    mask34: int
    n56: int
    mask3c: int
    n96: int
    n160: int
    o_planes: int = 0
    o_verts: int = 0
    o_p68: int = 0
    o_p70: int = 0
    o_p78: int = 0
    o_packed: int = 0
    o_parts: int = 0
    o_prim56: int = 0
    table_B: int = 0
    table_B_n: int = 0
    table_B_rows: int = 0


@dataclass
class Payload:
    buf: bytes
    data_len: int
    gate_u32: int
    gate_f32: float
    bone_table: bytes
    shapes: list
    items: int
    brushes: list
    end: int

    def check(self):
        errs = []
        if self.data_len + BLOCK_HEADER != len(self.buf):
            errs.append('length field != allocation size - 0x100')
        if any(self.buf[8:BLOCK_HEADER]):
            errs.append('non-zero bytes in header padding')
        if align(self.end, 4) != len(self.buf):
            errs.append('layout end %#x does not close the allocation %#x' % (self.end, len(self.buf)))
        return errs


def parse_payload(buf):
    if len(buf) < CONTAINER_OFF + CONTAINER_SIZE:
        raise PayloadError('payload too short')
    data_len, = struct.unpack_from('<Q', buf, 0)
    gate_u32, gate_f32 = struct.unpack_from('<If', buf, CONTAINER_OFF + 0x18)
    tbl_len, n_shapes, n_items = struct.unpack_from('<HHB', buf, CONTAINER_OFF + 0x20)
    off = CONTAINER_OFF + CONTAINER_SIZE
    bone_table = bytes(buf[off:off + tbl_len])
    off += tbl_len
    shapes = []
    if n_shapes:
        off = align(off, 8)
        hdr0 = off
        off += SHAPE_SIZE * n_shapes
        for s in range(n_shapes):
            ho = hdr0 + SHAPE_SIZE * s
            if ho + SHAPE_SIZE > len(buf):
                raise PayloadError('shape header outside block')
            bvh, bone, nb, n8, n16 = struct.unpack_from('<IHHHH', buf, ho + 0x20)
            mins = struct.unpack_from('<3f', buf, ho + 0x2C)
            maxs = struct.unpack_from('<3f', buf, ho + 0x38)
            contents, surface = struct.unpack_from('<II', buf, ho + 0x44)
            sh = Shape(s, ho, bvh, bone, nb, n8, n16, mins, maxs, contents, surface)
            sh.o8 = off
            off += 3 * n8
            off = align(off, 2)
            sh.o16 = off
            off += 6 * n16
            off = align(off, 4)
            sh.o_batch = off
            off += 4 * nb
            sh.o_bvh = off
            off += bvh
            shapes.append(sh)
    brushes = []
    if n_items:
        off = align(off, 8)
        items_off = off
        off += ITEM_SIZE * n_items
        for k in range(n_items):
            p0, p1, _x = struct.unpack_from('<3Q', buf, items_off + ITEM_SIZE * k)
            if not p0 and not p1:
                continue
            br = None
            if p0:
                off = align(off, 8)
                br = _parse_brush(buf, off)
                off += BRUSH_SIZE
                off = _lay_brush_arrays(br, off)
            if p1:
                off = align(off, 8)
                if br is None:
                    raise PayloadError('table B without brush')
                br.table_B = off
                br.table_B_n, _n28 = struct.unpack_from('<II', buf, off + 24)
                off += 32
                if br.table_B_n:
                    off = align(off, 4)
                    br.table_B_rows = off
                    off += 8 * br.table_B_n
            if br is not None:
                brushes.append(br)
    if off > len(buf):
        raise PayloadError('layout runs past the allocation (%#x > %#x)' % (off, len(buf)))
    return Payload(buf, data_len, gate_u32, gate_f32, bone_table, shapes, n_items, brushes, off)


def _parse_brush(buf, off):
    aabb = struct.unpack_from('<6f', buf, off)
    u = struct.unpack_from('<46I', buf, off)
    return Brush(off, aabb, n_planes=u[6], n_verts=u[7], n_parts=u[8], mask24=u[9], n40=u[10], n44=u[11], n48=u[12],
                 mask34=u[13], n56=u[14], mask3c=u[15], n96=u[24], n160=u[40])


def _lay_brush_arrays(br, off):
    n24, n28, n32 = br.n_planes, br.n_verts, br.n_parts
    if n24:
        off = align(off, 4); br.o_planes = off; off += 16 * n24
    if n28:
        off = align(off, 4); br.o_verts = off; off += 12 * n28
    if n32:
        off = align(off, 4); br.o_p68 = off; off += 4 * n32
        off = align(off, 4); br.o_p70 = off; off += 4 * n32
        off = align(off, 4); br.o_p78 = off; off += 4 * n32
    words = (n24 + 6 * n32 + 5) // 6
    if words:
        off = align(off, 8); br.o_packed = off; off += 8 * words
    if n32:
        off = align(off, 4); br.o_parts = off; off += HULL_PART_SIZE * n32
    if br.n96:
        off += br.n96
    if br.n40:
        off = align(off, 4); off += 12 * br.n40
    if br.n44:
        off += br.n44
    if br.n48:
        off = align(off, 8); off += 32 * br.n48
    if br.n160:
        off += br.n160
    if br.n56:
        off = align(off, 4); br.o_prim56 = off; off += 44 * br.n56
    return off


def shape_scale(sh):
    mins = np.array(sh.mins, dtype=np.float32)
    maxs = np.array(sh.maxs, dtype=np.float32)
    return mins, (np.maximum(maxs - mins, np.float32(8191.0)) / np.float32(65535.0)).astype(np.float32)


def batch_words(buf, sh):
    return struct.unpack_from('<%dI' % sh.n_batches, buf, sh.o_batch)


def decode_batch(word, blk8, blk16, mins, scale):
    is8 = word >> 31
    strip = (word >> 30) & 1
    n = ((word >> 26) & 15) + 1
    idx = word & 0x3FFF
    nv = n + 2 if strip else 3 * n
    blk = blk8 if is8 else blk16
    raw = blk[idx * 3: idx * 3 + nv * 3].astype(np.int64)
    if len(raw) != nv * 3:
        raise PayloadError('batch runs past its coordinate block')
    if strip:
        v = np.stack([raw[:nv], raw[nv:2 * nv], raw[2 * nv:]], 1)
    else:
        a = raw.reshape(9, n)
        v = np.stack([a[0:3].T, a[3:6].T, a[6:9].T], 1).reshape(3 * n, 3)
    if is8:
        nib = np.array([(word >> 14) & 15, (word >> 18) & 15, (word >> 22) & 15], dtype=np.int64)
        v = v + nib * 256
    p = mins + v.astype(np.float32) * scale
    if strip:
        i = np.arange(n)
        odd = (i & 1) == 1
        a0 = np.where(odd, i + 1, i)
        a1 = np.where(odd, i, i + 1)
        return np.stack([p[a0], p[a1], p[i + 2]], 1)
    return p.reshape(n, 3, 3)


def decode_shape(buf, sh):
    mins, scale = shape_scale(sh)
    blk16 = np.frombuffer(buf, dtype='<u2', count=sh.n16 * 3, offset=sh.o16) if sh.n16 else np.zeros(0, np.uint16)
    blk8 = np.frombuffer(buf, dtype='u1', count=sh.n8 * 3, offset=sh.o8) if sh.n8 else np.zeros(0, np.uint8)
    out = [decode_batch(w, blk8, blk16, mins, scale) for w in batch_words(buf, sh)]
    return np.concatenate(out).astype(np.float32) if out else np.zeros((0, 3, 3), np.float32)


def walk_bvh(buf, sh):
    base, size = sh.o_bvh, sh.bvh_bytes
    stack, seen = [0], set()
    while stack:
        off = stack.pop()
        if off in seen:
            continue
        seen.add(off)
        if off >= size:
            raise PayloadError('BVH node outside block')
        h = buf[base + off]
        n = ((h >> 4) & 7) + 1
        wc = h & 3
        if wc == 3:
            raise PayloadError('bad BVH width code')
        w = 1 << wc
        if h & 0x80:
            first = int.from_bytes(buf[base + off + 1: base + off + 1 + w], 'little')
            yield first, n, base + off + 1 + w
        else:
            for k in range(n):
                r = int.from_bytes(buf[base + off + 1 + k * w: base + off + 1 + (k + 1) * w], 'little')
                stack.append(off + (r << ((h >> 2) & 3)))


def verify_bvh(buf, sh):
    got = sorted(i for first, n, _ in walk_bvh(buf, sh) for i in range(first, first + n))
    return got == list(range(sh.n_batches))


PLANE_EPS = 0.02


def hull_parts(buf, br):
    n32 = br.n_parts
    if not n32:
        return []
    p68 = struct.unpack_from('<%dI' % n32, buf, br.o_p68)
    p70 = struct.unpack_from('<%dI' % n32, buf, br.o_p70)
    p78 = struct.unpack_from('<%dI' % n32, buf, br.o_p78)
    order = sorted(range(n32), key=lambda k: p70[k] & 0xFFFFFF)
    parts = [None] * n32
    for r, k in enumerate(order):
        nxt = order[r + 1] if r + 1 < n32 else None
        pl1 = p68[nxt] if nxt is not None else br.n_planes
        f1 = p78[nxt] if nxt is not None else br.n_planes + 6 * n32
        rec = struct.unpack_from('<6fI', buf, br.o_parts + HULL_PART_SIZE * k)
        parts[k] = HullPart(k, p70[k] & 0xFFFFFF, p70[k] >> 24, p68[k], pl1 - p68[k], p78[k], f1 - p78[k],
                            rec[:3], rec[3:6], rec[6])
    return parts


def part_triangles(buf, br, part, eps=PLANE_EPS):
    verts = np.frombuffer(buf, '<f4', count=3 * br.n_verts, offset=br.o_verts).reshape(br.n_verts, 3)
    V = verts[part.verts_first: part.verts_first + part.verts_count].astype(np.float64)
    planes = []
    mn, mx = np.array(part.mins, np.float64), np.array(part.maxs, np.float64)
    for ax in range(3):
        n = np.zeros(3); n[ax] = -1; planes.append((n, -mn[ax]))
        n = np.zeros(3); n[ax] = 1; planes.append((n, mx[ax]))
    if part.plane_count:
        pl = np.frombuffer(buf, '<f4', count=4 * br.n_planes, offset=br.o_planes).reshape(br.n_planes, 4)
        for q in pl[part.plane_first: part.plane_first + part.plane_count]:
            planes.append((q[:3].astype(np.float64), float(q[3])))
    tris = []
    for n, d in planes:
        idx = np.nonzero(np.abs(V @ n - d) < eps)[0]
        if len(idx) < 3:
            continue
        P = V[idx]
        cen = P.mean(0)
        a = P[0] - cen
        if np.linalg.norm(a) < 1e-9:
            a = P[1] - cen
        a /= np.linalg.norm(a)
        b = np.cross(n, a)
        P = P[np.argsort(np.arctan2((P - cen) @ b, (P - cen) @ a))]
        for t in range(1, len(P) - 1):
            tris.append((P[0], P[t], P[t + 1]))
    return np.array(tris, np.float32).reshape(-1, 3, 3)


def decode_hull(buf, br):
    out = []
    for part in hull_parts(buf, br):
        out.append((part, part_triangles(buf, br, part)))
    return out


@dataclass
class Decoded:
    tris: np.ndarray
    source: np.ndarray
    contents: np.ndarray
    surface: np.ndarray
    bone: np.ndarray
    n_shape_tris: int = 0

    def bounds(self):
        if not len(self.tris):
            return np.zeros(3), np.zeros(3)
        v = self.tris.reshape(-1, 3)
        return v.min(0), v.max(0)


def decode_payload(buf, pl=None):
    pl = pl or parse_payload(buf)
    tris, src, con, sur, bone = [], [], [], [], []
    for sh in pl.shapes:
        t = decode_shape(buf, sh)
        tris.append(t)
        k = len(t)
        src.append(np.full(k, SHAPE_SOURCE, np.uint8))
        con.append(np.full(k, sh.contents, np.uint32))
        sur.append(np.full(k, sh.surface, np.uint32))
        bone.append(np.full(k, sh.bone, np.uint16))
    ns = sum(len(t) for t in tris)
    for br in pl.brushes:
        for part, t in decode_hull(buf, br):
            tris.append(t)
            k = len(t)
            src.append(np.full(k, HULL_SOURCE, np.uint8))
            con.append(np.full(k, part.mask, np.uint32))
            sur.append(np.zeros(k, np.uint32))
            bone.append(np.zeros(k, np.uint16))
    if not tris:
        z = np.zeros(0)
        return Decoded(np.zeros((0, 3, 3), np.float32), z.astype(np.uint8), z.astype(np.uint32), z.astype(np.uint32), z.astype(np.uint16), 0)
    return Decoded(np.concatenate(tris).astype(np.float32), np.concatenate(src), np.concatenate(con),
                   np.concatenate(sur), np.concatenate(bone), ns)


def gt_category(source, contents):
    if source == SHAPE_SOURCE:
        return 3 if contents in (1, 16) else 0
    m = contents & 0xFFFFFF
    if m & 1:
        return 3
    return (1 if m & 0x80 else 0) | (2 if m & 0x10000 else 0)


def categories(dec):
    return np.array([gt_category(int(s), int(c)) for s, c in zip(dec.source, dec.contents)], np.uint8)


class CaptureDir:

    def __init__(self, diag=DEFAULT_DIAG):
        self.diag = diag
        with open(os.path.join(diag, 'evidence.json'), 'r') as f:
            self.storage = json.load(f)['storage']
        with open(os.path.join(diag, 'small_records.bin'), 'rb') as f:
            self.pack = f.read()

    def read(self, name):
        s = self.storage.get(name)
        if s is not None:
            return self.pack[s['offset']: s['offset'] + s['bytes']]
        p = os.path.join(self.diag, name.replace('/', os.sep))
        if os.path.exists(p):
            with open(p, 'rb') as f:
                return f.read()
        return None

    def indices(self):
        pre, suf = 'typed/clip_map/records/', '.bin'
        return sorted(int(k[len(pre):-len(suf)]) for k in self.storage if k.startswith(pre))

    def model(self, i):
        rec = self.read('typed/clip_map/records/%d.bin' % i)
        record = parse_record(rec)
        payload = self.read('typed/clip_map/payload/0x%X.bin' % record.name_hash)
        return record, payload


@dataclass
class WorldInstance:
    xcollision: int
    flags: int
    origin: tuple
    scale: float
    quat: tuple
    mins: tuple
    maxs: tuple
    name_hash: int
    model_index: int
    enabled: int


def parse_world_instance(b):
    xc, flags = struct.unpack_from('<QI', b, 0)
    origin = struct.unpack_from('<3f', b, 0x0C)
    scale, = struct.unpack_from('<f', b, 0x18)
    quat = struct.unpack_from('<4f', b, 0x1C)
    mins = struct.unpack_from('<3f', b, 0x2C)
    maxs = struct.unpack_from('<3f', b, 0x38)
    nh, = struct.unpack_from('<I', b, 0x44)
    mi, = struct.unpack_from('<H', b, 0x48)
    return WorldInstance(xc, flags, origin, scale, quat, mins, maxs, nh, mi, b[0x4A])


def quat_rotate(q, v):
    x, y, z, w = q
    vx, vy, vz = v
    tx = 2 * (y * vz - z * vy)
    ty = 2 * (z * vx - x * vz)
    tz = 2 * (x * vy - y * vx)
    return (vx + w * tx + (y * tz - z * ty), vy + w * ty + (z * tx - x * tz), vz + w * tz + (x * ty - y * tx))


class LiveReader:

    CLIP_MAP_POOL = 0x18
    XCOLLISION_POOL = 0x07
    CLIP_MODELS_OFF, CLIP_COUNT_OFF = 0x40, 0x1A8

    def __init__(self):
        sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir))
        import cw_mem
        self.game = cw_mem.Game()

    def record_pointers_from_clip_map(self):
        g = self.game
        p = g.pool(self.CLIP_MAP_POOL)
        if not p or p['item_size'] != 0x1D8:
            raise SystemExit('clip_map pool not where expected: %r' % (p,))
        slots = list(g.live_slots(p))
        if not slots:
            raise SystemExit('no clip_map loaded - load into the map first')
        clip = slots[0][1]
        table, count = g.u64(clip + self.CLIP_MODELS_OFF), g.u32(clip + self.CLIP_COUNT_OFF)
        raw = g.read(table, 8 * count)
        return list(struct.unpack('<%dQ' % count, raw))

    def record_pointers_from_pool(self):
        g = self.game
        p = g.pool(self.XCOLLISION_POOL)
        if not p or p['item_size'] != 0x60:
            raise SystemExit('xcollision pool not where expected: %r' % (p,))
        return [slot for _i, slot in g.live_slots(p)]

    WORLD_TABLE_RVA = 0x18FC7258

    def world_instances(self, limit=0):
        g = self.game
        p = g.pool(self.CLIP_MAP_POOL)
        slots = list(g.live_slots(p)) if p else []
        if not slots:
            raise SystemExit('no clip_map loaded')
        clip = slots[0][1]
        n_worlds = struct.unpack('<H', g.read(clip + 0x1CE, 2))[0]
        handles = struct.unpack('<%dI' % n_worlds, g.read(g.u64(clip + 0x10), 4 * n_worlds))
        out = []
        for h in handles:
            world = g.u64(g.base + self.WORLD_TABLE_RVA + 8 * (10 * h + 9))
            if not world:
                continue
            arr, count = g.u64(world + 0x28), g.u32(world + 0x30)
            for k in range(min(count, limit) if limit else count):
                out.append(parse_world_instance(g.read(arr + 80 * k, 80)))
        return out

    def model(self, record_ptr, max_size=64 << 20):
        g = self.game
        rb = g.read(record_ptr, 96)
        if not rb:
            return None, None
        record = parse_record(rb)
        if not g.readable(record.streamkey, 56):
            return record, None
        key = parse_streamkey(g.read(record.streamkey, 56))
        if not (0x100 < key.size <= max_size) or key.data_ptr % 256 or not g.readable(key.data_ptr, key.size):
            return record, None
        return record, g.read(key.data_ptr, key.size)


def load_models_bin(path):
    d = open(path, 'rb').read()
    magic, ver, cnt = struct.unpack_from('<4sII', d, 0)
    if magic != b'CWCM' or ver != 1:
        raise SystemExit('unexpected models.bin header')
    off, out = 12, {}
    for _ in range(cnt):
        nl, = struct.unpack_from('<H', d, off); off += 2
        name = d[off:off + nl].decode('utf-8', 'replace'); off += nl
        n, = struct.unpack_from('<I', d, off); off += 4
        t = np.frombuffer(d, '<f4', count=9 * n, offset=off).reshape(n, 3, 3); off += 36 * n
        c = np.frombuffer(d, 'u1', count=n, offset=off); off += n
        h = int(name[7:], 16) if name.startswith('xmodel_') else name_hash60(name)
        out[h] = (name, t, c)
    if off != len(d):
        raise SystemExit('models.bin trailing bytes')
    return out


def _tri_area(t):
    return 0.5 * np.linalg.norm(np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]), axis=1)


def _centroid_gap(P, T):
    best = np.full(len(P), 1e9)
    for a, b, c in T:
        ab, ac = b - a, c - a
        n = np.cross(ab, ac)
        nn = n @ n
        if nn < 1e-18:
            continue
        ap = P - a
        t = (ap @ n) / nn
        q = P - np.outer(t, n) - a
        d00, d01, d11 = ab @ ab, ab @ ac, ac @ ac
        d20, d21 = q @ ab, q @ ac
        den = d00 * d11 - d01 * d01
        v = (d11 * d20 - d01 * d21) / den
        w = (d00 * d21 - d01 * d20) / den
        inside = (v >= -1e-6) & (w >= -1e-6) & (1 - v - w >= -1e-6)
        best = np.minimum(best, np.where(inside, np.abs(t) * np.sqrt(nn), 1e9))
    return best


def compare_model(dec, gt_tris, gt_cats, sample=0, hull_tol=0.05):
    reasons, info = [], {}
    n = len(dec.tris)
    if n != len(gt_tris):
        return False, ['triangle count %d != %d' % (n, len(gt_tris))], info
    ns = dec.n_shape_tris
    if ns:
        err = float(np.abs(dec.tris[:ns].astype(np.float64) - gt_tris[:ns]).max())
        info['shape_max_err'] = err
        if err > 1e-4:
            reasons.append('shape triangle error %.3g' % err)
    H, G = dec.tris[ns:].astype(np.float64), np.asarray(gt_tris[ns:], np.float64)
    if len(H):
        a1, a2 = _tri_area(H).sum(), _tri_area(G).sum()
        info['hull_area'] = (float(a1), float(a2))
        if abs(a1 - a2) > 2e-3 * max(1.0, a2):
            reasons.append('hull area %.3f vs %.3f' % (a1, a2))
        u1 = np.unique(np.round(H.reshape(-1, 3), 3), axis=0)
        u2 = np.unique(np.round(G.reshape(-1, 3), 3), axis=0)
        if len(u1) != len(u2) or np.abs(u1 - u2).max() > 2e-3:
            reasons.append('hull vertex sets differ (%d vs %d)' % (len(u1), len(u2)))
        gap = _centroid_gap(H.mean(1), G)
        info['hull_centroid_gap'] = float(gap.max())
        if gap.max() > hull_tol:
            reasons.append('hull centroid %.3f off the reference surface' % gap.max())
    lo, hi = dec.bounds()
    glo, ghi = gt_tris.reshape(-1, 3).min(0), gt_tris.reshape(-1, 3).max(0)
    be = float(max(np.abs(lo - glo).max(), np.abs(hi - ghi).max()))
    info['bounds_err'] = be
    if be > 1e-3:
        reasons.append('bounds differ by %.3g' % be)
    cats = categories(dec)
    bad = int((cats != np.asarray(gt_cats)).sum())
    info['category_mismatch'] = bad
    if bad:
        reasons.append('%d category bytes differ' % bad)
    if sample:
        k = min(sample, ns)
        info['sample'] = [(dec.tris[i].tolist(), np.asarray(gt_tris[i]).tolist()) for i in range(k)]
    return not reasons, reasons, info


def describe(pl, rec=None):
    lines = []
    if rec:
        lines.append('record hash %#x count20 %d mins %s maxs %s flags58 %#x (brush_trace=%s)' %
                     (rec.name_hash, rec.count20, tuple(round(x, 3) for x in rec.mins),
                      tuple(round(x, 3) for x in rec.maxs), rec.flags58, rec.brush_trace))
    lines.append('payload len %#x  container gate %d / %.3f  bone table %d bytes  shapes %d  items %d  layout end %#x' %
                 (pl.data_len, pl.gate_u32, pl.gate_f32, len(pl.bone_table), len(pl.shapes), pl.items, pl.end))
    for s in pl.shapes:
        lines.append('  shape %d @%#x bone %d batches %d n8 %d n16 %d bvh %dB contents %#x surface %#x blocks8@%#x 16@%#x batch@%#x bvh@%#x' %
                     (s.index, s.hdr_off, s.bone, s.n_batches, s.n8, s.n16, s.bvh_bytes, s.contents, s.surface,
                      s.o8, s.o16, s.o_batch, s.o_bvh))
    for b in pl.brushes:
        lines.append('  brush @%#x planes %d verts %d parts %d mask24 %#x prim56 %d table_B_rows %d' %
                     (b.off, b.n_planes, b.n_verts, b.n_parts, b.mask24, b.n56, b.table_B_n))
        for p in hull_parts(pl.buf, b)[:4]:
            lines.append('     part %d verts %d+%d extra planes %d faces %d mask %#x' %
                         (p.k, p.verts_first, p.verts_count, p.plane_count, p.face_count, p.mask))
    return '\n'.join(lines)


def run_offline(args):
    cap = CaptureDir(args.diag)
    gt = load_models_bin(args.gt)
    idx = cap.indices()
    ok_models = 0
    tot_models = 0
    tot_tris = shape_tris = hull_tris = 0
    struct_bad = bvh_bad = 0
    bvh_shapes = 0
    fails = []
    sample_out = []
    for i in idx:
        rec, buf = cap.model(i)
        if buf is None:
            fails.append((i, '?', ['payload missing']))
            tot_models += 1
            continue
        if args.only and args.only.lower() not in format(rec.hash60, 'x'):
            g0 = gt.get(rec.hash60)
            if not (g0 and args.only.lower() in g0[0].lower()):
                continue
        tot_models += 1
        gname = gt.get(rec.hash60, ('<no reference>',))[0]
        try:
            pl = parse_payload(buf)
            errs = pl.check()
            if errs:
                struct_bad += 1
            for sh in pl.shapes:
                if sh.bvh_bytes:
                    bvh_shapes += 1
                    if not verify_bvh(buf, sh):
                        bvh_bad += 1
            dec = decode_payload(buf, pl)
        except PayloadError as e:
            fails.append((i, gname, ['decode error: %s' % e]))
            continue
        if args.dump and args.dump.lower() in gname.lower():
            print(describe(pl, rec))
        ref = gt.get(rec.hash60)
        if ref is None:
            fails.append((i, gname, ['no reference entry for hash %#x' % rec.hash60]))
            continue
        ok, reasons, info = compare_model(dec, ref[1], ref[2], sample=args.sample if len(sample_out) < 3 else 0)
        if args.verbose and 'sample' in info and info['sample']:
            sample_out.append((gname, info['sample']))
        tot_tris += len(dec.tris)
        shape_tris += dec.n_shape_tris
        hull_tris += len(dec.tris) - dec.n_shape_tris
        if ok and not errs:
            ok_models += 1
        else:
            fails.append((i, gname, reasons + errs))
        if args.limit and tot_models >= args.limit:
            break
    print('models decoded           : %d' % tot_models)
    print('triangles                : %d  (shape %d, hull %d)' % (tot_tris, shape_tris, hull_tris))
    print('structural checks failed : %d (length field, header padding, layout closes allocation)' % struct_bad)
    print('BVH shapes / leaf-coverage failures : %d / %d' % (bvh_shapes, bvh_bad))
    print('PASS %d / %d  (%.2f%%)  [count, bounds, shape triangles exact, hull surface, category byte]' %
          (ok_models, tot_models, 100.0 * ok_models / max(1, tot_models)))
    for i, name, why in fails[:30]:
        print('  FAIL model %d %s: %s' % (i, name, '; '.join(why)))
    for name, smp in sample_out:
        print('sample triangles (decoded vs reference) of', name)
        for a, b in smp:
            print('   ', [[round(x, 4) for x in v] for v in a])
            print('   ', [[round(x, 4) for x in v] for v in b])
    return 0 if ok_models == tot_models else 1


def run_live(args):
    gt = load_models_bin(args.gt)
    lr = LiveReader()
    if args.instances:
        inst = lr.world_instances(args.limit)
        print('world instances read:', len(inst))
        for k, w in enumerate(inst[:40]):
            rb = lr.game.read(w.xcollision, 96) if w.xcollision else None
            h = (struct.unpack_from('<Q', rb, 0)[0] & MASK60) if rb else 0
            print('%3d %-48s flags %#x origin %s quat %s scale %.4f aabb %s..%s hash %#x model_index %#x en %d' %
                  (k, gt.get(h, ('?',))[0][:48], w.flags, tuple(round(x, 2) for x in w.origin),
                   tuple(round(x, 3) for x in w.quat), w.scale, tuple(round(x, 1) for x in w.mins),
                   tuple(round(x, 1) for x in w.maxs), w.name_hash, w.model_index, w.enabled))
        return 0
    ptrs = lr.record_pointers_from_clip_map() if not args.pool else lr.record_pointers_from_pool()
    print('live records:', len(ptrs))
    ok = bad = miss = 0
    for p in ptrs[: args.limit or None]:
        rec, buf = lr.model(p)
        if buf is None:
            miss += 1
            continue
        try:
            dec = decode_payload(buf)
        except PayloadError:
            bad += 1
            continue
        ref = gt.get(rec.hash60)
        if ref is None:
            miss += 1
            continue
        good, why, _ = compare_model(dec, ref[1], ref[2])
        ok += good
        bad += (not good)
    print('live decode: %d match the reference, %d differ, %d unreadable / not in the reference' % (ok, bad, miss))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--diag', default=DEFAULT_DIAG, help='capture diagnostics directory (offline mode)')
    ap.add_argument('--gt', default=DEFAULT_GT, help='reference models.bin')
    ap.add_argument('--limit', type=int, default=0, help='stop after N models')
    ap.add_argument('--only', default='', help='only models whose name contains this text')
    ap.add_argument('--dump', default='', help='print the structure of models whose name contains this text')
    ap.add_argument('--verbose', action='store_true')
    ap.add_argument('--sample', type=int, default=3, help='triangles shown per sampled model with --verbose')
    ap.add_argument('--live', action='store_true', help='read the running game instead of the capture (UNTESTED)')
    ap.add_argument('--pool', action='store_true', help='with --live: enumerate pool 0x07 instead of the clip_map table')
    ap.add_argument('--instances', action='store_true', help='with --live: print the collision-world instance array (UNTESTED)')
    args = ap.parse_args(argv)
    return run_live(args) if args.live else run_offline(args)


if __name__ == '__main__':
    sys.exit(main())
