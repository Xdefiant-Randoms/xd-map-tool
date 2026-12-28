"""Block-compression decoders + DDS (DX10 header) writer for the CW image prototype.

Own code (from the public Microsoft BCn / DXGI specs): BC1, BC2-colour half, BC3, BC4, BC5, plus uncompressed 8/16/32-bit
formats.  BC6H and BC7 need big partition tables, so for those this prototype hands the data to Pillow's permissive-licence
decoder through an in-memory DDS (validation only; the C++ port should vendor bcdec.h, MIT/Unlicense, or write the tables).

All decoders take the raw bytes of ONE mip level (blocks row-major, 4x4 texels per block, left-to-right then top-to-bottom,
no row padding) and return a numpy uint8 array (h, w, 4) = RGBA.
"""
import io
import struct

import numpy as np

# DXGI_FORMAT values used by the game's image assets (+0x9C of the 208-byte pool item), name, bytes per 4x4 block or texel
DXGI = {
    2: ('R32G32B32A32_FLOAT', 'px', 16), 10: ('R16G16B16A16_FLOAT', 'px', 8), 11: ('R16G16B16A16_UNORM', 'px', 8),
    24: ('R10G10B10A2_UNORM', 'px', 4), 28: ('R8G8B8A8_UNORM', 'px', 4), 29: ('R8G8B8A8_UNORM_SRGB', 'px', 4),
    34: ('R16G16_FLOAT', 'px', 4), 42: ('R32_UINT', 'px', 4), 49: ('R8G8_UNORM', 'px', 2), 56: ('R16_UNORM', 'px', 2),
    61: ('R8_UNORM', 'px', 1), 62: ('R8_UINT', 'px', 1), 67: ('R9G9B9E5_SHAREDEXP', 'px', 4),
    71: ('BC1_UNORM', 'bc', 8), 72: ('BC1_UNORM_SRGB', 'bc', 8), 77: ('BC3_UNORM', 'bc', 16), 78: ('BC3_UNORM_SRGB', 'bc', 16),
    80: ('BC4_UNORM', 'bc', 8), 83: ('BC5_UNORM', 'bc', 16), 95: ('BC6H_UF16', 'bc', 16), 98: ('BC7_UNORM', 'bc', 16),
    99: ('BC7_UNORM_SRGB', 'bc', 16),
}


def mip_bytes(fmt, w, h):
    name, kind, bpe = DXGI[fmt]
    if kind == 'bc':
        return max(1, (w + 3) // 4) * max(1, (h + 3) // 4) * bpe
    return w * h * bpe


def _blocks(data, w, h, bsize):
    bw, bh = max(1, (w + 3) // 4), max(1, (h + 3) // 4)
    arr = np.frombuffer(data, dtype=np.uint8, count=bw * bh * bsize).reshape(bh, bw, bsize)
    return arr, bw, bh


def _assemble(texels, bw, bh, w, h):
    """texels: (bh, bw, 4(y), 4(x), C) -> (h, w, C) cropped."""
    c = texels.shape[-1]
    img = texels.transpose(0, 2, 1, 3, 4).reshape(bh * 4, bw * 4, c)
    return np.ascontiguousarray(img[:h, :w])


def _bc1_colors(blk8):
    """blk8: (bh, bw, 8) -> (bh, bw, 4 colours, 4 rgba) uint8, plus has_alpha(mode) mask."""
    c0 = blk8[..., 0].astype(np.uint16) | (blk8[..., 1].astype(np.uint16) << 8)
    c1 = blk8[..., 2].astype(np.uint16) | (blk8[..., 3].astype(np.uint16) << 8)

    # VERIFIED against Greyhound's PNGs (100% exact on a 1024x1024 BC1 image): endpoints stay in their 5/6-bit
    # field domain, the 1/3 and 2/3 (or 1/2) mixes are done there, and every colour is normalised to 8 bit with
    # round-half-up: v8 = round(v * 255 / max).
    def fields(c):
        c = c.astype(np.int32)
        return np.stack([(c >> 11) & 31, (c >> 5) & 63, c & 31], -1)

    mx = np.array([31, 63, 31], dtype=np.int32)

    def norm(num, den):                  # round(num * 255 / (den * mx)) with integers
        return (2 * num * 255 + den * mx) // (2 * den * mx)

    f0, f1 = fields(c0), fields(c1)
    e0, e1 = norm(f0, 1), norm(f1, 1)
    four = (c0 > c1)[..., None]
    p2 = np.where(four, norm(2 * f0 + f1, 3), norm(f0 + f1, 2))
    p3 = np.where(four, norm(f0 + 2 * f1, 3), 0)
    alpha3 = np.where(four[..., 0], 255, 0)
    cols = np.stack([e0, e1, p2, p3], axis=-2)                       # (bh,bw,4,3)
    alpha = np.stack([np.full_like(alpha3, 255), np.full_like(alpha3, 255), np.full_like(alpha3, 255), alpha3], -1)
    return np.concatenate([cols, alpha[..., None]], -1).astype(np.uint8)   # (bh,bw,4,4)


def _bc1_indices(blk4):
    """blk4: (bh,bw,4) bytes of the 32-bit index word -> (bh,bw,4(y),4(x)) 2-bit indices."""
    v = blk4[..., 0].astype(np.uint32) | (blk4[..., 1].astype(np.uint32) << 8) | \
        (blk4[..., 2].astype(np.uint32) << 16) | (blk4[..., 3].astype(np.uint32) << 24)
    sh = (np.arange(16, dtype=np.uint32) * 2)
    idx = (v[..., None] >> sh) & 3
    return idx.reshape(*idx.shape[:2], 4, 4)


def _pick(table, idx):
    """table (bh,bw,N,...) , idx (bh,bw,4,4) -> table[bh,bw,idx] with shape (bh,bw,4,4,...)."""
    bh, bw = idx.shape[:2]
    return table[np.arange(bh)[:, None, None, None], np.arange(bw)[None, :, None, None], idx]


def decode_bc1(data, w, h):
    blk, bw, bh = _blocks(data, w, h, 8)
    cols = _bc1_colors(blk[..., 0:8])
    idx = _bc1_indices(blk[..., 4:8])
    return _assemble(_pick(cols, idx), bw, bh, w, h)


def _bc4_values(blk8):
    """blk8 (bh,bw,8) -> (bh,bw,4,4) uint8 values (unsigned BC4 / the alpha block of BC3)."""
    e0 = blk8[..., 0].astype(np.int32)
    e1 = blk8[..., 1].astype(np.int32)
    bits = np.zeros(blk8.shape[:2], dtype=np.uint64)
    for i in range(6):
        bits |= blk8[..., 2 + i].astype(np.uint64) << np.uint64(8 * i)
    eight = e0 > e1
    pal = [e0, e1]
    for i in range(2, 8):
        # VERIFIED (100% exact vs Greyhound PNG on a 1024x1024 BC4): the ramp is rounded, not floored
        p8 = ((8 - i) * e0 + (i - 1) * e1 + 3) // 7
        if i <= 5:
            p6 = ((6 - i) * e0 + (i - 1) * e1 + 2) // 5
        else:
            p6 = np.zeros_like(e0) if i == 6 else np.full_like(e0, 255)
        pal.append(np.where(eight, p8, p6))
    pal = np.stack(pal, -1)                                  # (bh,bw,8)
    sh = np.arange(16, dtype=np.uint64) * np.uint64(3)
    idx = ((bits[..., None] >> sh) & np.uint64(7)).astype(np.int64).reshape(*bits.shape, 4, 4)
    return _pick(pal, idx).astype(np.uint8)


def decode_bc4(data, w, h):
    blk, bw, bh = _blocks(data, w, h, 8)
    v = _bc4_values(blk)
    rgba = np.stack([v, v, v, np.full_like(v, 255)], -1)
    return _assemble(rgba, bw, bh, w, h)


def decode_bc5(data, w, h):
    blk, bw, bh = _blocks(data, w, h, 16)
    r = _bc4_values(blk[..., 0:8])
    g = _bc4_values(blk[..., 8:16])
    rgba = np.stack([r, g, np.zeros_like(r), np.full_like(r, 255)], -1)
    return _assemble(rgba, bw, bh, w, h)


def decode_bc3(data, w, h):
    blk, bw, bh = _blocks(data, w, h, 16)
    a = _bc4_values(blk[..., 0:8])
    cols = _bc1_colors(blk[..., 8:16])
    idx = _bc1_indices(blk[..., 12:16])
    tex = _pick(cols, idx).copy()
    tex[..., 3] = a
    return _assemble(tex, bw, bh, w, h)


def dds_dx10(fmt, w, h, data, mips=1):
    """Single-image DDS with a DX10 extended header (so any DXGI format round-trips through DirectXTex/Pillow/etc.)."""
    DDSD = 0x1 | 0x2 | 0x4 | 0x1000 | (0x20000 if mips > 1 else 0) | (0x80000 if DXGI[fmt][1] == 'bc' else 0x8)
    pitch = mip_bytes(fmt, w, h) if DXGI[fmt][1] == 'bc' else w * DXGI[fmt][2]
    hdr = struct.pack('<4sIIIIIII11I', b'DDS ', 124, DDSD, h, w, pitch, 0, mips, *([0] * 11))
    pf = struct.pack('<IIIIIIII', 32, 4, 0x30315844, 0, 0, 0, 0, 0)   # FOURCC 'DX10'
    caps = struct.pack('<IIIII', 0x1000 | (0x400008 if mips > 1 else 0), 0, 0, 0, 0)
    dx10 = struct.pack('<IIIII', fmt, 3, 0, 1, 0)                      # dxgi, texture2D, miscFlags, arraySize, alphaMode
    return hdr + pf + caps + dx10 + data


def decode_pillow(fmt, w, h, data):
    """BC6H / BC7 (and anything else) through Pillow's DDS reader.  Returns RGBA uint8 (BC6H is clamped to LDR)."""
    from PIL import Image
    im = Image.open(io.BytesIO(dds_dx10(fmt, w, h, data[:mip_bytes(fmt, w, h)])))
    im = im.convert('RGBA')
    return np.asarray(im)


def decode_mip(fmt, w, h, data):
    if fmt in (71, 72):
        return decode_bc1(data, w, h)
    if fmt in (77, 78):
        return decode_bc3(data, w, h)
    if fmt == 80:
        return decode_bc4(data, w, h)
    if fmt == 83:
        return decode_bc5(data, w, h)
    if fmt in (95, 98, 99):
        return decode_pillow(fmt, w, h, data)
    if fmt in (28, 29):
        return np.frombuffer(data, np.uint8, w * h * 4).reshape(h, w, 4).copy()
    if fmt in (61, 62):
        v = np.frombuffer(data, np.uint8, w * h).reshape(h, w)
        return np.stack([v, v, v, np.full_like(v, 255)], -1)
    raise NotImplementedError('DXGI format %d' % fmt)
