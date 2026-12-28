import cv2
import numpy as np
from scipy.ndimage import distance_transform_edt
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components

REGIONS = ("head", "neck", "torso", "upperarm", "forearm", "hand", "upleg", "leg", "foot")
_RULES = (
    ("hand", ("hand", "thumb", "index", "middle", "ring", "pinky")),
    ("forearm", ("forearm",)),
    ("upperarm", ("leftarm", "rightarm", "shoulder")),
    ("foot", ("foot", "toe")),
    ("upleg", ("upleg",)),
    ("leg", ("leftleg", "rightleg")),
    ("head", ("head",)),
    ("neck", ("neck",)),
    ("torso", ("spine", "hips")),
)


def bone_regions(skel):
    bones = skel.find("bone")
    names = [(b.get("n") or "").lower() for b in bones]
    parents = [int(np.int32(b.get("p")[0])) if b.get("p") is not None else -1 for b in bones]

    def own(name):
        for region, keys in _RULES:
            if any(k in name for k in keys):
                return REGIONS.index(region)
        return -1

    out = []
    for i in range(len(bones)):
        j, region = i, -1
        while j >= 0 and region < 0:
            region = own(names[j])
            j = parents[j]
        out.append(region)
    return np.array(out, np.int32)


class Sheet:

    def __init__(self, meshes, bone_region):
        pos, nrm, uv, faces, weights = [], [], [], [], []
        base = 0
        for mesh in meshes:
            vp = mesh.get("vp")
            pos.append(vp)
            nrm.append(mesh.get("vn"))
            uv.append(mesh.get("u0"))
            faces.append(mesh.get("f").astype(np.int64).reshape(-1, 3) + base)
            region = np.zeros((len(vp), len(REGIONS)), np.float32)
            mi = int(mesh.get("mi")[0]) if mesh.get("mi") is not None else 0
            if mi and mesh.get("wb") is not None:
                wb = mesh.get("wb").astype(np.int64).reshape(-1, mi)
                wv = mesh.get("wv").reshape(-1, mi)
                for k in range(mi):
                    r = bone_region[wb[:, k]]
                    ok = r >= 0
                    np.add.at(region, (np.nonzero(ok)[0], r[ok]), wv[ok, k])
            weights.append(region)
            base += len(vp)
        self.pos = np.concatenate(pos).astype(np.float32)
        self.nrm = np.concatenate(nrm).astype(np.float32)
        self.uv = np.concatenate(uv).astype(np.float32)
        self.faces = np.concatenate(faces)
        self.region = np.concatenate(weights)

    def bake(self, width, height):
        return Bake(self, width, height)


class Bake:
    def __init__(self, sheet, width, height):
        self.sheet = sheet
        self.w, self.h = width, height
        uv = sheet.uv.copy()
        faces = sheet.faces
        shift = np.floor(uv[faces].mean(1))
        tri_uv = uv[faces] - shift[:, None, :]
        scale = np.array([width, height], np.float32)

        ids = np.zeros((height, width, 3), np.uint8)
        fixed = np.round(tri_uv * scale * 16.0).astype(np.int32)
        for t in range(len(faces)):
            code = t + 1
            cv2.fillConvexPoly(ids, fixed[t], (code & 255, (code >> 8) & 255, (code >> 16) & 255),
                               lineType=cv2.LINE_8, shift=4)
        tid = (ids[..., 0].astype(np.int32) | (ids[..., 1].astype(np.int32) << 8)
               | (ids[..., 2].astype(np.int32) << 16)) - 1
        self.cover = tid >= 0

        _dist, (iy, ix) = distance_transform_edt(~self.cover, return_indices=True)
        self.src_y, self.src_x = iy.astype(np.int32), ix.astype(np.int32)
        self.pad_dist = _dist.astype(np.float32)
        tid = tid[self.src_y, self.src_x]
        self.tid = tid

        px = (self.src_x.astype(np.float32) + 0.5) / width
        py = (self.src_y.astype(np.float32) + 0.5) / height
        a, b, c = tri_uv[tid, 0], tri_uv[tid, 1], tri_uv[tid, 2]
        v0x, v0y = b[..., 0] - a[..., 0], b[..., 1] - a[..., 1]
        v1x, v1y = c[..., 0] - a[..., 0], c[..., 1] - a[..., 1]
        v2x, v2y = px - a[..., 0], py - a[..., 1]
        den = v0x * v1y - v1x * v0y
        den = np.where(np.abs(den) < 1e-12, 1e-12, den)
        w1 = (v2x * v1y - v1x * v2y) / den
        w2 = (v0x * v2y - v2x * v0y) / den
        bary = np.stack([1.0 - w1 - w2, w1, w2], -1)
        bary = np.clip(bary, 0.0, 1.0)
        bary /= np.maximum(bary.sum(-1, keepdims=True), 1e-8)
        self.bary = bary.astype(np.float32)
        self._cache = {}

    def interp(self, per_vertex):
        corners = per_vertex[self.sheet.faces[self.tid]]
        if corners.ndim == 3:
            return np.einsum("hwc,hwc->hw", self.bary, corners)
        return np.einsum("hwc,hwck->hwk", self.bary, corners)

    @property
    def pos(self):
        if "pos" not in self._cache:
            self._cache["pos"] = self.interp(self.sheet.pos).astype(np.float32)
        return self._cache["pos"]

    @property
    def nrm(self):
        if "nrm" not in self._cache:
            n = self.interp(self.sheet.nrm)
            n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-8)
            self._cache["nrm"] = n.astype(np.float32)
        return self._cache["nrm"]

    def islands(self):
        if "islands" not in self._cache:
            faces = self.sheet.faces
            n = len(self.sheet.pos)
            edges = np.concatenate([faces[:, [0, 1]], faces[:, [1, 2]]])
            g = coo_matrix((np.ones(len(edges), np.int8), (edges[:, 0], edges[:, 1])), shape=(n, n))
            _count, label = connected_components(g, directed=False)
            self._cache["islands"] = label[faces[:, 0]][self.tid].astype(np.int32)
        return self._cache["islands"]

    def region(self, name):
        key = "region_" + name
        if key not in self._cache:
            self._cache[key] = self.interp(self.sheet.region[:, REGIONS.index(name)]).astype(np.float32)
        return self._cache[key]
