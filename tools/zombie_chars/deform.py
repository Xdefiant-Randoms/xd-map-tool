import numpy as np
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import dijkstra
from scipy.spatial import cKDTree

import castio
import textures
from noise3 import smoothstep


def weld(pos):
    keys = np.round(pos / 0.002).astype(np.int64)
    _u, first, inverse = np.unique(keys, axis=0, return_index=True, return_inverse=True)
    return first, inverse.reshape(-1)


def boundary_loops(faces):
    edges = np.concatenate([faces[:, [0, 1]], faces[:, [1, 2]], faces[:, [2, 0]]])
    edges = edges[edges[:, 0] != edges[:, 1]]
    key = np.sort(edges, 1)
    uniq, counts = np.unique(key, axis=0, return_counts=True)
    open_edges = uniq[counts == 1]
    nbr = {}
    for a, b in open_edges:
        nbr.setdefault(int(a), []).append(int(b))
        nbr.setdefault(int(b), []).append(int(a))
    loops, seen = [], set()
    for start in nbr:
        if start in seen:
            continue
        loop, prev, cur = [start], None, start
        seen.add(start)
        while True:
            options = [n for n in nbr[cur] if n != prev and n not in seen]
            if not options:
                break
            prev, cur = cur, options[0]
            seen.add(cur)
            loop.append(cur)
        if len(loop) >= 6:
            loops.append(loop)
    return loops


def graph(points, faces):
    edges = np.concatenate([faces[:, [0, 1]], faces[:, [1, 2]], faces[:, [2, 0]]])
    edges = edges[edges[:, 0] != edges[:, 1]]
    length = np.linalg.norm(points[edges[:, 0]] - points[edges[:, 1]], axis=1)
    n = len(points)
    m = coo_matrix((np.concatenate([length, length]),
                    (np.concatenate([edges[:, 0], edges[:, 1]]), np.concatenate([edges[:, 1], edges[:, 0]]))),
                   shape=(n, n))
    return m.tocsr()


def smooth(values, adjacency, pinned, rounds):
    binary = adjacency.copy()
    binary.data[:] = 1.0
    degree = np.maximum(np.asarray(binary.sum(1)).ravel(), 1.0)
    fixed = values[pinned].copy()
    for _ in range(rounds):
        values = 0.5 * values + 0.5 * (binary @ values) / degree
        values[pinned] = fixed
    return values


def geometric_normals(pos, faces, inverse, count):
    wf = inverse[faces]
    a, b, c = pos[faces[:, 0]], pos[faces[:, 1]], pos[faces[:, 2]]
    fn = np.cross(b - a, c - a)
    acc = np.zeros((count, 3), np.float64)
    for k in range(3):
        np.add.at(acc, wf[:, k], fn)
    acc /= np.maximum(np.linalg.norm(acc, axis=1, keepdims=True), 1e-12)
    return acc[inverse]


def rotate_about_y(points, pivot, angle):
    q = points - pivot
    c, s = np.cos(angle), np.sin(angle)
    out = q.copy()
    out[:, 0] = q[:, 0] * c + q[:, 2] * s
    out[:, 2] = -q[:, 0] * s + q[:, 2] * c
    return out + pivot


def rotate_dir_y(vectors, angle):
    c, s = np.cos(angle), np.sin(angle)
    out = vectors.copy()
    out[:, 0] = vectors[:, 0] * c + vectors[:, 2] * s
    out[:, 2] = -vectors[:, 0] * s + vectors[:, 2] * c
    return out


class FaceRig:

    def __init__(self, char, head_mesh):
        self.char = char
        self.pos = head_mesh.get("vp").astype(np.float64)
        self.nrm = head_mesh.get("vn").astype(np.float64)
        self.faces = head_mesh.get("f").astype(np.int64).reshape(-1, 3)
        fs = char.face_scale
        self.fs = fs
        self.first, self.inverse = weld(self.pos)
        self.wpos = self.pos[self.first]
        self.wfaces = self.inverse[self.faces]
        self.hinge = (char.eye_mid + np.array([-7.6, 0.0, -2.2]) * fs).astype(np.float64)
        self.mouth = char.mouth.astype(np.float64)
        self.snarl = None
        self.corner = None
        self.jaw = self._jaw_weights()

    def _jaw_weights(self):
        fs = self.fs
        wpos, wfaces = self.wpos, self.wfaces
        loops = boundary_loops(wfaces)
        best = None
        for loop in loops:
            pts = wpos[loop]
            span = pts.max(0) - pts.min(0)
            centre = pts.mean(0)
            d = np.linalg.norm(centre - self.mouth)
            if d < 3.5 * fs and 2.0 * fs < span[1] < 9.0 * fs and span[2] < 4.0 * fs:
                if best is None or d < best[0]:
                    best = (d, loop)
        if best is None:
            return None
        loop = best[1]
        pts = wpos[loop]
        i0, i1 = int(np.argmin(pts[:, 1])), int(np.argmax(pts[:, 1]))
        lo, hi = min(i0, i1), max(i0, i1)
        chain_a = loop[lo:hi + 1]
        chain_b = loop[hi:] + loop[:lo + 1]
        if wpos[chain_a][:, 2].mean() < wpos[chain_b][:, 2].mean():
            lower, upper = chain_a, chain_b
        else:
            lower, upper = chain_b, chain_a
        corners = {loop[i0], loop[i1]}
        lower_in = [v for v in lower if v not in corners]
        upper_in = [v for v in upper if v not in corners]
        if not lower_in or not upper_in:
            return None
        g = graph(wpos, wfaces)
        d_low = dijkstra(g, indices=lower_in, min_only=True)
        d_up = dijkstra(g, indices=upper_in, min_only=True)
        side = smoothstep(-0.9 * fs, 0.9 * fs, d_up - d_low)

        chin_z = self.mouth[2] - 4.4 * fs
        v = wpos - self.hinge
        to_mouth = self.mouth - self.hinge
        to_mouth[1] = 0.0
        to_mouth /= np.linalg.norm(to_mouth)
        below = v[:, 0] * to_mouth[2] - v[:, 2] * to_mouth[0]
        lateral = np.abs(wpos[:, 1] - self.mouth[1])
        cheek_gate = 1.0 - smoothstep(2.2 * fs, 4.8 * fs, lateral) * (1.0 - smoothstep(-0.2 * fs, 2.4 * fs, below))
        forward = smoothstep(0.3 * fs, 4.2 * fs, v[:, 0])
        not_neck = smoothstep(chin_z - 4.2 * fs, chin_z - 0.3 * fs, wpos[:, 2])
        reach = smoothstep(13.5 * fs, 9.0 * fs, d_low)
        w = side * cheek_gate * forward * not_neck * reach
        w[lower_in] = 1.0
        w[upper_in] = 0.0
        pinned = np.array(lower_in + upper_in)
        w = smooth(w, g, pinned, 6)
        self.lower_chain = np.array(lower_in)
        curl = smoothstep(2.6 * fs, 0.0, d_up) * smoothstep(-0.9 * fs, 0.9 * fs, d_low - d_up)
        self.snarl = (curl * (0.45 + 0.55 * smoothstep(-2.5 * fs, 2.5 * fs, wpos[:, 1] - self.mouth[1])))[self.inverse]
        d_corner = dijkstra(g, indices=sorted(corners), min_only=True)
        self.corner = smoothstep(2.8 * fs, 0.2 * fs, d_corner)[self.inverse]
        return np.clip(w, 0.0, 1.0)[self.inverse]


def face_covered(char, model, material_class):
    m = char.mouth
    for mesh in model.find("mesh"):
        kind = material_class.get(int(mesh.get("m")[0]), "gear")
        if kind in ("head", "teeth", "tongue", "mouth", "hair", "eye", "eyelash", "skin"):
            continue
        p = mesh.get("vp")
        q = p - m
        close = (np.abs(q[:, 1]) < 2.6) & (np.abs(q[:, 2]) < 2.2) & (q[:, 0] > -1.5) & (q[:, 0] < 5.0)
        if int(close.sum()) >= 6:
            return True
    return False


def deform(char, out_path, jaw_degrees=13.0, sink=0.32, hollow=0.42, skew=1.0, snarl=0.24, grimace=0.42,
           log=print):
    model = char.model
    mats = {m.hash: m.get("n") for m in model.find("matl")}
    kinds = {}
    for mesh in model.find("mesh"):
        h = int(mesh.get("m")[0])
        kinds[h] = textures.classify(mats.get(h, ""), mesh.get("n") or "")
    heads = [m for m in model.find("mesh") if kinds[int(m.get("m")[0])] == "head"]
    summary = {"jaw": 0.0, "moved": 0}
    if not heads:
        castio.write_cast(out_path, char.roots)
        return summary
    head = max(heads, key=lambda m: len(m.get("vp")))
    rig = FaceRig(char, head)
    fs = rig.fs
    covered = face_covered(char, model, kinds)
    jaw_on = rig.jaw is not None and not covered and jaw_degrees > 0
    if rig.jaw is None:
        log("  jaw: no open mouth edge on the head mesh, jaw left shut")
    elif covered:
        log("  jaw: mouth is covered by kit, jaw left shut")
    theta = np.radians(jaw_degrees) if jaw_on else 0.0
    tree = cKDTree(rig.pos)

    def face_fields(p):
        back = np.zeros(len(p))
        for e in char.eyes:
            d = np.linalg.norm(p - e, axis=1) / fs
            back = np.maximum(back, smoothstep(3.3, 1.3, d))
        inward = np.zeros(len(p))
        for e, side in zip(char.eyes, (1.0, -1.0)):
            cheek = e + np.array([-0.6, 2.3 * side, -4.9]) * fs
            inward = np.maximum(inward, smoothstep(3.4, 0.6, np.linalg.norm(p - cheek, axis=1) / fs))
            temple = e + np.array([-3.6, 3.1 * side, 1.4]) * fs
            inward = np.maximum(inward, 0.6 * smoothstep(2.8, 0.6, np.linalg.norm(p - temple, axis=1) / fs))
        return back * sink * fs, inward * hollow * fs

    def jaw_move(p, n, w):
        ang = w * theta
        p2 = rotate_about_y(p, rig.hinge, ang)
        p2[:, 1] += w * 0.38 * fs * skew
        p2[:, 2] -= w * np.clip((p[:, 1] - rig.mouth[1]) / (3.0 * fs), -1.0, 1.0) * 0.22 * fs * skew
        return p2, rotate_dir_y(n, ang)

    for mesh in model.find("mesh"):
        kind = kinds[int(mesh.get("m")[0])]
        name = (mesh.get("n") or "").lower()
        p = mesh.get("vp").astype(np.float64)
        n = mesh.get("vn").astype(np.float64)
        original = p.copy()
        if mesh is head:
            w = rig.jaw if jaw_on else np.zeros(len(p))
            geo_before = geometric_normals(p, rig.faces, rig.inverse, len(rig.first))
            back, inward = face_fields(p)
            p = p - n * inward[:, None]
            p[:, 0] -= back
            if jaw_on:
                p, _ = jaw_move(p, n, w)
                p[:, 2] += rig.snarl * snarl * fs
                side = np.sign(p[:, 1] - rig.mouth[1])
                p[:, 1] += rig.corner * side * grimace * fs
                p[:, 0] -= rig.corner * grimace * fs * 0.7
            geo_after = geometric_normals(p, rig.faces, rig.inverse, len(rig.first))
            n = n + (geo_after - geo_before)
        elif kind in ("teeth", "tongue", "mouth", "hair", "eye", "eyelash"):
            near_d, near_i = tree.query(original)
            if kind == "eye":
                back = np.zeros(len(p))
                for e in char.eyes:
                    mine = np.linalg.norm(p - e, axis=1) < 1.9 * fs
                    back[mine] = sink * fs
                p[:, 0] -= back
            elif kind == "eyelash":
                back, _inward = face_fields(rig.pos[near_i])
                p[:, 0] -= back
            elif jaw_on:
                if kind == "teeth":
                    w = np.full(len(p), 1.0 if "bottom" in name or "lower" in name else 0.0)
                    if "top" not in name and "bottom" not in name and "upper" not in name and "lower" not in name:
                        w = smoothstep(rig.mouth[2] + 0.2, rig.mouth[2] - 0.2, p[:, 2])
                elif kind == "tongue":
                    w = np.ones(len(p))
                else:
                    w = rig.jaw[near_i] * smoothstep(3.0 * fs, 0.8 * fs, near_d) if kind == "hair" \
                        else rig.jaw[near_i]
                    if kind == "mouth":
                        deep = smoothstep(0.4 * fs, 1.6 * fs, near_d)
                        by_height = smoothstep(rig.mouth[2] + 0.5 * fs, rig.mouth[2] - 0.5 * fs, original[:, 2])
                        w = w * (1.0 - deep) + by_height * deep
                p, n = jaw_move(p, n, w)
                if kind == "mouth":
                    rim = smoothstep(0.5 * fs, 0.05 * fs, near_d)
                    p[:, 2] += rig.snarl[near_i] * rim * snarl * fs
                    side = np.sign(rig.pos[near_i][:, 1] - rig.mouth[1])
                    p[:, 1] += rig.corner[near_i] * rim * side * grimace * fs
                    p[:, 0] -= rig.corner[near_i] * rim * grimace * fs * 0.7
            if kind == "hair":
                back, inward = face_fields(rig.pos[near_i])
                fade = smoothstep(2.0 * fs, 0.5 * fs, near_d)
                p = p - rig.nrm[near_i] * (inward * fade)[:, None]
                p[:, 0] -= back * fade
        else:
            continue
        moved = np.linalg.norm(p - original, axis=1)
        if moved.max() < 1e-5:
            continue
        n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
        mesh.set("vp", "3v", p.astype(np.float32))
        mesh.set("vn", "3v", n.astype(np.float32))
        summary["moved"] += int((moved > 1e-4).sum())
        log("  %-44s moved %5d verts, max %.2f cm" % (mesh.get("n"), int((moved > 1e-4).sum()), moved.max()))
    summary["jaw"] = jaw_degrees if jaw_on else 0.0
    castio.write_cast(out_path, char.roots)
    return summary
