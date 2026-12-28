import math
import struct
import sys

MAGIC = b"MMB"
SUPPORTED_VERSIONS = (9, 10, 11, 12, 13)
DEFAULT_VERSION = 13
NO_PARENT = 0xFFFF

USAGE_POSITION = 0
USAGE_WEIGHTS = 2
USAGE_INDICES = 3
USAGE_NORMAL = 4
USAGE_TANGENT = 5
USAGE_TEXCOORD = 7
USAGE_COLOR = 8

FORMATS = {
    0x04: ("4B", 4, "un"),
    0x05: ("4f", 16, "f"),
    0x06: ("3f", 12, "f"),
    0x08: ("2f", 8, "f"),
    0x0A: ("4H", 8, "un"),
    0x0B: ("4h", 8, "sn"),
    0x0E: ("4B", 4, "un"),
    0x0F: ("4B", 4, "u"),
    0x11: ("2H", 4, "un"),
    0x12: ("2H", 4, "u"),
    0x13: ("2h", 4, "sn"),
    0x3C: ("4H", 8, "u"),
    0x3D: ("4b", 4, "sn"),
}
FMT_POS = 0x0B
FMT_SNORM8X4 = 0x3D
FMT_UV = 0x13

POS_SNORM = 32767.0


class MmbError(ValueError):
    pass


def _align_up(x, a):
    return x if a <= 1 else (x + a - 1) // a * a


def _f2u(f):
    return struct.unpack("<I", struct.pack("<f", f))[0]


def _u2f(u):
    return struct.unpack("<f", struct.pack("<I", u))[0]


class _Reader:
    def __init__(self, data):
        self.d = data
        self.p = 0

    def take(self, n):
        if n < 0 or self.p + n > len(self.d):
            raise MmbError("truncated at 0x%x (+%d)" % (self.p, n))
        v = self.d[self.p:self.p + n]
        self.p += n
        return v

    def u8(self):
        return self.take(1)[0]

    def u16(self):
        return struct.unpack("<H", self.take(2))[0]

    def u32(self):
        return struct.unpack("<I", self.take(4))[0]

    def f32(self):
        return struct.unpack("<f", self.take(4))[0]

    def f32x3(self):
        return struct.unpack("<3f", self.take(12))

    def pstr(self):
        return self.take(self.u16())


class _Writer:
    def __init__(self):
        self.b = bytearray()

    def u8(self, v):
        self.b += struct.pack("<B", v)

    def u16(self, v):
        self.b += struct.pack("<H", v)

    def u32(self, v):
        self.b += struct.pack("<I", v)

    def f32(self, v):
        self.b += struct.pack("<f", v)

    def f32x3(self, v):
        self.b += struct.pack("<3f", *v)

    def raw(self, v):
        self.b += v

    def pstr(self, s):
        self.u16(len(s))
        self.b += s


class Node:

    def __init__(self, name, matrix=None, parent=NO_PARENT):
        self.name = name if isinstance(name, bytes) else name.encode("utf-8")
        self.matrix = matrix if matrix is not None else struct.pack(
            "<16f", 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)
        self.parent = parent


class Element:

    def __init__(self, fmt, usage, sflags):
        self.fmt, self.usage, self.sflags = fmt, usage, sflags

    @property
    def stream(self):
        return self.sflags >> 7

    @property
    def index(self):
        return self.sflags & 0x7F

    def __repr__(self):
        return "Element(fmt=0x%x, usage=%d, stream=%d, index=%d)" % (self.fmt, self.usage, self.stream, self.index)


class Lod:

    def __init__(self):
        self.vcount = self.icount = 0
        self.idx_start = self.dest = self.s1_off = self.i_off = 0
        self.file_off = self.size = 0
        self.metric_bits = 0
        self.skip = 0
        self.blob = b""


class Mesh:
    def __init__(self, name):
        self.name = name if isinstance(name, bytes) else name.encode("utf-8")
        self.bmin = (0.0, 0.0, 0.0)
        self.bmax = (0.0, 0.0, 0.0)
        self.radius_origin = 0.0
        self.center = (0.0, 0.0, 0.0)
        self.radius_center = 0.0
        self.radius_xz = 0.0
        self.skip8 = 0
        self.flags = 4
        self.elements = []
        self.bonemap = []
        self.b13 = 0
        self.lod_select = 0xF0000000
        self.lods = []
        self.uv_density = []
        self.v118 = 0
        self.uv_scale_bits = []
        self.stride0 = 8
        self.stride1 = 12
        self.idx32 = 0
        self.vcount = 0
        self.icount = 0
        self.datasize = 0

    @property
    def isize(self):
        return 4 if self.idx32 else 2

    def layout(self):
        o = 0
        for lod in reversed(self.lods):
            lod.dest = o
            s1 = o + lod.vcount * self.stride0
            if self.stride1:
                s1 = _align_up(s1, self.stride1)
            idx = s1 + lod.vcount * self.stride1
            end = _align_up(idx + lod.icount * self.isize, self.stride0)
            lod.s1_off = s1
            lod.i_off = idx
            lod.idx_start = idx // self.isize
            lod.size = end - o
            o = end
        self.datasize = o
        self.vcount = sum(l.vcount for l in self.lods)
        self.icount = sum(l.icount for l in self.lods)

    def check_layout(self):
        saved = [(l.dest, l.s1_off, l.i_off, l.idx_start, l.size) for l in self.lods]
        sv = (self.datasize, self.vcount, self.icount)
        self.layout()
        bad = []
        for i, (l, s) in enumerate(zip(self.lods, saved)):
            if (l.dest, l.s1_off, l.i_off, l.idx_start, l.size) != s:
                bad.append((i, s, (l.dest, l.s1_off, l.i_off, l.idx_start, l.size)))
        if (self.datasize, self.vcount, self.icount) != sv:
            bad.append(("totals", sv, (self.datasize, self.vcount, self.icount)))
        for l, s in zip(self.lods, saved):
            l.dest, l.s1_off, l.i_off, l.idx_start, l.size = s
        self.datasize, self.vcount, self.icount = sv
        return bad

    def element_offsets(self):
        acc = [0, 0]
        out = []
        for e in self.elements:
            f = FORMATS.get(e.fmt)
            if f is None:
                raise MmbError("unknown vertex format 0x%x" % e.fmt)
            out.append((e, acc[e.stream]))
            acc[e.stream] += f[1]
        return out

    def decode(self, lod_index=0):
        lod = self.lods[lod_index]
        blob = lod.blob
        base0 = 0
        base1 = lod.s1_off - lod.dest
        offs = self.element_offsets()
        out = {"positions": [], "normals": [], "tangents": [], "uvs": [], "colors": [],
               "skin_indices": [], "skin_weights": [], "indices": []}
        uv_sets = {}
        for e, eo in offs:
            fs, sz, kind = FORMATS[e.fmt]
            stride = self.stride1 if e.stream else self.stride0
            base = base1 if e.stream else base0
            st = struct.Struct("<" + fs)
            vals = [st.unpack_from(blob, base + i * stride + eo) for i in range(lod.vcount)]
            if e.usage == USAGE_POSITION:
                if e.fmt == FMT_POS:
                    out["positions"] = [(v[0] / POS_SNORM * v[3], v[1] / POS_SNORM * v[3], v[2] / POS_SNORM * v[3])
                                        for v in vals]
                else:
                    out["positions"] = [tuple(v[:3]) for v in vals]
            elif e.usage == USAGE_NORMAL:
                out["normals"] = [_signed_vec(v, kind, fs)[:3] for v in vals]
            elif e.usage == USAGE_TANGENT:
                out["tangents"] = [_signed_vec(v, kind, fs) for v in vals]
            elif e.usage == USAGE_TEXCOORD:
                k = e.index
                sc = _u2f(self.uv_scale_bits[k]) if k < len(self.uv_scale_bits) else POS_SNORM
                if kind == "sn":
                    uv_sets[k] = [(v[0] / sc, v[1] / sc) for v in vals]
                else:
                    uv_sets[k] = [tuple(v[:2]) for v in vals]
            elif e.usage == USAGE_COLOR:
                out["colors"] = [_unorm_vec(v, kind, fs) for v in vals]
            elif e.usage == USAGE_INDICES:
                out["skin_indices"] = [tuple(v) for v in vals]
            elif e.usage == USAGE_WEIGHTS:
                out["skin_weights"] = [tuple(v) for v in vals]
        out["uvs"] = [uv_sets[k] for k in sorted(uv_sets)]
        isz = self.isize
        ioff = lod.i_off - lod.dest
        ifmt = "<%d%s" % (lod.icount, "I" if self.idx32 else "H")
        out["indices"] = list(struct.unpack_from(ifmt, blob, ioff)) if lod.icount else []
        return out


def _unorm_vec(v, kind, fs="4b"):
    if kind == "sn":
        lim = 127.0 if "b" in fs else 32767.0
        return tuple(max(-1.0, x / lim) for x in v)
    if kind == "un":
        lim = 255.0 if "B" in fs else 65535.0
        return tuple(x / lim for x in v)
    return tuple(v)


def _signed_vec(v, kind, fs):
    t = _unorm_vec(v, kind, fs)
    return tuple(2.0 * x - 1.0 for x in t) if kind == "un" else t


class Mmb:
    def __init__(self, version=DEFAULT_VERSION):
        self.version = version
        self.total = 0
        self.nodes = []
        self.meshes = []
        self.tail = b""

    def _header(self):
        v = self.version
        w = _Writer()
        w.raw(MAGIC)
        w.u8(v)
        w.u32(self.total)
        w.u32(len(self.nodes))
        for n in self.nodes:
            w.pstr(n.name)
            w.raw(n.matrix)
            w.u16(n.parent)
        w.u32(len(self.meshes))
        for m in self.meshes:
            w.pstr(m.name)
            w.f32x3(m.bmin)
            w.f32x3(m.bmax)
            w.f32(m.radius_origin)
            w.f32x3(m.center)
            w.f32(m.radius_center)
            w.f32(m.radius_xz)
            if v < 12:
                w.u8(m.skip8)
            if v >= 10:
                w.u8(m.flags)
            w.u16(len(m.elements))
            for e in m.elements:
                w.u16(e.fmt)
                w.u8(e.usage)
                w.u8(e.sflags)
            w.u16(len(m.bonemap))
            for mat, idx in m.bonemap:
                w.raw(mat)
                w.u16(idx)
            if v >= 13:
                w.u8(m.b13)
            w.u8(len(m.lods))
            w.u32(m.lod_select)
            for l in m.lods:
                w.u32(l.vcount)
                if v < 12:
                    w.u32(l.skip)
                w.u32(l.icount)
                w.u32(l.idx_start)
                w.u32(l.dest)
                w.u32(l.s1_off)
                w.u32(l.i_off)
                w.u32(l.file_off)
                w.u32(l.size)
                if v >= 11:
                    w.u32(l.metric_bits)
            if v >= 12:
                w.u8(len(m.uv_density))
                for b in m.uv_density:
                    w.u32(b)
            else:
                w.u32(m.uv_density[0] if m.uv_density else 0)
            w.u32(m.v118)
            w.u8(len(m.uv_scale_bits))
            for b in m.uv_scale_bits:
                w.u32(b)
            w.u16(m.stride0)
            w.u16(m.stride1)
            w.u32(m.idx32)
            w.u32(m.vcount)
            w.u32(m.icount)
            w.u32(m.datasize)
        return bytes(w.b)

    def assign_file_offsets(self):
        hdr = len(self._header())
        pos = hdr
        maxl = max((len(m.lods) for m in self.meshes), default=0)
        for level in range(maxl - 1, -1, -1):
            for m in self.meshes:
                if level < len(m.lods):
                    l = m.lods[level]
                    l.file_off = pos
                    pos += len(l.blob)
        return pos

    def serialize(self):
        hdr = self._header()
        segs = sorted(((l.file_off, l) for m in self.meshes for l in m.lods), key=lambda t: t[0])
        out = bytearray(hdr)
        for off, l in segs:
            if off != len(out):
                raise MmbError("LOD blobs are not contiguous at 0x%x (expected 0x%x)" % (off, len(out)))
            if len(l.blob) != l.size:
                raise MmbError("blob length %d != size field %d" % (len(l.blob), l.size))
            out += l.blob
        out += self.tail
        return bytes(out)

    def finalize(self):
        for m in self.meshes:
            m.layout()
        size = self.assign_file_offsets()
        self.total = 0 if self.version >= 13 else size
        return size


def parse(data, strict=True):
    r = _Reader(data)
    if r.take(3) != MAGIC:
        raise MmbError("bad magic %r" % data[:4])
    v = r.u8()
    if v not in SUPPORTED_VERSIONS:
        raise MmbError("unsupported version %d" % v)
    mm = Mmb(v)
    mm.total = r.u32()
    for _ in range(r.u32()):
        name = r.pstr()
        mat = r.take(64)
        parent = r.u16()
        mm.nodes.append(Node(name, mat, parent))
    for _ in range(r.u32()):
        m = Mesh(r.pstr())
        m.bmin = r.f32x3()
        m.bmax = r.f32x3()
        m.radius_origin = r.f32()
        m.center = r.f32x3()
        m.radius_center = r.f32()
        m.radius_xz = r.f32()
        if v < 12:
            m.skip8 = r.u8()
        m.flags = r.u8() if v >= 10 else 0
        m.elements = [Element(r.u16(), r.u8(), r.u8()) for _ in range(r.u16())]
        m.bonemap = [(r.take(64), r.u16()) for _ in range(r.u16())]
        if v >= 13:
            m.b13 = r.u8()
        nl = r.u8()
        m.lod_select = r.u32()
        for _ in range(nl):
            l = Lod()
            l.vcount = r.u32()
            if v < 12:
                l.skip = r.u32()
            l.icount = r.u32()
            l.idx_start = r.u32()
            l.dest = r.u32()
            l.s1_off = r.u32()
            l.i_off = r.u32()
            l.file_off = r.u32()
            l.size = r.u32()
            if v >= 11:
                l.metric_bits = r.u32()
            m.lods.append(l)
        if v >= 12:
            m.uv_density = [r.u32() for _ in range(r.u8())]
        else:
            m.uv_density = [r.u32()]
        m.v118 = r.u32()
        m.uv_scale_bits = [r.u32() for _ in range(r.u8())]
        m.stride0 = r.u16()
        m.stride1 = r.u16()
        m.idx32 = r.u32()
        m.vcount = r.u32()
        m.icount = r.u32()
        m.datasize = r.u32()
        mm.meshes.append(m)
    segs = sorted(((l.file_off, l.size, l) for m in mm.meshes for l in m.lods), key=lambda t: (t[0], t[1]))
    pos = r.p
    for off, size, l in segs:
        if off != pos:
            if strict:
                raise MmbError("gap/overlap before LOD blob at 0x%x (expected 0x%x)" % (off, pos))
        if off + size > len(data):
            raise MmbError("LOD blob 0x%x+%d past end of file (%d)" % (off, size, len(data)))
        l.blob = data[off:off + size]
        pos = off + size
    mm.tail = data[pos:]
    if mm.tail and strict:
        raise MmbError("%d trailing bytes" % len(mm.tail))
    return mm


def read(path):
    with open(path, "rb") as f:
        return parse(f.read())


def _snorm8(x):
    return max(-127, min(127, int(round(x * 127.0))))


def _snorm16(x, scale=POS_SNORM):
    return max(-32767, min(32767, int(round(x * scale))))


def _unorm8(x):
    return max(0, min(255, int(round(x * 255.0))))


def _normalize(v):
    l = math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])
    return (v[0] / l, v[1] / l, v[2] / l) if l > 1e-20 else (0.0, 1.0, 0.0)


def _sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def _cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def _dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def compute_tangents(positions, normals, uvs, indices):
    n = len(positions)
    tan = [[0.0, 0.0, 0.0] for _ in range(n)]
    bit = [[0.0, 0.0, 0.0] for _ in range(n)]
    for t in range(0, len(indices) - 2, 3):
        i0, i1, i2 = indices[t], indices[t + 1], indices[t + 2]
        p0, p1, p2 = positions[i0], positions[i1], positions[i2]
        u0, u1, u2 = uvs[i0], uvs[i1], uvs[i2]
        e1, e2 = _sub(p1, p0), _sub(p2, p0)
        du1, dv1 = u1[0] - u0[0], u1[1] - u0[1]
        du2, dv2 = u2[0] - u0[0], u2[1] - u0[1]
        det = du1 * dv2 - du2 * dv1
        if abs(det) < 1e-20:
            continue
        r = 1.0 / det
        T = ((e1[0] * dv2 - e2[0] * dv1) * r, (e1[1] * dv2 - e2[1] * dv1) * r, (e1[2] * dv2 - e2[2] * dv1) * r)
        B = ((e2[0] * du1 - e1[0] * du2) * r, (e2[1] * du1 - e1[1] * du2) * r, (e2[2] * du1 - e1[2] * du2) * r)
        for i in (i0, i1, i2):
            for k in range(3):
                tan[i][k] += T[k]
                bit[i][k] += B[k]
    out = []
    for i in range(n):
        N = normals[i]
        T = tan[i]
        d = _dot(N, T)
        T = (T[0] - N[0] * d, T[1] - N[1] * d, T[2] - N[2] * d)
        if _dot(T, T) < 1e-20:
            T = _cross(N, (0.0, 1.0, 0.0) if abs(N[1]) < 0.9 else (1.0, 0.0, 0.0))
        T = _normalize(T)
        w = 1.0 if _dot(_cross(T, N), bit[i]) <= 0.0 else -1.0
        out.append((T[0], T[1], T[2], w))
    return out


def _estimate_uv_density(positions, uvs, indices):
    wa = ua = 0.0
    for t in range(0, len(indices) - 2, 3):
        a, b, c = indices[t], indices[t + 1], indices[t + 2]
        e1, e2 = _sub(positions[b], positions[a]), _sub(positions[c], positions[a])
        cr = _cross(e1, e2)
        wa += 0.5 * math.sqrt(_dot(cr, cr))
        u1 = (uvs[b][0] - uvs[a][0], uvs[b][1] - uvs[a][1])
        u2 = (uvs[c][0] - uvs[a][0], uvs[c][1] - uvs[a][1])
        ua += 0.5 * abs(u1[0] * u2[1] - u1[1] * u2[0])
    return math.sqrt(wa / ua) if ua > 1e-12 and wa > 0 else 1.0


LEGAL_ELEMENT_FORMATS = (0x04, 0x05, 0x06, 0x08, 0x0A, 0x0B, 0x0E, 0x0F, 0x11, 0x12, 0x13, 0x3C, 0x3D)

DEFAULT_ELEMENTS = ((FMT_POS, USAGE_POSITION, 0x00),
                    (FMT_SNORM8X4, USAGE_NORMAL, 0x80),
                    (FMT_SNORM8X4, USAGE_TANGENT, 0x80),
                    (FMT_UV, USAGE_TEXCOORD, 0x80))


def _uv_mode(uvs):
    mx = max((max(abs(u), abs(v)) for u, v in uvs), default=0.0)
    if mx <= 1.0:
        return POS_SNORM
    if mx <= 7.999:
        return 4096.0
    return 0.0


def build_static_mesh(name, positions, normals, uvs, indices, tangents=None, colors=None, uvs2=None,
                      elements=None, uv_density=None):
    n = len(positions)
    if not (len(normals) == len(uvs) == n):
        raise MmbError("positions/normals/uvs length mismatch")
    if n == 0 or n > 65535:
        raise MmbError("vertex count must be 1..65535 (16-bit indices; split bigger meshes), got %d" % n)
    if len(indices) % 3 or not indices or max(indices) >= n or min(indices) < 0:
        raise MmbError("indices must be a triangle list of local vertex indices")
    if tangents is None:
        tangents = compute_tangents(positions, normals, uvs, indices)
    elements = [Element(*e) if not isinstance(e, Element) else e for e in (elements or DEFAULT_ELEMENTS)]
    for e in elements:
        if e.fmt not in LEGAL_ELEMENT_FORMATS:
            raise MmbError("vertex format 0x%x is not accepted by the client" % e.fmt)

    m = Mesh(name)
    mn = tuple(min(p[a] for p in positions) for a in range(3))
    mx = tuple(max(p[a] for p in positions) for a in range(3))
    m.bmin, m.bmax = mn, mx
    c = tuple((mn[a] + mx[a]) * 0.5 for a in range(3))
    m.center = c
    m.radius_origin = max(math.sqrt(_dot(p, p)) for p in positions)
    m.radius_center = max(math.sqrt(_dot(_sub(p, c), _sub(p, c))) for p in positions)
    m.radius_xz = max(math.hypot(p[0] - c[0], p[2] - c[2]) for p in positions)
    m.flags = 0
    m.elements = elements
    m.lod_select = 0xF0000000
    m.v118 = 0

    uv_elems = [e for e in elements if e.usage == USAGE_TEXCOORD]
    uv_data = []
    for k, e in enumerate(uv_elems):
        src = uvs if k == 0 else (uvs2 if (k == 1 and uvs2 is not None) else uvs)
        if len(src) != n:
            raise MmbError("uv set %d length mismatch" % k)
        uv_data.append(src)
    uv_scales = []
    for k, e in enumerate(uv_elems):
        if e.fmt == 0x08:
            uv_scales.append(0.0)
        else:
            sc = _uv_mode(uv_data[k])
            if sc == 0.0:
                raise MmbError("uv set %d exceeds +-8: use a float2 UV element (fmt 0x08) or tile in the texture" % k)
            uv_scales.append(sc)
    m.uv_scale_bits = [_f2u(s) for s in uv_scales]
    dens = [uv_density if (uv_density is not None and k == 0) else _estimate_uv_density(positions, uv_data[k], indices)
            for k in range(len(uv_elems))]
    m.uv_density = [_f2u(d) for d in dens]

    amax = max(max(abs(p[0]), abs(p[1]), abs(p[2])) for p in positions)
    w = 1
    while w < amax:
        w *= 2
    if w > 16384:
        raise MmbError("coordinates too large for snorm16 x w")

    acc = [0, 0]
    offs = []
    for e in elements:
        f = FORMATS[e.fmt]
        offs.append(acc[e.stream])
        acc[e.stream] += f[1]
    m.stride0, m.stride1 = acc[0], acc[1]
    if elements[0].usage != USAGE_POSITION or elements[0].stream != 0:
        raise MmbError("first element must be the position in stream 0")

    lod = Lod()
    lod.vcount, lod.icount = n, len(indices)
    m.lods = [lod]
    m.layout()
    blob = bytearray(b"\xff" * lod.size)
    s1 = lod.s1_off - lod.dest
    io = lod.i_off - lod.dest
    uvk = 0
    colk = 0
    for e, eo in zip(elements, offs):
        base = s1 if e.stream else 0
        stride = m.stride1 if e.stream else m.stride0
        if e.usage == USAGE_POSITION and e.fmt == FMT_POS:
            for i, p in enumerate(positions):
                struct.pack_into("<4h", blob, base + i * stride + eo,
                                 _snorm16(p[0] / w), _snorm16(p[1] / w), _snorm16(p[2] / w), w)
        elif e.usage == USAGE_POSITION and e.fmt == 0x06:
            for i, p in enumerate(positions):
                struct.pack_into("<3f", blob, base + i * stride + eo, *p)
        elif e.usage == USAGE_NORMAL and e.fmt == FMT_SNORM8X4:
            for i, nn in enumerate(normals):
                struct.pack_into("<4b", blob, base + i * stride + eo, _snorm8(nn[0]), _snorm8(nn[1]), _snorm8(nn[2]), -1)
        elif e.usage == USAGE_TANGENT and e.fmt == FMT_SNORM8X4:
            for i, t in enumerate(tangents):
                struct.pack_into("<4b", blob, base + i * stride + eo, _snorm8(t[0]), _snorm8(t[1]), _snorm8(t[2]),
                                 127 if t[3] >= 0 else -127)
        elif e.usage == USAGE_TEXCOORD and e.fmt == FMT_UV:
            sc = uv_scales[uvk]
            for i, uv in enumerate(uv_data[uvk]):
                struct.pack_into("<2h", blob, base + i * stride + eo, _snorm16(uv[0], sc), _snorm16(uv[1], sc))
            uvk += 1
        elif e.usage == USAGE_TEXCOORD and e.fmt == 0x08:
            for i, uv in enumerate(uv_data[uvk]):
                struct.pack_into("<2f", blob, base + i * stride + eo, uv[0], uv[1])
            uvk += 1
        elif e.usage == USAGE_COLOR and e.fmt in (0x0E, 0x04):
            for i in range(n):
                col = colors[i] if colors is not None else (1.0, 1.0, 1.0, 1.0)
                struct.pack_into("<4B", blob, base + i * stride + eo, *(_unorm8(x) for x in col))
        else:
            raise MmbError("cannot encode element fmt=0x%x usage=%d (static writer supports pos/nrm/tan/uv/color)" %
                           (e.fmt, e.usage))
    struct.pack_into("<%dH" % len(indices), blob, io, *indices)
    lod.blob = bytes(blob)
    return m


def build_model(mesh, version=DEFAULT_VERSION, nodes=None):
    mm = Mmb(version)
    mm.nodes = nodes if nodes is not None else [Node(b"_bone_" + mesh.name)]
    mm.meshes = [mesh]
    mm.finalize()
    return mm


def _load_donor(like):
    if isinstance(like, Mmb):
        return like
    if isinstance(like, (bytes, bytearray)):
        return parse(bytes(like))
    return read(like)


def write_mesh(path, positions, normals, uvs, indices, material_ref, *, tangents=None, colors=None, uvs2=None,
               like=None, version=None):
    elements = None
    nodes = None
    if like is not None:
        d = _load_donor(like)
        dm = next((x for x in d.meshes if x.name == (material_ref.encode() if isinstance(material_ref, str) else material_ref)),
                  d.meshes[0])
        elements = [(e.fmt, e.usage, e.sflags) for e in dm.elements]
        nodes = d.nodes
        if version is None:
            version = d.version
    mesh = build_static_mesh(material_ref, positions, normals, uvs, indices, tangents=tangents, colors=colors,
                             uvs2=uvs2, elements=elements)
    mm = build_model(mesh, version or DEFAULT_VERSION, nodes)
    data = mm.serialize()
    with open(path, "wb") as f:
        f.write(data)
    return data


def cube_geometry(size=1.0):
    h = size * 0.5
    faces = [
        ((0, 0, 1), (1, 0, 0), (0, 1, 0)),
        ((0, 0, -1), (-1, 0, 0), (0, 1, 0)),
        ((1, 0, 0), (0, 0, -1), (0, 1, 0)),
        ((-1, 0, 0), (0, 0, 1), (0, 1, 0)),
        ((0, 1, 0), (1, 0, 0), (0, 0, -1)),
        ((0, -1, 0), (1, 0, 0), (0, 0, 1)),
    ]
    P, N, UV, I = [], [], [], []
    for nrm, u, v in faces:
        base = len(P)
        for su, sv in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
            P.append(tuple((nrm[k] + su * u[k] + sv * v[k]) * h for k in range(3)))
            N.append(nrm)
            UV.append(((su + 1) * 0.5, (1 - (sv + 1) * 0.5)))
        I += [base, base + 1, base + 2, base, base + 2, base + 3]
    return P, N, UV, I


def write_cube(path, material_ref, size=1.0, *, like=None, version=None):
    P, N, UV, I = cube_geometry(size)
    return write_mesh(path, P, N, UV, I, material_ref, like=like, version=version)


def export_obj(path, mesh, lod_index=0):
    d = mesh.decode(lod_index)
    with open(path, "w") as f:
        for p in d["positions"]:
            f.write("v %.6f %.6f %.6f\n" % p)
        for n in d["normals"]:
            f.write("vn %.5f %.5f %.5f\n" % n)
        uv = d["uvs"][0] if d["uvs"] else []
        for u, v in uv:
            f.write("vt %.6f %.6f\n" % (u, 1.0 - v))
        I = d["indices"]
        for t in range(0, len(I) - 2, 3):
            a, b, c = (x + 1 for x in I[t:t + 3])
            if uv and d["normals"]:
                f.write("f %d/%d/%d %d/%d/%d %d/%d/%d\n" % (a, a, a, b, b, b, c, c, c))
            elif d["normals"]:
                f.write("f %d//%d %d//%d %d//%d\n" % (a, a, b, b, c, c))
            else:
                f.write("f %d %d %d\n" % (a, b, c))


def selftest():
    import os
    import tempfile
    tmp = os.path.join(tempfile.gettempdir(), "mmb_selftest.mmb")
    for version in (11, 12, 13):
        data = write_cube(tmp, "Mesh", version=version)
        m = parse(data)
        assert m.serialize() == data, "round trip"
        me = m.meshes[0]
        assert not me.check_layout(), "layout formula"
        d = me.decode(0)
        P, N, I = d["positions"], d["normals"], d["indices"]
        assert len(P) == 24 and len(I) == 36
        for t in range(0, 36, 3):
            a, b, c = I[t:t + 3]
            cr = _cross(_sub(P[b], P[a]), _sub(P[c], P[a]))
            assert _dot(cr, N[a]) > 0, "winding"
        for tg, nn in zip(d["tangents"], N):
            assert abs(_dot(tg[:3], nn)) < 0.02, "tangent not perpendicular"
        assert abs(max(max(p) for p in P) - 0.5) < 1e-3
    P, N, UV, I = cube_geometry(3.0)
    UV = [(u * 5.0, v * 5.0) for u, v in UV]
    data = write_mesh(tmp, P, N, UV, I, "Big")
    d = parse(data).meshes[0].decode(0)
    assert max(abs(a[0] - b[0]) + abs(a[1] - b[1]) for a, b in zip(d["uvs"][0], UV)) < 1e-3
    os.remove(tmp)
    print("selftest ok")
    return 0


def main(argv):
    if len(argv) < 2:
        print("usage: mmb.py info FILE | roundtrip FILE... | cube OUT.mmb MESHNAME [DONOR.mmb] | "
              "obj FILE OUT.obj [mesh] [lod] | selftest")
        return 2
    cmd = argv[1]
    if cmd == "info":
        m = read(argv[2])
        print("version", m.version, "total", m.total, "nodes", [(n.name, n.parent) for n in m.nodes])
        for me in m.meshes:
            print(" mesh", me.name, "lods", [(l.vcount, l.icount) for l in me.lods],
                  "elements", me.elements, "strides", me.stride0, me.stride1)
    elif cmd == "roundtrip":
        bad = 0
        for p in argv[2:]:
            with open(p, "rb") as fh:
                raw = fh.read()
            ok = parse(raw).serialize() == raw
            bad += not ok
            print("OK " if ok else "BAD", p)
        return 1 if bad else 0
    elif cmd == "cube":
        write_cube(argv[2], argv[3], like=argv[4] if len(argv) > 4 else None)
        print("wrote", argv[2])
    elif cmd == "obj":
        m = read(argv[2])
        k = int(argv[4]) if len(argv) > 4 else 0
        lod = int(argv[5]) if len(argv) > 5 else 0
        export_obj(argv[3], m.meshes[k], lod)
    elif cmd == "selftest":
        return selftest()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
