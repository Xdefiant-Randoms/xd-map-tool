"XDefiant Season 3 texture container: reader, byte-exact writer, DDS importer."
import argparse
import os
import struct
import sys

SDFTOC = r"D:/xdef/XDefiant/XDefiant_season3/XDefiant_season3/hunter/sdf/pc/data/sdf.sdftoc"

DXGI = {
    2: ("R32G32B32A32_FLOAT", 128, 1, 5), 3: ("R32G32B32A32_UINT", 128, 1, 51), 4: ("R32G32B32A32_SINT", 128, 1, 49),
    6: ("R32G32B32_FLOAT", 96, 1, 6), 7: ("R32G32B32_UINT", 96, 1, 50), 8: ("R32G32B32_SINT", 96, 1, 48),
    10: ("R16G16B16A16_FLOAT", 64, 1, 7), 11: ("R16G16B16A16_UNORM", 64, 1, 10), 12: ("R16G16B16A16_UINT", 64, 1, 60),
    13: ("R16G16B16A16_SNORM", 64, 1, 11), 14: ("R16G16B16A16_SINT", 64, 1, 12),
    16: ("R32G32_FLOAT", 64, 1, 8), 17: ("R32G32_UINT", 64, 1, 9), 18: ("R32G32_SINT", 64, 1, 47),
    24: ("R10G10B10A2_UNORM", 32, 1, 57), 25: ("R10G10B10A2_UINT", 32, 1, 58), 26: ("R11G11B10_FLOAT", 32, 1, 59),
    28: ("R8G8B8A8_UNORM", 32, 1, 14), 29: ("R8G8B8A8_UNORM_SRGB", 32, 1, 13), 30: ("R8G8B8A8_UINT", 32, 1, 15),
    31: ("R8G8B8A8_SNORM", 32, 1, 61), 32: ("R8G8B8A8_SINT", 32, 1, 62),
    34: ("R16G16_FLOAT", 32, 1, 16), 35: ("R16G16_UNORM", 32, 1, 17), 36: ("R16G16_UINT", 32, 1, 18),
    37: ("R16G16_SNORM", 32, 1, 19), 38: ("R16G16_SINT", 32, 1, 20),
    41: ("R32_FLOAT", 32, 1, 21), 42: ("R32_UINT", 32, 1, 40), 43: ("R32_SINT", 32, 1, 44),
    49: ("R8G8_UNORM", 16, 1, 23), 50: ("R8G8_UINT", 16, 1, 36), 51: ("R8G8_SNORM", 16, 1, 63), 52: ("R8G8_SINT", 16, 1, 64),
    54: ("R16_FLOAT", 16, 1, 24), 56: ("R16_UNORM", 16, 1, 25), 57: ("R16_UINT", 16, 1, 39),
    58: ("R16_SNORM", 16, 1, 65), 59: ("R16_SINT", 16, 1, 66),
    61: ("R8_UNORM", 8, 1, 27), 62: ("R8_UINT", 8, 1, 37), 63: ("R8_SNORM", 8, 1, 67), 64: ("R8_SINT", 8, 1, 68),
    71: ("BC1_UNORM", 4, 4, 29), 72: ("BC1_UNORM_SRGB", 4, 4, 28),
    74: ("BC2_UNORM", 8, 4, 31), 75: ("BC2_UNORM_SRGB", 8, 4, 30),
    77: ("BC3_UNORM", 8, 4, 33), 78: ("BC3_UNORM_SRGB", 8, 4, 32),
    80: ("BC4_UNORM", 4, 4, 69), 81: ("BC4_SNORM", 4, 4, 70),
    83: ("BC5_UNORM", 8, 4, 71), 84: ("BC5_SNORM", 8, 4, 72),
    85: ("B5G6R5_UNORM", 16, 1, 34), 86: ("B5G5R5A1_UNORM", 16, 1, 35),
    87: ("B8G8R8A8_UNORM", 32, 1, 4), 91: ("B8G8R8A8_UNORM_SRGB", 32, 1, 3),
    95: ("BC6H_UF16", 8, 4, 73), 96: ("BC6H_SF16", 8, 4, 74),
    98: ("BC7_UNORM", 8, 4, 75), 99: ("BC7_UNORM_SRGB", 8, 4, 76),
}
BC_FORMATS = {71, 72, 74, 75, 77, 78, 80, 81, 83, 84, 95, 96, 98, 99}

LEGACY_FOURCC = {
    b"DXT1": ("DXT1", 4, 4, 29, 71), b"DXT3": ("DXT3", 8, 4, 31, 74), b"DXT5": ("DXT5", 8, 4, 33, 77),
    36: ("A16B16G16R16", 64, 1, 10, 11), 110: ("Q16W16V16U16", 64, 1, 11, 13), 111: ("R16F", 16, 1, 24, 54),
    112: ("G16R16F", 32, 1, 16, 34), 113: ("A16B16G16R16F", 64, 1, 7, 10), 114: ("R32F", 32, 1, 21, 41),
    115: ("G32R32F", 64, 1, 8, 16), 116: ("A32B32G32R32F", 128, 1, 5, 2),
}

DDSD_CAPS, DDSD_HEIGHT, DDSD_WIDTH, DDSD_PIXELFORMAT = 0x1, 0x2, 0x4, 0x1000
DDSD_MIPMAPCOUNT, DDSD_LINEARSIZE, DDSD_DEPTH = 0x20000, 0x80000, 0x800000
DDPF_ALPHAPIXELS, DDPF_FOURCC, DDPF_RGB, DDPF_LUMINANCE = 0x1, 0x4, 0x40, 0x20000
CAPS_COMPLEX, CAPS_TEXTURE, CAPS_MIPMAP = 0x8, 0x1000, 0x400000
CAPS2_CUBEMAP, CAPS2_CUBE_ALL = 0x200, 0xFE00
CAPS2_NO_STREAM = 0x800000
CAPS2_RETAIL_DEFAULT = 0xFE000000

HDR = struct.Struct("<4s7I11I8I5I")
DX10 = struct.Struct("<5I")


def is_pow2(v):
    return v > 0 and (v & (v - 1)) == 0


class Header:

    def __init__(self):
        self.magic = b"DDS "
        self.size = 124
        self.flags = self.height = self.width = self.pitch = self.depth = self.mip_count = 0
        self.reserved1 = (0,) * 11
        self.pf = (32, 0, 0, 0, 0, 0, 0, 0)
        self.caps = self.caps2 = self.caps3 = self.caps4 = self.reserved2 = 0
        self.dx10 = None

    @classmethod
    def parse(cls, data):
        if len(data) < 128:
            raise ValueError("shorter than a DDS header")
        t = HDR.unpack_from(data, 0)
        h = cls()
        h.magic, h.size, h.flags, h.height, h.width, h.pitch, h.depth, h.mip_count = t[:8]
        h.reserved1 = t[8:19]
        h.pf = t[19:27]
        h.caps, h.caps2, h.caps3, h.caps4, h.reserved2 = t[27:32]
        if h.magic != b"DDS " or h.size != 124 or h.pf[0] != 32:
            raise ValueError("not a DDS header")
        if h.pf[1] & DDPF_FOURCC and h.pf[2] == 0x30315844:
            if len(data) < 148:
                raise ValueError("truncated DX10 header")
            h.dx10 = DX10.unpack_from(data, 128)
        return h

    def pack(self):
        out = HDR.pack(self.magic, self.size, self.flags, self.height, self.width, self.pitch, self.depth,
                       self.mip_count, *self.reserved1, *self.pf, self.caps, self.caps2, self.caps3,
                       self.caps4, self.reserved2)
        return out + (DX10.pack(*self.dx10) if self.dx10 else b"")

    @property
    def length(self):
        return 148 if self.dx10 else 128

    @property
    def is_cube(self):
        if self.dx10:
            return bool(self.dx10[2] & 4)
        return bool(self.caps & CAPS_COMPLEX and self.caps2 & CAPS2_CUBEMAP)

    @property
    def array_size(self):
        return self.dx10[3] if self.dx10 and self.dx10[3] else 1

    @property
    def dxgi(self):
        return self.dx10[0] if self.dx10 else None

    def format(self):
        if self.dx10 and self.dx10[0]:
            return DXGI.get(self.dx10[0])
        flags, fcc, bits, r, g, b, a = self.pf[1], self.pf[2], self.pf[3], *self.pf[4:8]
        if flags & DDPF_FOURCC:
            key = fcc.to_bytes(4, "little") if fcc > 0xFF else fcc
            e = LEGACY_FOURCC.get(key)
            return e[:4] if e else None
        if flags & DDPF_RGB:
            if bits == 8 and r == 255 and not (g or b or a): return ("L8", 8, 1, 27)
            if bits == 16 and r == 0xF800 and g == 0x7E0 and b == 0x1F and not a: return ("R5G6B5", 16, 1, 34)
            if bits == 16 and r == 0x7C00 and g == 0x3E0 and b == 0x1F and a in (0, 0x8000): return ("A1R5G5B5", 16, 1, 35)
            if bits == 32 and r == 0xFF and g == 0xFF00 and b == 0xFF0000 and a in (0, 0xFF000000): return ("R8G8B8A8", 32, 1, 14)
            if bits == 32 and r == 0xFF0000 and g == 0xFF00 and b == 0xFF and a == 0xFF000000: return ("B8G8R8A8", 32, 1, 4)
            if bits == 32 and r == 0xFFFF and g == 0xFFFF0000 and not (b or a): return ("R16G16", 32, 1, 17)
            if bits == 32 and r == 0xFFFFFFFF and not (g or b or a): return ("R32", 32, 1, 21)
        elif flags & DDPF_LUMINANCE:
            if bits == 8 and r == 255 and not (g or b or a): return ("L8", 8, 1, 27)
            if bits == 16 and r == 0xFFFF and not (g or b or a): return ("L16", 16, 1, 25)
            if bits == 16 and r == 255 and not (g or b) and a == 0xFF00: return ("L8A8", 16, 1, 23)
        return None


def mip_size(fmt, w, h, d=1):
    _, bpp, blk, _ = fmt
    aw, ah = -(-w // blk) * blk, -(-h // blk) * blk
    return d * ah * ((aw * bpp) >> 3)


def mip_sizes(fmt, w, h, d, n):
    return [mip_size(fmt, max(1, w >> i), max(1, h >> i), max(1, d >> i)) for i in range(n)]


def engine_mip_count(hd):
    if not hd.flags & DDSD_MIPMAPCOUNT:
        return 1
    m, mn = hd.mip_count, min(hd.width, hd.height)
    return m if (is_pow2(mn) or (((1 << (m + 1)) - 1) & mn) == 0) and m > 1 else 1


class Texture:

    def __init__(self, header, subs, trailing=b""):
        self.header, self.subs, self.trailing = header, subs, trailing

    @classmethod
    def parse(cls, data):
        h = Header.parse(data)
        fmt = h.format()
        if fmt is None:
            raise ValueError("pixel format not accepted by the engine loader")
        depth = h.depth if h.flags & DDSD_DEPTH and h.depth > 1 else 1
        n = max(h.mip_count, 1) if h.flags & DDSD_MIPMAPCOUNT else 1
        sizes = mip_sizes(fmt, h.width, h.height, depth, n)
        slices = h.array_size * (6 if h.is_cube else 1)
        subs, p = [], h.length
        for _ in range(slices):
            for s in sizes:
                if p + s > len(data):
                    raise ValueError("data shorter than the mip chain (%d < %d)" % (len(data), p + s))
                subs.append(data[p:p + s])
                p += s
        return cls(h, subs, data[p:])

    def serialize(self):
        return self.header.pack() + b"".join(self.subs) + self.trailing

    @property
    def mips(self):
        n = max(self.header.mip_count, 1) if self.header.flags & DDSD_MIPMAPCOUNT else 1
        return self.subs[:n]


def build_header(dxgi, width, height, mip_count, array_size=1, cube=False, depth=1, no_stream=False):
    if dxgi not in DXGI:
        raise ValueError("DXGI format %d is not accepted by the client (sub_14340F5E0)" % dxgi)
    fmt = DXGI[dxgi]
    h = Header()
    h.width, h.height = width, height
    h.mip_count = mip_count if mip_count > 1 else 0
    h.flags = (DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | DDSD_LINEARSIZE
               | (DDSD_MIPMAPCOUNT if mip_count > 1 else 0))
    h.pitch = mip_size(fmt, width, height, 1)
    if depth > 1:
        h.flags |= DDSD_DEPTH
        h.depth = depth
    h.pf = (32, DDPF_FOURCC, 0x30315844, 0, 0, 0, 0, 0)
    h.caps = CAPS_TEXTURE | (CAPS_COMPLEX | CAPS_MIPMAP if mip_count > 1 else 0)
    h.caps2 = CAPS2_RETAIL_DEFAULT | (CAPS2_NO_STREAM if no_stream else 0)
    if cube:
        h.caps |= CAPS_COMPLEX
        h.caps2 |= CAPS2_CUBE_ALL
    h.dx10 = (dxgi, 4 if depth > 1 else 3, 4 if cube else 0, array_size, 0)
    return h


def check_dims(dxgi, width, height, mip_count):
    if width < 1 or height < 1:
        raise ValueError("empty texture")
    if mip_count > 1:
        mn = min(width, height)
        if not (is_pow2(mn) or (((1 << (mip_count + 1)) - 1) & mn) == 0):
            raise ValueError("%dx%d with %d mips: the client falls back to 1 mip" % (width, height, mip_count))
    if dxgi in BC_FORMATS:
        if mip_count <= 1:
            if width % 4 or height % 4:
                raise ValueError("BC texture without mips must be a multiple of 4")
        elif not (is_pow2(width) and is_pow2(height)):
            m = (1 << (mip_count + 1)) - 1
            if (m & width) or (m & height):
                raise ValueError("BC texture with mips: power-of-two sides or divisible by 2^(mips+1)")


def client_view(hd):
    fmt = hd.format()
    if fmt is None:
        return False, 0, "pixel format not in the engine tables"
    if hd.caps & CAPS_COMPLEX and hd.caps2 & CAPS2_CUBEMAP and hd.caps2 & CAPS2_CUBE_ALL != CAPS2_CUBE_ALL:
        return False, 0, "cube map without all six faces"
    n = engine_mip_count(hd)
    blk, w, h = fmt[2], hd.width, hd.height
    if blk > 1:
        if n <= 1:
            ok = w % blk == 0 and h % blk == 0
        else:
            m = (1 << (n + 1)) - 1
            ok = (is_pow2(w) and is_pow2(h)) or ((m & w) == 0 and (m & h) == 0)
        if not ok:
            return False, n, "block-compressed size rule"
    return True, n, ""


def write_texture(path, dxgi_format, width, height, mips, array_size=1, cube=False, depth=1, no_stream=False):
    slices = array_size * (6 if cube else 1)
    if not mips or len(mips) % slices:
        raise ValueError("mip count is not a multiple of the slice count")
    n = len(mips) // slices
    check_dims(dxgi_format, width, height, n)
    sizes = mip_sizes(DXGI[dxgi_format], width, height, depth, n)
    for i, m in enumerate(mips):
        if len(m) != sizes[i % n]:
            raise ValueError("mip %d is %d bytes, expected %d" % (i % n, len(m), sizes[i % n]))
    hd = build_header(dxgi_format, width, height, n, array_size, cube, depth, no_stream)
    data = hd.pack() + b"".join(mips)
    if path:
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)
    return data


def from_dds(dds_path, out_path, no_stream=False, dxgi_format=None):
    with open(dds_path, "rb") as f:
        t = Texture.parse(f.read())
    h = t.header
    fmt = h.format()
    dxgi = dxgi_format or h.dxgi
    if dxgi is None:
        dxgi = {e[3]: e[4] for e in LEGACY_FOURCC.values()}.get(fmt[3])
    if dxgi is None:
        raise ValueError("cannot map %s to a DXGI format" % (fmt,))
    return write_texture(out_path, dxgi, h.width, h.height, t.subs, h.array_size, h.is_cube,
                         h.depth if h.flags & DDSD_DEPTH else 1, no_stream)


_inline = None


def inline_headers(path=SDFTOC):
    global _inline
    if _inline is None:
        d = open(path, "rb").read()
        base = d.find(b"DDS ") - 4
        n = struct.unpack_from("<I", d, 0x18)[0]
        _inline = [d[base + 152 * i + 4: base + 152 * i + 4 + struct.unpack_from("<I", d, base + 152 * i)[0]]
                   for i in range(n)]
    return _inline


def leaf(toc, off):
    p = off

    def rd(n):
        nonlocal p
        v = int.from_bytes(toc[p:p + n], "little")
        p += n
        return v
    tag = rd(1) - 65
    rec = dict(chunks=[], identity=None)
    rec["identity"] = rd(4)
    desc = rd(1)
    rec["inline"] = rd(desc & 3) if desc & 3 else None
    for _ in range(tag & 7):
        fl = rd(1)
        w = (fl & 3) + 1
        size = rd(w)
        ctype = ((fl >> 5) & 1) | (((fl >> 7) & 1) << 1)
        comp = rd(w) if ctype else size
        pos = rd((fl >> 2) & 7)
        part = rd(2)
        pages = [rd(2) for _ in range((size + 0xFFFF) >> 16)] if ctype and ((size + 0xFFFF) >> 16) > 1 else []
        extra = rd(4)
        rec["chunks"].append(dict(size=size, comp=comp, pos=pos, part=part, flags=fl, ctype=ctype,
                                  scrambled=bool(fl & 0x40), compressed=ctype != 0, pages=pages, extra=extra))
    return rec


def archive_texture(name, with_record=False):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import sdf
    toc = sdf.open_toc()
    low = name.lower().replace("\\", "/")
    for n, off, _ in sdf.find(low):
        if n == low:
            rec = leaf(toc, off)
            data = (inline_headers()[rec["inline"]] if rec["inline"] is not None else b"") + \
                b"".join(sdf.read_chunk(c) for c in rec["chunks"])
            return (data, rec) if with_record else data
    raise KeyError(name)


def to_png(tex, path, mip=0):
    from PIL import Image
    import io
    import numpy as np
    h = tex.header
    fmt = h.format()
    dxgi = h.dxgi or {e[3]: e[4] for e in LEGACY_FOURCC.values()}.get(fmt[3])
    w, hh = max(1, h.width >> mip), max(1, h.height >> mip)
    raw = tex.subs[mip]
    if dxgi in BC_FORMATS:
        pil = {72: 71, 75: 74, 78: 77}.get(dxgi, dxgi)
        Image.open(io.BytesIO(build_header(pil, w, hh, 1).pack() + raw)).convert("RGBA").save(path)
        return
    px = {28: ("u1", 4), 29: ("u1", 4), 87: ("u1", 4), 91: ("u1", 4), 61: ("u1", 1), 49: ("u1", 2),
          54: ("f2", 1), 41: ("f4", 1), 10: ("f2", 4), 2: ("f4", 4), 56: ("u2", 1), 35: ("u2", 2)}.get(dxgi)
    if not px:
        raise ValueError("no PNG decoder for %s" % fmt[0])
    a = np.frombuffer(raw, "<" + px[0], w * hh * px[1]).reshape(hh, w, px[1]).astype(np.float64)
    a = a / {"u1": 255.0, "u2": 65535.0}.get(px[0], 1.0)
    if dxgi in (87, 91):
        a = a[..., [2, 1, 0, 3]]
    rgba = np.zeros((hh, w, 4)); rgba[..., 3] = 1.0
    rgba[..., :px[1]] = a
    if px[1] == 1:
        rgba[..., 1] = rgba[..., 2] = a[..., 0]
    Image.fromarray((np.clip(rgba, 0, 1) * 255 + 0.5).astype(np.uint8), "RGBA").save(path)


def describe(tex):
    h = tex.header
    fmt = h.format()
    return "%dx%d %s mips=%d(engine %d) slices=%d caps2=%08X flags=%X hdr=%d size=%d" % (
        h.width, h.height, fmt[0] if fmt else "?", h.mip_count, engine_mip_count(h),
        h.array_size * (6 if h.is_cube else 1), h.caps2, h.flags, h.length, len(tex.serialize()))


PROOF_SET = [
    "battlecat/baked/art/props/pr7087_bc/pr7087c_bc_d.dds",
    "battlecat/baked/art/props/pr7087_bc/pr7087c_bc_n.dds",
    "battlecat/baked/art/props/pr7087_bc/pr7087c_bc_m.dds",
    "battlecat/baked/art/props/pr_sgn_0391/t_dumpstergiant_d.dds",
    "hunter/baked/art/props/pr_rse_0402/pr_rse_0402_a_d.dds",
    "hunter/baked/art/textures/decals/substances/de_tarpatch_01_base/de_square_mask_d.dds",
    "hunter/baked/art/props/pr_msv_0964/pr_msv_0964_a_emissive.dds",
    "pegasus/baked/art/textures/map102/net/map102_net_rope_01_n.dds",
    "rogue/baked/art/[assets]/[props]/pr5123/pr5123a_d.dds",
    "hunter/baked/ui/loose_images/ui-directionaldamage_blob_hunter.dds",
    "hunter/baked/art/props/pr_rfl_1593/pr_rfl_1593_sign_mask.dds",
    "snowdrop/baked/art/[assets]/[props]/pr7349/pr7349_united_nationsa_d.dds",
    "hunter/baked/ui/loose_images/debug menu/nz20.dds",
    "rogue/baked/art/effects/additive/fx_tex_muzzle_armorp_front_4x2.dds",
    "hunter/baked/art/props/pr_ann_0182/pr_ann_0182_z_flow3.dds",
    "rogue/baked/art/[assets]/[props]/_test/damien/skydome/mainstage_e3_4k.dds",
    "battlecat/baked/vfx/textures/fire/vat_fire_window_large.dds",
    "hunter/baked/art/characters/wildlife/models/vtx_animation/jelly_fish_a_positions.dds",
    "hunter/baked/art/_test/magnus.ander/smallnoise3d.dds",
    "battlecat/maps/71d852a85fb2f6030004321a380434f7/terrainvirtualtexture/71d852a85fb2f60400044f445fe27ca6/heighttile_4_11_0.dds",
    "battlecat/maps/3668d4135e956c9f00031b698f4dfe2f/terrainvttiles/b7356d9761f4855c000d21c1d389405a/typetile2_4_0_15.dds",
    "hunter/baked/art/textures/gradient/building2_gradient_16_d.dds",
    "battlecat/baked_maps/71d852a85fb2f6030004321a380434f7/layers/71d852a85fb2f60400044f445fe27ca6/heighttile_4_7_6.dds",
    "snowdrop/textures/areatexdx9.dds",
    "rogue/lightprobes/monvalley.dds",
    "battlecat/baked/ui/input/menu icons/ui_previous_left.dds",
    "snowdrop/baked/art/[materialpresets]/plastics/mp_plastics_plasticglossy_m.dds",
]


def _load(arg):
    if os.path.isfile(arg):
        return open(arg, "rb").read()
    return archive_texture(arg)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("info"); a.add_argument("src")
    b = sub.add_parser("png"); b.add_argument("src"); b.add_argument("-o", required=True); b.add_argument("--mip", type=int, default=0)
    c = sub.add_parser("rt"); c.add_argument("names", nargs="+")
    d = sub.add_parser("import"); d.add_argument("src"); d.add_argument("dst"); d.add_argument("--no-stream", action="store_true")
    sub.add_parser("selftest")
    args = ap.parse_args()
    if args.cmd == "info":
        print(describe(Texture.parse(_load(args.src))))
    elif args.cmd == "png":
        to_png(Texture.parse(_load(args.src)), args.o, args.mip)
    elif args.cmd == "rt":
        bad = 0
        for n in args.names:
            raw = archive_texture(n)
            t = Texture.parse(raw)
            ok = t.serialize() == raw
            bad += not ok
            print("OK " if ok else "BAD", n, describe(t))
        return 1 if bad else 0
    elif args.cmd == "selftest":
        bad = rebuilt = dx10 = 0
        for n in PROOF_SET:
            raw = archive_texture(n)
            t = Texture.parse(raw)
            ok = t.serialize() == raw
            h = t.header
            if h.dx10 and h.dx10[3] == 1 and not h.is_cube and h.dx10[4] == 0 and h.depth == 0:
                dx10 += 1
                nostream = bool(h.caps2 & CAPS2_NO_STREAM)
                w = write_texture(None, h.dxgi, h.width, h.height, t.subs, no_stream=nostream)
                rebuilt += w == raw
                ok = ok and w == raw
            bad += not ok
            print("OK " if ok else "BAD", describe(t)[:100], n[-48:])
        print("%d textures, %d failures; write_texture reproduced %d of %d plain DX10 retail files byte for byte"
              % (len(PROOF_SET), bad, rebuilt, dx10))
        return 1 if bad else 0
    else:
        from_dds(args.src, args.dst, args.no_stream)
        print("wrote", args.dst)


if __name__ == "__main__":
    sys.exit(main())
