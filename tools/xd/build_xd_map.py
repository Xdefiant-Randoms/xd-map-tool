#!/usr/bin/env python3
import argparse
import hashlib
import json
import math
import os
import secrets
import sys
import time

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import buckets
import graphobject
import mmb
import sdf
import xtex
import zombies_package

WORLD = "71D852A85FB2F6030004321A380434F7"
WORLD_ROOT = "battlecat/baked_maps/" + WORLD.lower()
INCH = 0.0254
COLOUR_CAP, MASK_CAP = 1024, 512
BATCH_CELL = 64.0
MAP_HALF = 400.0
MAX_TRIS = 21000
FLOOR_CELL = 4.0
FLOOR_RADIUS = 160.0
BLOCKER = "hunter/graph objects/prop/ld_blockout_player_blocker.mgraphobject"
BLOCKER_INPUT = {103: True, 104: True, 112: False, 115: 1}
BASE_MAP = (0x1246CAC96388C822, 0x0006360D12FB0E72)
LOAD_LAYERS, UNLOAD_LAYERS = [32, 33, 53], [31, 54]

Image.MAX_IMAGE_PIXELS = None


AXES = np.array([[1, 0, 0], [0, 0, 1], [0, -1, 0]], dtype=np.float64)


def to_xd(points):
    return points @ AXES.T


def _blocks(img):
    h, w, c = img.shape
    return img.reshape(h // 4, 4, w // 4, 4, c).transpose(0, 2, 1, 3, 4).reshape(-1, 16, c)


def _bc1_colour(rgb):
    px = rgb.astype(np.float32)
    lo, hi = px.min(axis=1), px.max(axis=1)

    def to565(c):
        r = np.clip(np.round(c[:, 0] * 31 / 255), 0, 31).astype(np.uint16)
        g = np.clip(np.round(c[:, 1] * 63 / 255), 0, 63).astype(np.uint16)
        b = np.clip(np.round(c[:, 2] * 31 / 255), 0, 31).astype(np.uint16)
        return (r << 11) | (g << 5) | b

    def from565(v):
        r = ((v >> 11) & 31).astype(np.float32) * 255 / 31
        g = ((v >> 5) & 63).astype(np.float32) * 255 / 63
        b = (v & 31).astype(np.float32) * 255 / 31
        return np.stack([r, g, b], axis=1)

    c0, c1 = to565(hi), to565(lo)
    swap = c0 < c1
    c0, c1 = np.where(swap, c1, c0), np.where(swap, c0, c1)
    equal = c0 == c1
    c0 = np.where(equal & (c0 < 0xFFFF), c0 + 1, c0)
    c1 = np.where(equal & (c0 == 0xFFFF), c1 - 1, c1)
    p0, p1 = from565(c0), from565(c1)
    pal = np.stack([p0, p1, (2 * p0 + p1) / 3, (p0 + 2 * p1) / 3], axis=1)
    d = ((px[:, :, None, :] - pal[:, None, :, :]) ** 2).sum(axis=3)
    idx = d.argmin(axis=2).astype(np.uint32)
    bits = (idx << (2 * np.arange(16, dtype=np.uint32))).sum(axis=1).astype(np.uint32)
    out = np.zeros((len(px), 8), np.uint8)
    out[:, 0:2] = c0.astype('<u2').view(np.uint8).reshape(-1, 2)
    out[:, 2:4] = c1.astype('<u2').view(np.uint8).reshape(-1, 2)
    out[:, 4:8] = bits.astype('<u4').view(np.uint8).reshape(-1, 4)
    return out


def _bc3_alpha(a):
    av = a.astype(np.float32)
    a0, a1 = av.max(axis=1), av.min(axis=1)
    a0 = np.where(a0 == a1, np.minimum(a0 + 1, 255), a0)
    a1 = np.where(a0 == a1, a0 - 1, a1)
    levels = np.stack([a0, a1] + [((7 - i) * a0 + i * a1) / 7 for i in range(1, 7)], axis=1)
    idx = np.abs(av[:, :, None] - levels[:, None, :]).argmin(axis=2).astype(np.uint64)
    bits = (idx << (3 * np.arange(16, dtype=np.uint64))).sum(axis=1)
    out = np.zeros((len(av), 8), np.uint8)
    out[:, 0] = a0.astype(np.uint8)
    out[:, 1] = a1.astype(np.uint8)
    for k in range(6):
        out[:, 2 + k] = ((bits >> np.uint64(8 * k)) & np.uint64(0xFF)).astype(np.uint8)
    return out


def encode(img, alpha):
    h, w, _ = img.shape
    if h % 4 or w % 4:
        pad = np.zeros(((h + 3) // 4 * 4, (w + 3) // 4 * 4, 4), np.uint8)
        pad[:h, :w] = img
        pad[h:, :w] = img[h - 1:h, :w] if h else 0
        pad[:, w:] = pad[:, w - 1:w] if w else 0
        img = pad
    b = _blocks(img)
    colour = _bc1_colour(b[:, :, :3])
    if not alpha:
        return colour.tobytes()
    return np.concatenate([_bc3_alpha(b[:, :, 3]), colour], axis=1).tobytes()


def mip_chain(img):
    out = [img]
    while img.shape[0] > 1 or img.shape[1] > 1:
        h, w = max(1, img.shape[0] // 2), max(1, img.shape[1] // 2)
        img = np.asarray(Image.fromarray(img).resize((w, h), Image.BOX))
        out.append(img)
    return out


def pow2_fit(img, cap):
    h, w = img.shape[:2]
    p = lambda v: 1 << max(2, min(int(math.log2(cap)), int(round(math.log2(max(v, 4))))))
    nw, nh = p(w), p(h)
    if (nw, nh) != (w, h):
        img = np.asarray(Image.fromarray(img).resize((nw, nh), Image.LANCZOS))
    return img


def write_bc(path, img, alpha):
    mips = mip_chain(img)
    data = [encode(m, alpha) for m in mips]
    xtex.write_texture(path, 77 if alpha else 71, img.shape[1], img.shape[0], data, no_stream=True)


def load_rgba(path, cap):
    with Image.open(path) as im:
        im = im.convert("RGBA")
        if max(im.size) > cap:
            s = cap / max(im.size)
            im = im.resize((max(4, int(im.width * s)), max(4, int(im.height * s))), Image.LANCZOS)
        return np.asarray(im).copy()


def srgb_to_linear(c):
    c = c / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * np.power(c, 1 / 2.4) - 0.055) * 255.0


TEXTURE_CONVERSION_VERSION = 2
TEXTURE_SOURCES = ("colour", "normal", "gloss", "ao", "tint_map", "alpha_map", "reveal_map")


def material_cache_key(name, material):
    digest = hashlib.sha256()
    settings = {"version": TEXTURE_CONVERSION_VERSION, "colour_cap": COLOUR_CAP,
                "mask_cap": MASK_CAP, "name": name, "material": material}
    digest.update(json.dumps(settings, sort_keys=True, separators=(",", ":"), allow_nan=False).encode())
    for slot in TEXTURE_SOURCES:
        path = material.get(slot)
        if path:
            digest.update(slot.encode())
            with open(path, "rb") as stream:
                digest.update(hashlib.file_digest(stream, "sha256").digest())
    return digest.hexdigest()[:24]


class Materials:
    def __init__(self, mats, mount, prefix):
        self.mats, self.mount, self.prefix = mats, mount, prefix
        self.cache, self.files = {}, 0
        self.flat_n = self._shared("flat_n", lambda: np.dstack([np.zeros((4, 4)), np.full((4, 4), 128),
                                                             np.full((4, 4), 255), np.full((4, 4), 128)]).astype(np.uint8), True)
        self.plain_m = self._shared("plain_m", lambda: np.dstack([np.zeros((4, 4)), np.full((4, 4), 180),
                                                               np.zeros((4, 4)), np.full((4, 4), 255)]).astype(np.uint8), False)

    def _game(self, name):
        return "%s/tex/%s.dds" % (self.prefix, name)

    def _local(self, game):
        return os.path.join(self.mount, *game.split("/"))

    def _shared(self, name, make, alpha):
        game = self._game(name)
        path = self._local(game)
        if not os.path.exists(path):
            write_bc(path, make(), alpha)
        return game

    def binding(self, name):
        if name in self.cache:
            return self.cache[name]
        m = self.mats.get(name) or {}
        blend = m.get("blend", "opaque")
        if m.get("hidden") or blend in ("multiply", "add"):
            self.cache[name] = None
            return None
        key = material_cache_key(name, m)
        d, n, mm = self._game(key + "_d"), self._game(key + "_n"), self._game(key + "_m")
        if not os.path.exists(self._local(d)):
            self._colour(m, self._local(d), blend)
        if m.get("normal") and not os.path.exists(self._local(n)):
            try:
                self._normal(m, self._local(n))
            except Exception as e:
                print("  normal %s: %s" % (name, e))
                n = self.flat_n
        elif not m.get("normal"):
            n = self.flat_n
        if m.get("gloss") and not os.path.exists(self._local(mm)):
            try:
                self._mask(m, self._local(mm))
            except Exception as e:
                print("  gloss %s: %s" % (name, e))
                mm = self.plain_m
        elif not m.get("gloss"):
            mm = self.plain_m
        out = {"textures": {"Color": d, "Normal": n, "Material": mm},
               "blend": "blend" if blend == "blend" else "alpha_test" if blend == "alpha_test" else "opaque"}
        if blend != "blend" and (m.get("vertex_colour") or m.get("vertex_alpha")):
            out["shader"] = "battlecat/shaders/px_basic_vertexcolor_multi.mshader"
        self.cache[name] = out
        return out

    def _colour(self, m, path, blend):
        src = m.get("colour")
        tinted = m.get("tinted")
        tint = np.array(m.get("tint", [1, 1, 1]), np.float32)
        if src and os.path.exists(src):
            img = load_rgba(src, COLOUR_CAP)
        else:
            c = linear_to_srgb(tint if tinted else np.array([0.5, 0.5, 0.5]))
            img = np.empty((4, 4, 4), np.uint8)
            img[..., :3] = c.astype(np.uint8)
            img[..., 3] = 255
            tinted = False
        rgb = img[..., :3].astype(np.float32)
        if tinted:
            if m.get("tint_map") and os.path.exists(m["tint_map"]):
                mask = load_rgba(m["tint_map"], COLOUR_CAP)
                mask = np.asarray(Image.fromarray(mask).resize((img.shape[1], img.shape[0]), Image.BILINEAR))[..., 0] / 255.0
            elif m.get("tint_from_colour_alpha"):
                mask = img[..., 3] / 255.0
            else:
                mask = np.ones(img.shape[:2], np.float32)
            lin = srgb_to_linear(rgb) * (1 - mask[..., None] + mask[..., None] * tint[None, None, :])
            rgb = linear_to_srgb(lin)
        out = np.empty_like(img)
        out[..., :3] = np.clip(np.round(rgb), 0, 255).astype(np.uint8)
        if blend == "opaque":
            out[..., 3] = 255
        else:
            if m.get("alpha_map") and os.path.exists(m["alpha_map"]):
                a = load_rgba(m["alpha_map"], COLOUR_CAP)
                a = np.asarray(Image.fromarray(a).resize((img.shape[1], img.shape[0]), Image.BILINEAR))[..., 0]
            elif not m.get("tint_from_colour_alpha"):
                a = img[..., 3]
            else:
                a = np.full(img.shape[:2], 255, np.uint8)
            out[..., 3] = np.clip(a.astype(np.float32) * float(m.get("alpha_scalar", 1.0)), 0, 255).astype(np.uint8)
        out = pow2_fit(out, COLOUR_CAP)
        write_bc(path, out, alpha=blend != "opaque")
        self.files += 1

    def _normal(self, m, path):
        img = load_rgba(m["normal"], MASK_CAP)
        out = np.empty_like(img)
        out[..., 3] = img[..., 0]
        out[..., 1] = img[..., 1]
        out[..., 0] = 0
        if m.get("ao") and os.path.exists(m["ao"]):
            ao = load_rgba(m["ao"], MASK_CAP)
            out[..., 2] = np.asarray(Image.fromarray(ao).resize((img.shape[1], img.shape[0]), Image.BILINEAR))[..., 0]
        else:
            out[..., 2] = 255
        write_bc(path, pow2_fit(out, MASK_CAP), alpha=True)
        self.files += 1

    def _mask(self, m, path):
        img = load_rgba(m["gloss"], MASK_CAP)
        out = np.zeros_like(img)
        out[..., 1] = 255 - img[..., 1]
        out[..., 3] = 255
        write_bc(path, pow2_fit(out, MASK_CAP), alpha=False)
        self.files += 1


def tangents_np(P, N, UV, I):
    tri = I.reshape(-1, 3)
    p0, p1, p2 = P[tri[:, 0]], P[tri[:, 1]], P[tri[:, 2]]
    u0, u1, u2 = UV[tri[:, 0]], UV[tri[:, 1]], UV[tri[:, 2]]
    e1, e2 = p1 - p0, p2 - p0
    d1, d2 = u1 - u0, u2 - u0
    det = d1[:, 0] * d2[:, 1] - d2[:, 0] * d1[:, 1]
    ok = np.abs(det) > 1e-20
    r = np.where(ok, 1.0 / np.where(ok, det, 1.0), 0.0)[:, None]
    T = (e1 * d2[:, 1:2] - e2 * d1[:, 1:2]) * r
    B = (e2 * d1[:, 0:1] - e1 * d2[:, 0:1]) * r
    tan = np.zeros_like(P)
    bit = np.zeros_like(P)
    for k in range(3):
        np.add.at(tan, tri[:, k], T)
        np.add.at(bit, tri[:, k], B)
    t = tan - N * (N * tan).sum(1, keepdims=True)
    small = (t * t).sum(1) < 1e-20
    alt = np.cross(N, np.where(np.abs(N[:, 1:2]) < 0.9, [[0.0, 1.0, 0.0]], [[1.0, 0.0, 0.0]]))
    t = np.where(small[:, None], alt, t)
    t /= np.maximum(np.linalg.norm(t, axis=1, keepdims=True), 1e-20)
    w = np.where((np.cross(t, N) * bit).sum(1) <= 0.0, 1.0, -1.0)
    return t, w


def build_mesh(name, P, N, UV, I, C=None):
    n = len(P)
    m = mmb.Mesh(name)
    m.bmin, m.bmax = tuple(P.min(0)), tuple(P.max(0))
    c = (P.min(0) + P.max(0)) * 0.5
    m.center = tuple(c)
    m.radius_origin = float(np.linalg.norm(P, axis=1).max())
    m.radius_center = float(np.linalg.norm(P - c, axis=1).max())
    m.radius_xz = float(np.hypot(P[:, 0] - c[0], P[:, 2] - c[2]).max())
    m.flags = 0
    m.lod_select = 0xF0000000
    m.v118 = 0
    uv_float = float(np.abs(UV).max(initial=0.0)) > 7.999
    uv_scale = 0.0 if uv_float else (mmb.POS_SNORM if float(np.abs(UV).max(initial=0.0)) <= 1.0 else 4096.0)
    m.elements = [mmb.Element(0x06, mmb.USAGE_POSITION, 0x00), mmb.Element(mmb.FMT_SNORM8X4, mmb.USAGE_NORMAL, 0x80),
                  mmb.Element(mmb.FMT_SNORM8X4, mmb.USAGE_TANGENT, 0x80),
                  mmb.Element(0x08 if uv_float else mmb.FMT_UV, mmb.USAGE_TEXCOORD, 0x80)]
    if C is not None:
        m.elements.append(mmb.Element(0x0E, mmb.USAGE_COLOR, 0x80))
    m.uv_scale_bits = [mmb._f2u(uv_scale)]
    tri = I.reshape(-1, 3)
    wa = 0.5 * np.linalg.norm(np.cross(P[tri[:, 1]] - P[tri[:, 0]], P[tri[:, 2]] - P[tri[:, 0]]), axis=1).sum()
    du, dv = UV[tri[:, 1]] - UV[tri[:, 0]], UV[tri[:, 2]] - UV[tri[:, 0]]
    ua = 0.5 * np.abs(du[:, 0] * dv[:, 1] - du[:, 1] * dv[:, 0]).sum()
    m.uv_density = [mmb._f2u(math.sqrt(wa / ua) if ua > 1e-12 and wa > 0 else 1.0)]
    offs, acc = [], [0, 0]
    for e in m.elements:
        offs.append(acc[e.stream])
        acc[e.stream] += mmb.FORMATS[e.fmt][1]
    m.stride0, m.stride1 = acc
    lod = mmb.Lod()
    lod.vcount, lod.icount = n, len(I)
    m.lods = [lod]
    m.layout()
    blob = bytearray(b"\xff" * lod.size)
    s1 = lod.s1_off - lod.dest
    io = lod.i_off - lod.dest
    st0 = np.frombuffer(blob, np.uint8, n * m.stride0, 0).reshape(n, m.stride0)
    st1 = np.frombuffer(blob, np.uint8, n * m.stride1, s1).reshape(n, m.stride1)
    T, tw = tangents_np(P, N, UV, I)
    st0[:, offs[0]:offs[0] + 12] = P.astype('<f4').view(np.uint8).reshape(n, 12)
    if C is not None:
        if C.shape != (n, 4) or C.dtype != np.uint8:
            raise mmb.MmbError("vertex colours must be uint8 RGBA for every vertex")
        st1[:, offs[4]:offs[4] + 4] = C
    nrm = np.empty((n, 4), 'i1')
    nrm[:, :3] = np.clip(np.round(N * 127), -127, 127)
    nrm[:, 3] = -1
    st1[:, offs[1]:offs[1] + 4] = nrm.view(np.uint8).reshape(n, 4)
    tan = np.empty((n, 4), 'i1')
    tan[:, :3] = np.clip(np.round(T * 127), -127, 127)
    tan[:, 3] = np.where(tw >= 0, 127, -127)
    st1[:, offs[2]:offs[2] + 4] = tan.view(np.uint8).reshape(n, 4)
    if uv_float:
        st1[:, offs[3]:offs[3] + 8] = UV.astype('<f4').view(np.uint8).reshape(n, 8)
    else:
        uv = np.clip(np.round(UV * uv_scale), -32767, 32767).astype('<i2')
        st1[:, offs[3]:offs[3] + 4] = uv.view(np.uint8).reshape(n, 4)
    blob[io:io + 2 * len(I)] = I.astype('<u2').tobytes()
    lod.blob = bytes(blob)
    return m


def write_mmb(path, name, P, N, UV, I, C=None):
    model = mmb.build_model(build_mesh(name, P, N, UV, I, C))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(model.serialize())


def split(I, max_tris=MAX_TRIS):
    tri = I.reshape(-1, 3)
    for s in range(0, len(tri), max_tris):
        part = tri[s:s + max_tris]
        ids, inv = np.unique(part.ravel(), return_inverse=True)
        yield ids, inv.astype(np.uint32)


class Geometry:
    def __init__(self, path):
        self.data = np.memmap(path, np.uint8, "r")

    def mesh(self, rec):
        o, n, k = rec["offset"], rec["vertices"], rec["indices"]
        P = np.frombuffer(self.data, '<f4', n * 3, o).reshape(n, 3).astype(np.float64)
        o += n * 12
        N = np.frombuffer(self.data, '<f4', n * 3, o).reshape(n, 3).astype(np.float64)
        o += n * 12
        UV = np.frombuffer(self.data, '<f4', n * 2, o).reshape(n, 2).astype(np.float64)
        o += n * 8
        C = np.frombuffer(self.data, np.uint8, n * 4, o).reshape(n, 4).copy()
        o += n * 4
        I = np.frombuffer(self.data, '<u4', k, o).astype(np.int64)
        return P, N, UV, I, C


def emit_model(mount, prefix, key, parts, materials, stats):
    bindings = {}
    for material, P, N, UV, I, C in parts:
        b = materials.binding(material)
        if not b or len(I) < 3:
            continue
        source_material = materials.mats.get(material, {})
        C = C.copy()
        if not source_material.get("vertex_colour"):
            C[:, :3] = 255
        if not source_material.get("vertex_alpha") and not source_material.get("reveal_map"):
            C[:, 3] = 255
        N = N / np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-12)
        for ids, local in split(I):
            mesh_name = "m%d" % len(bindings)
            game = "%s/mdl/%s/%s.mmb" % (prefix, key, mesh_name)
            try:
                write_mmb(os.path.join(mount, *game.split("/")), mesh_name, P[ids], N[ids], UV[ids], local, C[ids])
            except mmb.MmbError as e:
                stats["mesh_errors"] += 1
                print("  mesh %s/%s: %s" % (key, mesh_name, e))
                continue
            bindings[mesh_name] = dict(b, model=game)
            stats["meshes"] += 1
    if not bindings:
        return None
    game = "%s/mdl/%s.mgraphobject" % (prefix, key)
    graphobject.write_graphobject(os.path.join(mount, *game.split("/")), bindings[next(iter(bindings))]["model"], bindings,
                                  game_path=game)
    return game


def write_custom_map(path, name, map_uid, tag_index, centre, markers, zombie_content=None):
    import struct
    uid = lambda h: struct.pack("<QQ", int(h[:16], 16), int(h[16:], 16))
    rows = []
    for cls, p in markers:
        teams = (0,) if cls.startswith("mp_ctf_spawn_allies") else (1,) if cls.startswith("mp_ctf_spawn_axis") \
            else (0, 1) if cls in ("mp_spawn_point", "mp_dom_spawn") else ()
        rows += [(t, p) for t in teams]
    load = LOAD_LAYERS + [int(tag_index)]
    out = bytearray(b"XDCM" + struct.pack("<I", 4 if zombie_content else 1))
    out += struct.pack("<H", len(name.encode())) + name.encode()
    out += uid(WORLD) + uid(map_uid) + struct.pack("<QQ", *BASE_MAP)
    out += struct.pack("<I%di" % len(load), len(load), *load)
    out += struct.pack("<I%di" % len(UNLOAD_LAYERS), len(UNLOAD_LAYERS), *UNLOAD_LAYERS)
    out += struct.pack("<3f", *centre)
    out += struct.pack("<I", len(rows))
    for team, p in rows:
        out += struct.pack("<IQ3f", team, 0xFFFFFFFFFFFFFFFF, *p)
    if zombie_content:
        filename, digest = zombies_package.install_package(zombie_content, os.path.dirname(os.path.abspath(path)))
        out += struct.pack("<HH", 0, 0)
        encoded = filename.encode("utf-8")
        out += struct.pack("<H", len(encoded)) + encoded + digest
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "wb") as f:
        f.write(out)
    print("dedi map file %s: %d spawn rows, layers load %s unload %s" % (path, len(rows), load, UNLOAD_LAYERS))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dump")
    ap.add_argument("mount")
    ap.add_argument("--name", default="nuketown84")
    ap.add_argument("--limit", type=int, default=0, help="first N models only (quick test)")
    ap.add_argument("--dedi-maps", default="", help="xd_dedi's maps folder: also write <name>.xdcustom there")
    ap.add_argument("--zombies-package", default="", help="compiled .xdmap Zombies package; requires --dedi-maps and matching map UID/world placement")
    a = ap.parse_args()
    if a.zombies_package and not a.dedi_maps:
        ap.error("--zombies-package requires --dedi-maps")
    zombie_content = zombies_package.inspect_package(a.zombies_package) if a.zombies_package else None
    started = time.time()
    scene = json.load(open(os.path.join(a.dump, "scene.json")))
    geo = Geometry(os.path.join(a.dump, "geometry.bin"))
    meta_path = os.path.join(a.dump, "xd_meta.json")
    meta = json.load(open(meta_path)) if os.path.exists(meta_path) else {}
    map_uid = meta.get("map_uid") or (zombie_content["uid"] if zombie_content else "FF" + secrets.token_hex(15).upper())
    prefix = "custom/%s" % a.name.lower()
    materials = Materials(scene["materials"], a.mount, prefix)
    stats = {"meshes": 0, "mesh_errors": 0}

    header_bytes = sdf.read_asset(WORLD_ROOT + "/_header.mbakedlevel")[1]
    loadtime_bytes = sdf.read_asset(WORLD_ROOT + "/_loadtimesections.mbakedlevel")[1]
    rx, rz = buckets.free_region(buckets.Header.parse(header_bytes), 800, 800)
    spawns = [m for m in scene["markers"] if "spawn" in m["classname"]]
    centre = np.mean([m["origin"] for m in spawns], axis=0) if spawns else np.zeros(3)
    centre_xd = to_xd(centre[None, :])[0] * INCH
    offset = np.array([rx + 400.0, 20.0 - centre_xd[1], rz]) - np.array([centre_xd[0], 0.0, centre_xd[2]])
    if zombie_content:
        zombies_package.verify_placement(zombie_content, map_uid, WORLD, offset)
        zombies_package.check_world_targets(zombie_content, a.dedi_maps)
    print("map uid %s, region (%d, %d), offset %s" % (map_uid, rx, rz, np.round(offset, 2)))

    def in_box(x, z):
        return (np.abs(x - (rx + MAP_HALF)) < MAP_HALF) & (np.abs(z - rz) < MAP_HALF)

    graph_of, radius_of = {}, {}
    names = sorted(scene["models"])
    if a.limit:
        names = names[:a.limit]
    for i, name in enumerate(names):
        model = scene["models"][name]
        parts = []
        for rec in model["meshes"]:
            P, N, UV, I, C = geo.mesh(rec)
            parts.append((rec["material"], to_xd(P) * INCH, to_xd(N), UV, I, C))
        key = "".join(ch if ch.isalnum() or ch in "_-" else "_" for ch in name.lower())[:80]
        g = emit_model(a.mount, prefix, key, parts, materials, stats)
        if g:
            graph_of[name] = g
            radius_of[name] = float(model.get("radius", 100.0)) * INCH
        if i % 50 == 0:
            print("models %d/%d  meshes %d  textures %d  (%.0f s)" % (i, len(names), stats["meshes"], materials.files, time.time() - started),
                  flush=True)

    placements = []
    for inst in scene["instances"]:
        g = graph_of.get(inst["model"])
        if not g:
            continue
        m = np.array(inst["m"], np.float64).reshape(3, 4)
        r = AXES @ m[:, :3] @ AXES.T
        t = AXES @ m[:, 3] * INCH + offset
        if not in_box(t[0], t[2]):
            continue
        rows = [tuple(r[i]) + (t[i],) for i in range(3)]
        pos, quat, scale = buckets.rows_to_trs(rows)
        placements.append({"graphobject_path": g, "position": pos, "rotation": quat, "scale": scale[0],
                           "radius": radius_of[inst["model"]] * scale[0]})

    if not a.limit:
        cells = {}
        floor = {}
        for rec in scene["batches"]:
            P, N, UV, I, C = geo.mesh(rec)
            Pw = to_xd(P) * INCH + offset
            Nw = to_xd(N)
            if rec["material"] == "terrain_near":
                near = np.hypot(Pw[:, 0] - (rx + 400.0), Pw[:, 2] - rz) < FLOOR_RADIUS
                for (cx, cz), y in zip(np.floor(Pw[near][:, [0, 2]] / FLOOR_CELL).astype(np.int64), Pw[near][:, 1]):
                    floor.setdefault((int(cx), int(cz)), []).append(float(y))
            tri = I.reshape(-1, 3)
            cen = Pw[tri].mean(axis=1)
            keep = in_box(cen[:, 0], cen[:, 2])
            cid = np.floor(cen[:, [0, 2]] / BATCH_CELL).astype(np.int64)
            for c in {tuple(x) for x in cid[keep]}:
                sel = keep & (cid[:, 0] == c[0]) & (cid[:, 1] == c[1])
                cells.setdefault(c, []).append((rec["material"], Pw, Nw, UV, tri[sel].ravel(), C))
        for c, parts in cells.items():
            origin = np.array([(c[0] + 0.5) * BATCH_CELL, 0.0, (c[1] + 0.5) * BATCH_CELL])
            local = []
            for material, Pw, N, UV, I, C in parts:
                ids = np.unique(I)
                remap = np.full(len(Pw), -1, np.int64)
                remap[ids] = np.arange(len(ids))
                Pl = Pw[ids] - origin
                local.append((material, Pl, N[ids], UV[ids], remap[I], C[ids]))
            key = "cell_%d_%d" % c
            g = emit_model(a.mount, prefix, key, local, materials, stats)
            if g:
                ext = max(float(np.abs(p[1]).max()) for p in local)
                placements.append({"graphobject_path": g, "position": tuple(origin), "rotation": (0, 0, 0, 1), "scale": 1.0,
                                   "radius": max(ext, BATCH_CELL)})
        print("static cells: %d" % len(cells))

        for (cx, cz), ys in floor.items():
            top = float(np.median(ys))
            placements.append({"graphobject_path": BLOCKER, "position": (cx * FLOOR_CELL, top - 1.0, cz * FLOOR_CELL),
                               "rotation": (0, 0, 0, 1), "scale": (FLOOR_CELL, 1.0, FLOOR_CELL), "radius": FLOOR_CELL,
                               "graph_input": BLOCKER_INPUT, "name": "xd_floor"})
        print("floor blockers: %d" % len(floor))

    h, lt, info = buckets.add_layer(header_bytes, loadtime_bytes, placements, a.mount, map_uid=map_uid, tag=map_uid)
    problems = buckets.validate(h, lt)
    world_dir = os.path.join(a.mount, *WORLD_ROOT.split("/"))
    with open(os.path.join(world_dir, "_header.mbakedlevel"), "wb") as f:
        f.write(h)
    with open(os.path.join(world_dir, "_loadtimesections.mbakedlevel"), "wb") as f:
        f.write(lt)

    def xd_point(p):
        return list(to_xd(np.array(p, np.float64)[None, :])[0] * INCH + offset)

    meta = {"name": a.name, "map_uid": map_uid, "world_uid": WORLD, "stream_tag": map_uid, "tag_index": info.get("tag_index"),
            "offset": list(offset), "region": [rx, rz], "placements": len(placements), "tiles": info["tiles"],
            "buckets": info["buckets"], "problems": problems,
            "markers": [{"classname": m["classname"], "position": xd_point(m["origin"]), "yaw_deg": m["angles"][1] + 90.0}
                        for m in scene["markers"]]}
    json.dump(meta, open(meta_path, "w"), indent=1)
    if a.dedi_maps:
        write_custom_map(os.path.join(a.dedi_maps, a.name.lower() + ".xdcustom"), a.name, map_uid, info.get("tag_index"),
                         xd_point(centre), [(m["classname"], xd_point(m["origin"])) for m in scene["markers"]], zombie_content)
    print("placements %d in %d tiles / %d buckets, tag index %s, meshes %d (%d errors), textures %d, %.0f s"
          % (len(placements), info["tiles"], info["buckets"], info.get("tag_index"), stats["meshes"], stats["mesh_errors"],
             materials.files, time.time() - started))
    if problems:
        print("VALIDATE:", problems[:10])


if __name__ == "__main__":
    main()
