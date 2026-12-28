import json
import mmap
import os
import struct
import sys

import ffread

ZONE = ffread.ZONE
INCH_TO_CM = 2.54
FF64 = 0xFFFFFFFFFFFFFFFF


class XpakFile:
    def __init__(self, stem):
        self.stem = stem
        self.f = open(os.path.join(ZONE, stem + ".xpak"), "rb")
        self.mm = mmap.mmap(self.f.fileno(), 0, access=mmap.ACCESS_READ)
        hdr = self.mm[:0x6000]
        if hdr[:4] != b"KAPI":
            raise ValueError(stem + ": not an xpak")
        self.bits = struct.unpack_from("<I", hdr, 0x14)[0]
        nsub = struct.unpack_from("<I", hdr, 0x28)[0]
        self.count, self.index_off = struct.unpack_from("<QQ", hdr, 0x7A0)
        self.subs = [struct.unpack_from("<H", hdr, 0x808 + 11 * i)[0] for i in range(nsub)]

    def find(self, key):
        lo, hi, mm, base = 0, self.count - 1, self.mm, self.index_off
        while lo <= hi:
            mid = (lo + hi) >> 1
            k = struct.unpack_from("<Q", mm, base + 16 * mid)[0]
            if k == key:
                lo_dw, hi_dw = struct.unpack_from("<II", mm, base + 16 * mid + 8)
                sub = hi_dw >> (32 - self.bits)
                off = (hi_dw & ((1 << (32 - self.bits)) - 1)) << 7
                return dict(size=(lo_dw >> 1) & 0x3FFFFFFF, xsub=self.subs[sub], offset=off, flag_a=lo_dw & 1, flag_b=lo_dw >> 31)
            if k < key:
                lo = mid + 1
            else:
                hi = mid - 1
        return None


class Xpaks:

    def __init__(self, order=("mp_postship", "mp_initial", "wzmp", "core", "zm_postship", "cp_1")):
        stems = [f[:-5] for f in sorted(os.listdir(ZONE)) if f.endswith(".xpak")]
        self.order = [s for s in order if s in stems] + [s for s in stems if s not in order]
        self.open = {}

    def get(self, stem):
        if stem not in self.open:
            self.open[stem] = XpakFile(stem)
        return self.open[stem]

    def read_blob(self, key):
        for stem in self.order:
            x = self.get(stem)
            e = x.find(key)
            if e:
                with open(os.path.join(ZONE, "%s-%05d.xsub" % (stem, e["xsub"])), "rb") as f:
                    f.seek(e["offset"])
                    return stem, e, f.read(e["size"])
        return None, None, None


def inflate_blob(blob, raw_size, compressed=True):
    if not compressed:
        return bytes(blob[:raw_size])
    out = bytearray()
    seg = 0
    while seg * 0x100000 < len(blob):
        base = seg * 0x100000
        n, raw_before = struct.unpack_from("<2I", blob, base)
        if n == 0 or raw_before != len(out):
            break
        table = struct.unpack_from("<%dI" % n, blob, base + 8)
        pos = base + max(0x80, 8 + 4 * n)
        for t in table:
            size, codec = t & 0xFFFFFF, t >> 24
            if codec in (8, 9):
                raw_len = struct.unpack_from("<I", blob, pos)[0]
                out += ffread.oodle_decompress(blob[pos + 4:pos + size], raw_len)
            elif codec == 0:
                out += blob[pos:pos + size]
            else:
                raise ValueError("unsupported chunk codec %d" % codec)
            pos += size
        seg += 1
    if len(out) != raw_size:
        raise ValueError("inflated %d bytes, buffer says %d" % (len(out), raw_size))
    return bytes(out)


class GfxBuffer:

    def __init__(self, b):
        self.flags, self.vertex_count, self.count2, self.index_count = struct.unpack_from("<4I", b, 0)
        self.count5, self.count6 = struct.unpack_from("<2I", b, 0x14)
        self.size = struct.unpack_from("<I", b, 0x28)[0]
        (self.off_pos, self.off_nonpos, self.off_index, self.off_stream2,
         self.off_extra5, self.off_extra6) = struct.unpack_from("<6I", b, 0x2C)
        self.streamed = bool(self.flags & 1)

    @property
    def nonpos_stride(self):
        if self.flags & 0x80:
            return 40
        return 24 if self.flags & 0x40 else 16


class Surface:

    def __init__(self, b):
        self.vert_count, self.tri_count = struct.unpack_from("<HH", b, 2)
        self.first_vertex, self.first_index = struct.unpack_from("<II", b, 8)
        self.buffer_ptr, self.tree_ptr, self.block96_ptr, self.extra = struct.unpack_from("<4Q", b, 0x10)


class MeshHeader:

    def __init__(self, b):
        (self.name_hash, self.surfaces_ptr, self.buffer_ptr, self.block96_ptr, self.key) = struct.unpack_from("<5Q", b, 0)
        self.f38 = struct.unpack_from("<f", b, 0x38)[0]
        self.num_surfaces, self.u16_3e = struct.unpack_from("<HH", b, 0x3C)


def half(h):
    return struct.unpack("<e", struct.pack("<H", h))[0]


def unpack_1010102(v):
    return ((v & 0x3FF) - 512) / 511.0, (((v >> 10) & 0x3FF) - 512) / 511.0, (((v >> 20) & 0x3FF) - 512) / 511.0, v >> 30


def decode_buffer(buf, gb):
    vc, ic = gb.vertex_count, gb.index_count
    pos = [struct.unpack_from("<3f", buf, gb.off_pos + 12 * i) for i in range(vc)]
    stride = gb.nonpos_stride
    colours, uvs, normals, tangents = [], [], [], []
    for i in range(vc):
        o = gb.off_nonpos + stride * i
        c, uvw, nrm, tan = struct.unpack_from("<IIII", buf, o)
        colours.append(c)
        uvs.append((half(uvw & 0xFFFF), half(uvw >> 16)))
        normals.append(unpack_1010102(nrm)[:3])
        tangents.append(unpack_1010102(tan))
    idx = list(struct.unpack_from("<%dH" % ic, buf, gb.off_index))
    return dict(positions=pos, colours=colours, uvs=uvs, normals=normals, tangents=tangents, indices=idx)


def surface_triangles(decoded, surf, flip=True):
    idx = decoded["indices"]
    out = []
    for t in range(surf.tri_count):
        a, b, c = idx[surf.first_index + 3 * t: surf.first_index + 3 * t + 3]
        a, b, c = surf.first_vertex + a, surf.first_vertex + b, surf.first_vertex + c
        out.append((c, b, a) if flip else (a, b, c))
    return out


def read_mesh_offline(stream, off):
    hdr = MeshHeader(stream.read(off, 64))
    gb = GfxBuffer(stream.read(off + 64, 464))
    sb = stream.read(off + 64 + 464, 48 * hdr.num_surfaces)
    surfs = [Surface(sb[48 * i:48 * i + 48]) for i in range(hdr.num_surfaces)]
    return hdr, gb, surfs


def read_mesh_live(game, mesh_addr):
    hdr = MeshHeader(game.read(mesh_addr, 64))
    gb = GfxBuffer(game.read(hdr.buffer_ptr, 464))
    sb = game.read(hdr.surfaces_ptr, 48 * hdr.num_surfaces)
    surfs = [Surface(sb[48 * i:48 * i + 48]) for i in range(hdr.num_surfaces)]
    return hdr, gb, surfs


def compare_with_cast(dec, surfs, cm):
    bad = []
    for si, (surf, cmesh) in enumerate(zip(surfs, cm)):
        v0 = surf.first_vertex
        for k in range(0, surf.vert_count, max(1, surf.vert_count // 40)):
            px = [c * INCH_TO_CM for c in dec["positions"][v0 + k]]
            gp = cmesh.positions[k]
            if max(abs(a - b) for a, b in zip(px, gp)) > 1e-3 * max(1.0, max(abs(c) for c in gp)):
                bad.append(("pos", si, k, px, gp)); break
            if cmesh.uvs:
                u, v = dec["uvs"][v0 + k]
                if abs(u - cmesh.uvs[k][0]) > 1e-3 or abs(v - cmesh.uvs[k][1]) > 1e-3:
                    bad.append(("uv", si, k, (u, v), cmesh.uvs[k])); break
            if cmesh.normals:
                n = dec["normals"][v0 + k]
                if max(abs(a - b) for a, b in zip(n, cmesh.normals[k])) > 5e-3:
                    bad.append(("normal", si, k, n, cmesh.normals[k])); break
            if cmesh.colours and dec["colours"][v0 + k] != cmesh.colours[k]:
                bad.append(("colour", si, k, hex(dec["colours"][v0 + k]), hex(cmesh.colours[k]))); break
        local = [(a - v0, b - v0, c - v0) for a, b, c in surface_triangles(dec, surf, flip=True)]
        if local != cmesh.tris:
            bad.append(("tris", si, sum(1 for x, y in zip(local, cmesh.tris) if x != y), len(local), len(cmesh.tris)))
    return bad


def validate(zone="mp_nuketown6.ff", limit=None, verbose=False):
    import castref
    meshes_json = "meshes_%s.json" % os.path.splitext(zone)[0]
    if not os.path.exists(meshes_json):
        import ff_meshes
        _s, ms = ff_meshes.scan(zone)
        json.dump(ms, open(meshes_json, "w"))
    ms = json.load(open(meshes_json))
    stream = ffread.Stream(os.path.join(ZONE, zone))
    xp = Xpaks()
    root = r"E:\Tools\Tools\Greyhound-kxboo\exports\nuketown84\assets\models_vc"

    by_sig = {}
    for m in ms:
        sb = stream.read(m["off"] + 64 + 464, 48 * m["nsurf"])
        sig = tuple(struct.unpack_from("<HH", sb, 48 * i + 2) for i in range(m["nsurf"]))
        by_sig.setdefault(sig, []).append(m)

    results = dict(models=0, ok=0, no_match=0, ambiguous=0, no_blob=0, mismatch=[])
    for name in sorted(os.listdir(root)):
        p = os.path.join(root, name, name + ".cast")
        if not os.path.exists(p) or os.path.getsize(p) > 4_000_000:
            continue
        cm, _mats = castref.load_meshes(p)
        sig = tuple((len(m.positions), len(m.tris)) for m in cm)
        cands = by_sig.get(sig, [])
        results["models"] += 1
        if not cands:
            results["no_match"] += 1
            continue
        if len({c["key"] for c in cands}) > 1:
            results["ambiguous"] += 1
        best = None
        for m in {c["key"]: c for c in cands}.values():
            hdr, gb, surfs = read_mesh_offline(stream, m["off"])
            stem, entry, blob = xp.read_blob(hdr.key)
            if blob is None:
                continue
            raw = inflate_blob(blob, gb.size, bool(entry["flag_a"]))
            dec = decode_buffer(raw, gb)
            bad = compare_with_cast(dec, surfs, cm)
            if best is None or len(bad) < len(best[0]):
                best = (bad, gb, stem, blob)
            if not bad:
                break
        if best is None:
            results["no_blob"] += 1
            continue
        bad, gb, stem, blob = best
        if bad:
            results["mismatch"].append((name, bad[:3]))
        else:
            results["ok"] += 1
        if verbose:
            print(name, "flags=%#x stride=%d xpak=%s blob=%d" % (gb.flags, gb.nonpos_stride, stem, len(blob)), "OK" if not bad else bad[:2])
        if limit and results["models"] >= limit:
            break
    return results


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "validate"
    if cmd == "validate":
        r = validate(sys.argv[2] if len(sys.argv) > 2 else "mp_nuketown6.ff", verbose="-v" in sys.argv)
        print({k: v for k, v in r.items() if k != "mismatch"})
        for name, bad in r["mismatch"][:15]:
            print("MISMATCH", name, bad)
