#!/usr/bin/env python
"Cold War (T9) XSkeleton decoder and multi-bone collision posing - clean-room prototype."
import argparse
import json
import os
import struct

import numpy as np

import ffread

ZONE_FF = "mp_nuketown6.ff"
SKELETON_SIZE = 88
CAPTURE_MODELS = r"E:\Tools\Tools\Greyhound-kxboo\exports\nuketown84_v2\assets\models"
MASK60 = (1 << 60) - 1

DEFAULT_MODELS = [
    "me_curb_trash_01", "un_office_pen_pencil_holder_01", "p8_news_ren_cigarette_bright",
    "z_test_wooden_piece_3_destp_d", "veh_t9_mil_us_truck_m35_canvas",
    "p9_nt6_mannequin_female_01_standing_headless", "p9_nt6_mannequin_male_01_sitting_headless",
    "xmodel_273954a87d283ce", "xmodel_429498b396b39b7",
]


class Skeleton:

    def __init__(self, off, A, B, C):
        self.off, self.A, self.B, self.C = off, A, B, C
        self.N = A + B

    def parent(self, k):
        return -1 if k < self.C else k - int(self.parent_delta[k - self.C])


def read_skeleton(stream, off):
    head = stream.read(off, SKELETON_SIZE)
    A, B, C = struct.unpack_from("<3H", head, 0x48)
    N, P = A + B, A + B - C
    size = 4 * N + 8 * B + 2 * P + 8 * P + 16 * P + N + 32 * N + 40 * B
    data = stream.read(off + SKELETON_SIZE, size)
    sk = Skeleton(off, A, B, C)
    pos = 0

    def take(n):
        nonlocal pos
        r = data[pos:pos + n]
        pos += n
        return r

    sk.name_id = np.frombuffer(take(4 * N), "<u4")
    sk.bone_hash = np.frombuffer(take(8 * B), "<u8")
    sk.parent_delta = np.frombuffer(take(2 * P), "<u2")
    sk.local_quat = np.frombuffer(take(8 * P), "<i2").reshape(-1, 4)
    sk.local_trans = np.frombuffer(take(16 * P), "<f4").reshape(-1, 4)
    sk.flags = np.frombuffer(take(N), "u1")
    sk.base = np.frombuffer(take(32 * N), "<f4").reshape(-1, 8).astype(np.float64)
    sk.bone_bounds = np.frombuffer(take(40 * B), "<f4").reshape(-1, 10).astype(np.float64)
    sk.end = off + SKELETON_SIZE + pos
    return sk


def find_skeleton_headers(stream):
    over = SKELETON_SIZE + 64
    hits, carry, base = [], b"", 0
    for i in range(len(stream.index)):
        raw = stream.chunk(i)
        buf = carry + raw
        a = np.frombuffer(buf, dtype=np.uint8)
        n = len(a) - over
        if n > 0:
            m = np.ones(n, dtype=bool)
            for k in range(8):
                m &= a[k:k + n] == 0
            for k in range(8, 72):
                m &= a[k:k + n] == 0xFF
            for o in np.nonzero(m)[0]:
                o = int(o)
                A, B, C = struct.unpack_from("<3H", buf, o + 0x48)
                if 1 <= B <= 400 and C == 1 and A < 400:
                    hits.append((base - len(carry) + o, A, B, C))
        carry = buf[-over:]
        base += len(raw)
    return hits


def pose_rt(row):
    x, y, z, w, tx, ty, tz, s = [float(v) for v in row]
    xs, ys, zs = x * s, y * s, z * s
    xx, xy, xz, yy, yz, zz = x * xs, x * ys, x * zs, y * ys, y * zs, z * zs
    wx, wy, wz = w * xs, w * ys, w * zs
    R = np.array([[1 - (yy + zz), xy - wz, xz + wy],
                  [xy + wz, 1 - (xx + zz), yz - wx],
                  [xz - wy, yz + wx, 1 - (xx + yy)]], dtype=np.float64)
    return R, np.array([tx, ty, tz], dtype=np.float64)


def pose_vertices(verts, bones, skel, current=None, scale=1.0):
    verts = np.asarray(verts, dtype=np.float64)
    if current is None:
        return verts.copy()
    out = np.empty_like(verts)
    for b in np.unique(bones):
        sel = bones == b
        Rb, tb = pose_rt(skel.base[b])
        Rc, tc = pose_rt(current[b])
        out[sel] = scale * ((verts[sel] - tb) @ Rb) @ Rc.T + tc
    return out


def bone_local_to_model(verts, bones, skel):
    out = np.asarray(verts, dtype=np.float64).copy()
    for b in np.unique(bones):
        sel = bones == b
        R, t = pose_rt(skel.base[b])
        out[sel] = out[sel] @ R.T + t
    return out


def aabb_iou(a0, a1, b0, b1):
    lo, hi = np.maximum(a0, b0), np.minimum(a1, b1)
    inter = np.prod(np.maximum(hi - lo, 0))
    va, vb = np.prod(np.maximum(a1 - a0, 1e-6)), np.prod(np.maximum(b1 - b0, 1e-6))
    return inter / (va + vb - inter)


def cast_bounds_inches(h60):
    import castref
    p = os.path.join(CAPTURE_MODELS, "xmodel_%x" % h60, "xmodel_%x.cast" % h60)
    meshes, _ = castref.load_meshes(p)
    pts = np.array([q for m in meshes for q in m.positions], dtype=np.float64) / 2.54
    return pts.min(0), pts.max(0)


def run_verify(names):
    import xcollision as X
    stream = ffread.Stream(os.path.join(ffread.ZONE, ZONE_FF))
    cd = X.CaptureDir()
    own = json.load(open(os.path.join(cd.diag, "model_collision_owners.json")))
    name2hash = {m["name"]: int(m["name_hash"], 16) for m in own["models"]}
    hb = open(os.path.join(cd.diag, "model_owners", "headers.bin"), "rb").read()
    pool = {}
    for i in range(len(hb) // 232):
        h = struct.unpack_from("<Q", hb, 232 * i)[0] & MASK60
        if h:
            pool.setdefault(h, []).append(hb[232 * i:232 * i + 232])
    keys = {n: pool[name2hash[n]][0][0x70:0xD0] for n in names}
    found, over, carry, base = {n: [] for n in names}, 232 + 16, b"", 0
    for i in range(len(stream.index)):
        raw = stream.chunk(i)
        buf = carry + raw
        for n, key in keys.items():
            st = 0
            while True:
                j = buf.find(key, st)
                if j < 0:
                    break
                if j >= 0x70 and j - 0x70 < len(buf) - over:
                    found[n].append(base - len(carry) + j - 0x70)
                st = j + 1
        carry, base = buf[-over:], base + len(raw)
    skels = find_skeleton_headers(stream)
    recs = {}
    for i in cd.indices():
        rec, pay = cd.model(i)
        if pay is not None:
            recs[rec.hash60] = pay
    for name in names:
        h = name2hash[name]
        pl = X.parse_payload(recs[h])
        dec = X.decode_payload(recs[h], pl)
        tl = len(pl.bone_table)
        zx = found[name]
        cand = [t for t in skels if zx and t[0] < zx[0] and t[2] == tl]
        print("\n== %s  bones in table=%d  shape bones=%s  zone xmodel=%s" % (name, tl, sorted({s.bone for s in pl.shapes}), zx[:1]))
        if not cand:
            print("   (no inline skeleton with %d bones before the XModel; skeleton is shared, skipped)" % tl)
            continue
        sk = read_skeleton(stream, cand[-1][0])
        pts = dec.tris.reshape(-1, 3).astype(np.float64)
        bone = np.repeat(dec.bone.astype(np.int64), 3)
        mn, mx = cast_bounds_inches(h)
        print("   skeleton at stream %d: A=%d B=%d C=%d" % (sk.off, sk.A, sk.B, sk.C))
        print("   render AABB (in)  %s .. %s" % (np.round(mn, 2), np.round(mx, 2)))
        for tag, P in (("raw", pts), ("M*v", bone_local_to_model(pts, bone, sk)),
                       ("M^-1*v", np.concatenate([(pts[bone == b] - pose_rt(sk.base[b])[1]) @ pose_rt(sk.base[b])[0] for b in np.unique(bone)]))):
            c0, c1 = P.min(0), P.max(0)
            inside = float(np.mean(np.all((P >= mn - 1.0) & (P <= mx + 1.0), axis=1)))
            print("   %-7s IoU %.3f  centre offset %6.2f in  vertices inside render AABB(+1in) %.2f"
                  % (tag, aabb_iou(c0, c1, mn, mx), np.linalg.norm((c0 + c1) / 2 - (mn + mx) / 2), inside))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("scan")
    p = sub.add_parser("skel")
    p.add_argument("offset", type=int)
    p = sub.add_parser("verify")
    p.add_argument("names", nargs="*")
    a = ap.parse_args(argv)
    if a.cmd == "scan":
        st = ffread.Stream(os.path.join(ffread.ZONE, ZONE_FF))
        for off, A, B, C in find_skeleton_headers(st):
            print("%10d  A=%-3d B=%-3d C=%d" % (off, A, B, C))
    elif a.cmd == "skel":
        st = ffread.Stream(os.path.join(ffread.ZONE, ZONE_FF))
        sk = read_skeleton(st, a.offset)
        print("A=%d B=%d C=%d N=%d end=%d" % (sk.A, sk.B, sk.C, sk.N, sk.end))
        for k in range(min(sk.N, 16)):
            print("bone %3d parent %3d base %s" % (k, sk.parent(k), np.round(sk.base[k], 3)))
    else:
        run_verify(a.names or DEFAULT_MODELS)


if __name__ == "__main__":
    main()
