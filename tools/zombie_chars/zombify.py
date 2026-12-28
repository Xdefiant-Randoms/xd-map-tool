import os
import sys

import cv2
import numpy as np
from PIL import Image

import bake
import castio
import manifest
import textures
from noise3 import Noise, smoothstep

PAD = 10
SKIN_CLASSES = ("head", "skin")
SOFT_CLASSES = ("body",)
HARD_CLASSES = ("gear",)

FRESH_BLOOD = np.array([0.30, 0.012, 0.014], np.float32)
DRY_BLOOD = np.array([0.105, 0.022, 0.016], np.float32)
FLESH = np.array([0.29, 0.036, 0.034], np.float32)
FLESH_DEEP = np.array([0.095, 0.010, 0.014], np.float32)
FAT = np.array([0.46, 0.34, 0.17], np.float32)
BONE = np.array([0.58, 0.54, 0.45], np.float32)
GRIME = np.array([0.30, 0.25, 0.18], np.float32)


def load(path):
    return np.asarray(Image.open(path).convert("RGBA")).astype(np.float32) / 255.0


def save(arr, path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    Image.fromarray((np.clip(arr, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)).save(path, compress_level=4)


def luma(rgb):
    return rgb[..., 0] * 0.2126 + rgb[..., 1] * 0.7152 + rgb[..., 2] * 0.0722


def lerp(a, b, t):
    if np.ndim(t) == 1 and np.ndim(a) == 2:
        t = t[:, None]
    return a + (b - a) * t


def unit(v):
    return v / max(float(np.linalg.norm(v)), 1e-8)


class Wound:
    __slots__ = ("centre", "normal", "axis", "radius", "stretch", "depth", "bone", "drip")

    def __init__(self, centre, normal, axis, radius, stretch, depth, bone, drip):
        self.centre, self.normal, self.axis = centre, normal, axis
        self.radius, self.stretch, self.depth, self.bone, self.drip = radius, stretch, depth, bone, drip


class Character:
    def __init__(self, cast_path, index):
        self.cast_path = cast_path
        self.roots = castio.read_cast(cast_path)
        self.model = castio.models(self.roots)[0]
        self.skel = self.model.first("skel")
        self.bone_region = bake.bone_regions(self.skel)
        self.bones = {b.get("n"): b.get("wp")[0].astype(np.float32) for b in self.skel.find("bone")}
        mesh_by_mat = {}
        for mesh in self.model.find("mesh"):
            mesh_by_mat.setdefault(int(mesh.get("m")[0]), []).append(mesh)
        self.sheets = {}
        for mat in self.model.find("matl"):
            name = mat.get("n")
            meshes = mesh_by_mat.get(mat.hash, [])
            maps, _stem = index.resolve(name)
            if not maps or not meshes:
                continue
            kind = textures.classify(name, meshes[0].get("n") or "")
            entry = self.sheets.setdefault(maps["d"], {"maps": maps, "meshes": [], "classes": [], "names": []})
            entry["meshes"] += meshes
            entry["classes"].append(kind)
            entry["names"].append(name)
        self._landmarks()
        self._skin_ref = False

    def skin_reference(self):
        if self._skin_ref is not False:
            return self._skin_ref
        self._skin_ref = None
        for path, entry in self.sheets.items():
            if "head" not in entry["classes"]:
                continue
            small = 512
            img = cv2.resize(load(path)[..., :3], (small, small), interpolation=cv2.INTER_AREA)
            baked = bake.Sheet(entry["meshes"], self.bone_region).bake(small, small)
            P, N = baked.pos, baked.nrm
            fs = self.face_scale
            eye_d = np.minimum(np.linalg.norm(P - self.eyes[0], axis=-1), np.linalg.norm(P - self.eyes[1], axis=-1))
            zone = baked.cover & (N[..., 0] > 0.35) & (eye_d > 2.4 * fs) & (eye_d < 7.5 * fs)
            zone &= (np.linalg.norm(P - self.mouth, axis=-1) > 2.6 * fs) & (P[..., 2] > self.mouth[2] - 3.0 * fs)
            mask_path = path[:-6] + "_mask.png"
            if os.path.isfile(mask_path):
                mk = cv2.resize(load(mask_path)[..., 0], (small, small), interpolation=cv2.INTER_AREA)
                zone &= mk > 0.5
            if int(zone.sum()) < 400:
                continue
            lab = cv2.cvtColor(np.ascontiguousarray(img), cv2.COLOR_RGB2Lab)[zone]
            med = np.median(lab, 0)
            mad = np.median(np.abs(lab - med), 0) * 1.4826
            if not (4.0 < med[1] < 32.0 and 4.0 < med[2] < 42.0 and 12.0 < med[0] < 88.0):
                continue
            if mad[1] > 7.0 or mad[2] > 9.0:
                continue
            self._skin_ref = (med, mad)
            break
        return self._skin_ref

    def class_vertices(self, classes):
        pos, nrm, region = [], [], []
        for entry in self.sheets.values():
            if not any(c in classes for c in entry["classes"]):
                continue
            sheet = bake.Sheet(entry["meshes"], self.bone_region)
            pos.append(sheet.pos)
            nrm.append(sheet.nrm)
            region.append(sheet.region)
        if not pos:
            return np.zeros((0, 3), np.float32), np.zeros((0, 3), np.float32), np.zeros((0, len(bake.REGIONS)), np.float32)
        return np.concatenate(pos), np.concatenate(nrm), np.concatenate(region)

    def _landmarks(self):
        head = self.bones.get("Head", np.array([0.0, 0.0, 165.0], np.float32))
        eye_pos, _n, _r = self.class_vertices(("eye",))
        if len(eye_pos):
            mid = float(np.median(eye_pos[:, 1]))
            left, right = eye_pos[eye_pos[:, 1] > mid], eye_pos[eye_pos[:, 1] <= mid]
            self.eyes = [left.mean(0), right.mean(0)]
        else:
            self.eyes = [head + np.array([8.5, 3.2, 7.0], np.float32), head + np.array([8.5, -3.2, 7.0], np.float32)]
        teeth_pos, _n, _r = self.class_vertices(("teeth",))
        eye_mid = (self.eyes[0] + self.eyes[1]) * 0.5
        if len(teeth_pos):
            self.mouth = np.array([teeth_pos[:, 0].max() + 0.9, float(np.median(teeth_pos[:, 1])),
                                   float(np.median(teeth_pos[:, 2]))], np.float32)
        else:
            self.mouth = eye_mid + np.array([1.2, 0.0, -7.0], np.float32)
        self.head = head
        self.eye_mid = eye_mid
        self.face_scale = float(np.linalg.norm(self.eyes[0] - self.eyes[1])) / 6.4


def place_wounds(char, rng, count_scale=1.0):
    pos, nrm, region = char.class_vertices(SKIN_CLASSES + SOFT_CLASSES)
    if not len(pos):
        return []
    R = bake.REGIONS
    wounds = []

    def pick(mask, radius, stretch, depth, bone=False, drip=True, tries=1):
        ids = np.nonzero(mask)[0]
        for _ in range(tries):
            if not len(ids):
                return
            i = int(rng.choice(ids))
            c, n = pos[i], unit(nrm[i])
            if any(np.linalg.norm(c - w.centre) < (w.radius + radius) * 1.15 for w in wounds):
                continue
            axis = unit(np.cross(n, rng.normal(size=3)))
            wounds.append(Wound(c.copy(), n, axis.astype(np.float32), radius, stretch, depth, bone, drip))
            return

    fs = char.face_scale
    eye_d = np.minimum(np.linalg.norm(pos - char.eyes[0], axis=1), np.linalg.norm(pos - char.eyes[1], axis=1))
    mouth_d = np.linalg.norm(pos - char.mouth, axis=1)
    headw = region[:, R.index("head")]
    front = nrm[:, 0] > 0.15
    face = (headw > 0.6) & front & (pos[:, 2] > char.mouth[2] - 3.5 * fs) & (pos[:, 2] < char.eye_mid[2] + 6.5 * fs)
    face &= (eye_d > 3.0 * fs) & (mouth_d > 3.0 * fs) & (np.abs(pos[:, 1] - char.mouth[1]) > 2.0 * fs)
    cheek = face & (pos[:, 2] < char.eye_mid[2] - 2.0 * fs)
    brow = face & (pos[:, 2] > char.eye_mid[2] + 2.6 * fs)
    pick(cheek, rng.uniform(2.0, 2.9) * fs, rng.uniform(1.1, 1.8), 0.55, bone=rng.random() < 0.5, tries=6)
    pick(brow, rng.uniform(1.5, 2.3) * fs, rng.uniform(1.3, 2.4), 0.4, tries=6)
    scalp = (headw > 0.6) & ~front & (pos[:, 2] > char.eye_mid[2])
    if rng.random() < 0.7:
        pick(scalp, rng.uniform(2.2, 3.4) * fs, rng.uniform(1.2, 2.2), 0.45, tries=4)
    neck = (region[:, R.index("neck")] > 0.5) & (np.abs(nrm[:, 1]) > 0.35)
    pick(neck, rng.uniform(2.4, 3.3), rng.uniform(1.0, 1.5), 0.6, tries=6)

    def limb(names, lo, hi, n, depth, bone_chance):
        weight = sum(region[:, R.index(k)] for k in names)
        for _ in range(max(0, int(round(n * count_scale)))):
            pick(weight > 0.6, rng.uniform(lo, hi), rng.uniform(1.0, 2.3), depth,
                 bone=rng.random() < bone_chance, tries=5)

    limb(("forearm",), 2.4, 3.8, 2, 0.6, 0.35)
    limb(("upperarm",), 2.8, 4.2, 2, 0.6, 0.15)
    limb(("hand",), 1.4, 2.0, 1, 0.35, 0.0)
    torso = region[:, R.index("torso")] > 0.6
    for _ in range(int(round(3 * count_scale))):
        pick(torso, rng.uniform(3.8, 6.2), rng.uniform(1.0, 2.0), 0.8, bone=rng.random() < 0.3, tries=5)
    limb(("upleg",), 3.4, 5.5, 2, 0.7, 0.15)
    limb(("leg",), 2.8, 4.4, 2, 0.6, 0.3)
    return wounds


class Fields:

    def __init__(self, char, sheet_bake, wounds, noise, style):
        self.b = sheet_bake
        self.char = char
        active = sheet_bake.pad_dist <= PAD
        self.active = active
        self.idx = np.nonzero(active.ravel())[0]
        self.P = sheet_bake.pos.reshape(-1, 3)[self.idx]
        self.N = sheet_bake.nrm.reshape(-1, 3)[self.idx]
        self.noise = noise
        self.style = style
        self.wounds = wounds
        self._wound_fields()
        self._blood()

    def region(self, name):
        return self.b.region(name).ravel()[self.idx]

    def to_image(self, flat, fill=0.0):
        img = np.full(self.b.h * self.b.w, fill, np.float32)
        img[self.idx] = flat
        return img.reshape(self.b.h, self.b.w)

    def _wound_fields(self):
        P, N, noise = self.P, self.N, self.noise
        n = len(P)
        depth = np.zeros(n, np.float32)
        halo = np.zeros(n, np.float32)
        height = np.zeros(n, np.float32)
        bone = np.zeros(n, np.float32)
        drips = np.zeros(n, np.float32)
        if not self.wounds:
            self.wound, self.halo, self.height, self.bone, self.drips = depth, halo, height, bone, drips
            return
        edge = (noise.fbm(P, 0.33, 4) - 0.5) * 1.1 + (noise.fbm(P + 31.0, 1.3, 3) - 0.5) * 0.45
        strand = noise.fbm(P * np.array([0.0, 1.0, 0.0], np.float32) + P[:, :1] * 0.6, 0.9, 2)
        for w in self.wounds:
            q = P - w.centre
            near = np.einsum("ij,ij->i", q, q) < (w.radius * w.stretch * 2.6 + 3.0) ** 2
            drop = w.centre[2] - P[:, 2]
            reach = w.radius * 5.5
            below = w.drip & (drop > -w.radius * 0.4) & (drop < reach) & (np.abs(q[:, 0]) < w.radius * 4.0) \
                & (np.abs(q[:, 1]) < w.radius * 4.0)
            sel = np.nonzero(near | below)[0]
            if not len(sel):
                continue
            qs = q[sel]
            facing = smoothstep(-0.25, 0.35, N[sel] @ w.normal)
            par = qs @ w.axis
            perp = qs - par[:, None] * w.axis
            d = np.sqrt((par / w.stretch) ** 2 + np.einsum("ij,ij->i", perp, perp)) / w.radius
            inside = np.clip(1.0 - (d + edge[sel]), 0.0, 1.0) * facing
            wins = inside > depth[sel]
            depth[sel] = np.maximum(depth[sel], inside)
            ring = smoothstep(2.3, 0.7, d + edge[sel] * 1.6) * facing
            halo[sel] = np.maximum(halo[sel], ring)
            cut = smoothstep(0.16, 0.5, inside)
            lip = smoothstep(0.04, 0.18, inside) * (1.0 - smoothstep(0.18, 0.34, inside))
            height[sel] = np.where(wins, -cut * w.depth + lip * w.depth * 0.22, height[sel])
            if w.bone:
                bone[sel] = np.maximum(bone[sel], smoothstep(0.62, 0.8, inside))
            if w.drip:
                side = unit(np.cross(w.normal, np.array([0.0, 0.0, 1.0], np.float32)))
                lateral = qs @ side
                off_plane = np.abs(qs @ w.normal)
                dz = drop[sel]
                run = smoothstep(reach, reach * 0.25, dz) * smoothstep(-w.radius * 0.3, w.radius * 0.5, dz)
                width = w.radius * (1.05 - 0.55 * np.clip(dz / reach, 0.0, 1.0))
                band = smoothstep(width, width * 0.55, np.abs(lateral))
                threads = smoothstep(0.52, 0.66, strand[sel] + 0.12 * band)
                keep = smoothstep(3.0 + dz * 0.45, 1.0 + dz * 0.3, off_plane) * facing
                drips[sel] = np.maximum(drips[sel], run * band * threads * keep)
        self.wound, self.halo, self.height, self.bone, self.drips = depth, halo, height, bone, drips

    def _blood(self):
        P, N, noise, char = self.P, self.N, self.noise, self.char
        fs = char.face_scale
        patch = noise.fbm(P, 0.085, 5)
        fine = noise.fbm(P + 91.0, 0.9, 3)
        blood = np.zeros(len(P), np.float32)

        blood = np.maximum(blood, self.halo * smoothstep(0.38, 0.62, patch * 0.55 + fine * 0.45 + self.halo * 0.28))
        blood = np.maximum(blood, self.drips * 0.95)
        blood = np.maximum(blood, smoothstep(0.02, 0.2, self.wound))

        m = char.mouth
        q = P - m
        frontal = smoothstep(-0.1, 0.45, N[:, 0])
        d = np.sqrt((q[:, 1] / (3.6 * fs)) ** 2 + (np.where(q[:, 2] > 0, q[:, 2] / (1.7 * fs), q[:, 2] / (5.2 * fs))) ** 2
                    + (q[:, 0] / (4.5 * fs)) ** 2)
        smear = smoothstep(1.30, 0.62, d + (fine - 0.5) * 0.8 + (patch - 0.5) * 0.6) * frontal
        blood = np.maximum(blood, smear * self.style["mouth_blood"])
        chin = np.sqrt((q[:, 1] / (2.6 * fs)) ** 2 + ((q[:, 2] + 2.4 * fs) / (2.6 * fs)) ** 2 + (q[:, 0] / (4.0 * fs)) ** 2)
        blood = np.maximum(blood, smoothstep(1.1, 0.45, chin + (fine - 0.5) * 0.6) * frontal * self.style["mouth_blood"])
        drop = m[2] - P[:, 2]
        bib_reach = 44.0
        lane = smoothstep(7.5 + drop * 0.16, 2.0 + drop * 0.05, np.abs(q[:, 1]) + (patch - 0.5) * 6.0)
        runs = noise.fbm(np.stack([P[:, 1] * 1.0, P[:, 1] * 0.0, P[:, 2] * 0.05], 1), 1.1, 2)
        threads = smoothstep(0.50, 0.63, runs + (fine - 0.5) * 0.2)
        down = smoothstep(bib_reach, 6.0, drop) * smoothstep(0.5, 3.0, drop)
        chest = (q[:, 0] > -15.0) & (N[:, 0] > 0.05)
        soak = smoothstep(0.42, 0.6, patch + smoothstep(26.0, 6.0, drop) * 0.25)
        bib = lane * down * np.maximum(threads, soak * smoothstep(30.0, 9.0, drop)) * chest
        blood = np.maximum(blood, bib * self.style["mouth_blood"])

        hand = self.region("hand")
        fore = self.region("forearm")
        grip = smoothstep(0.30, 0.55, patch * 0.5 + fine * 0.5 + hand * 0.42)
        blood = np.maximum(blood, hand * grip * self.style["hand_blood"])
        for name in ("LeftHand", "RightHand"):
            hp = char.bones.get(name)
            if hp is None:
                continue
            dist = np.linalg.norm(P - hp, axis=1)
            cuff = smoothstep(20.0, 5.0, dist + (patch - 0.5) * 16.0)
            blood = np.maximum(blood, fore * cuff * smoothstep(0.4, 0.6, fine * 0.6 + patch * 0.5)
                               * self.style["hand_blood"])

        cluster = smoothstep(0.52, 0.66, noise.fbm(P + 400.0, 0.06, 4))
        drops = smoothstep(0.70, 0.74, noise.fbm(P + 733.0, 1.9, 2))
        blots = smoothstep(0.66, 0.70, noise.fbm(P + 151.0, 0.21, 4))
        blood = np.maximum(blood, np.maximum(drops * cluster, blots * cluster) * self.style["spatter"])

        self.blood = np.clip(blood, 0.0, 1.0)
        self.patch, self.fine = patch, fine


STYLE = {
    "pallor": 0.72,
    "decay": 0.85,
    "veins": 0.8,
    "dirt": 0.75,
    "mouth_blood": 1.0,
    "hand_blood": 0.9,
    "spatter": 0.75,
    "cloth_age": 0.6,
    "wounds": 1.0,
}


def texel_density(sheet, width, height):
    uv = sheet.uv[sheet.faces] * np.array([width, height], np.float32)
    p = sheet.pos[sheet.faces]
    area_uv = np.abs(np.cross(uv[:, 1] - uv[:, 0], uv[:, 2] - uv[:, 0])) * 0.5
    area_w = np.linalg.norm(np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]), axis=1) * 0.5
    ok = (area_uv > 1e-6) & (area_w > 1e-6)
    if not ok.any():
        return 10.0
    return float(np.median(np.sqrt(area_uv[ok] / area_w[ok])))


def skin_colour(rgb, F, char, style, eyes=True):
    P, N, noise = F.P, F.N, F.noise
    L = luma(rgb)
    pallor = style["pallor"]
    tone = np.median(L)
    lift = np.clip(lerp(1.0, 0.30 / max(tone, 0.05), 0.5), 0.75, 1.55)
    grey = L[:, None] * np.array([0.83, 0.90, 0.80], np.float32) * lift
    out = lerp(rgb, grey, pallor)

    b1 = smoothstep(0.50, 0.70, noise.fbm(P + 12.0, 0.10, 4))
    b2 = smoothstep(0.52, 0.70, noise.fbm(P + 57.0, 0.085, 4))
    b3 = smoothstep(0.56, 0.72, noise.fbm(P + 203.0, 0.14, 4))
    out = lerp(out, out * np.array([0.74, 0.58, 0.74], np.float32), b1 * 0.62 * style["decay"])
    out = lerp(out, out * np.array([0.92, 0.98, 0.58], np.float32), b2 * 0.5 * style["decay"])
    out = lerp(out, out * np.array([0.50, 0.52, 0.50], np.float32), b3 * 0.55 * style["decay"])

    speck = smoothstep(0.66, 0.76, noise.fbm(P + 5.0, 2.6, 2)) * smoothstep(0.40, 0.60, F.patch)
    out = lerp(out, out * np.array([0.55, 0.50, 0.40], np.float32), speck * 0.55)

    warped = noise.warp(P, 0.12, 2.2)
    big = smoothstep(0.76, 0.88, noise.ridged(warped, 0.17, 3, sharp=1.3))
    small = smoothstep(0.80, 0.91, noise.ridged(warped + 40.0, 0.46, 2, sharp=1.2))
    where = smoothstep(0.30, 0.52, noise.fbm(P + 320.0, 0.07, 3))
    thin = np.clip(F.region("neck") + F.region("hand") * 0.8 + F.region("forearm") * 0.7 + F.region("head") * 0.75
                   + 0.45, 0.0, 1.0)
    vein = np.clip(np.maximum(big, small * 0.7) * where * thin * style["veins"], 0.0, 1.0)
    out = lerp(out, out * np.array([0.30, 0.32, 0.50], np.float32), vein * 0.9)

    if eyes:
        fs = char.face_scale
        for e in char.eyes:
            d = np.linalg.norm(P - e, axis=1) / fs
            socket = smoothstep(5.0, 1.4, d) ** 1.3
            out = lerp(out, out * np.array([0.40, 0.27, 0.34], np.float32), socket * 0.82)
            rim = smoothstep(2.4, 1.5, d) * smoothstep(0.9, 1.4, d)
            out = lerp(out, np.array([0.34, 0.07, 0.08], np.float32), rim * 0.42)
        q = (P - char.mouth) / fs
        lips = smoothstep(1.0, 0.45, np.sqrt((q[:, 1] / 3.1) ** 2 + (q[:, 2] / 1.25) ** 2 + (q[:, 0] / 3.0) ** 2))
        out = lerp(out, out * np.array([0.42, 0.34, 0.42], np.float32), lips * 0.7)
        for e, side in zip(char.eyes, (1.0, -1.0)):
            hollow = e + np.array([-1.2, 1.9 * side, -4.9], np.float32) * fs
            d = np.linalg.norm(P - hollow, axis=1) / fs
            out = lerp(out, out * np.array([0.60, 0.56, 0.60], np.float32), smoothstep(3.3, 0.8, d) * 0.6)
            temple = e + np.array([-3.4, 3.0 * side, 1.6], np.float32) * fs
            d = np.linalg.norm(P - temple, axis=1) / fs
            out = lerp(out, out * np.array([0.66, 0.62, 0.66], np.float32), smoothstep(2.8, 0.8, d) * 0.5)
    return out, vein


def detect_skin(char, albedo, mmap, baked):
    h, w = albedo.shape[:2]
    out = np.zeros((h, w), np.float32)
    ref = char.skin_reference()
    if ref is None:
        return out
    med, mad = ref
    lab = cv2.cvtColor(np.ascontiguousarray(albedo[..., :3]), cv2.COLOR_RGB2Lab)
    radius = np.array([min(max(mad[0], 5.0) * 3.2, 19.0), min(max(mad[1], 2.2) * 2.6, 6.5),
                       min(max(mad[2], 2.8) * 2.6, 8.5)], np.float32)
    dist = np.sqrt((((lab - med) / radius) ** 2).sum(-1))
    like = dist < 1.0
    if mmap is not None:
        like &= mmap[..., 0] < 0.2
    like &= baked.cover
    islands = baked.islands()
    count = int(islands.max()) + 1
    area = np.bincount(islands[baked.cover], minlength=count).astype(np.float64)
    hits = np.bincount(islands[like], minlength=count).astype(np.float64)
    frac = hits / np.maximum(area, 1.0)
    small = cv2.resize(lab[..., 0], (1024, 1024), interpolation=cv2.INTER_AREA)
    detail = cv2.resize(np.abs(small - cv2.GaussianBlur(small, (0, 0), 2.0)), (w, h), interpolation=cv2.INTER_LINEAR)
    rough_look = np.bincount(islands[baked.cover], weights=detail[baked.cover], minlength=count) / np.maximum(area, 1.0)
    min_area = 0.0006 * h * w
    keep = (frac > 0.72) & (area > min_area) & (rough_look < 1.6)
    if not keep.any():
        return out
    loose = np.sqrt((((lab - med) / (radius * 1.7)) ** 2).sum(-1)) < 1.0
    chosen = keep[islands] & loose
    chosen = cv2.morphologyEx(chosen.astype(np.uint8), cv2.MORPH_CLOSE, np.ones((7, 7), np.uint8))
    chosen = cv2.morphologyEx(chosen, cv2.MORPH_OPEN, np.ones((5, 5), np.uint8))
    out = cv2.GaussianBlur(chosen.astype(np.float32), (0, 0), 1.5)
    return out[baked.src_y, baked.src_x]


def flesh_colour(F, wounds_noise):
    P, noise = F.P, F.noise
    grain = noise.ridged(P * np.array([1.0, 1.0, 0.35], np.float32), 1.5, 3)
    mottle = noise.fbm(P + 77.0, 1.1, 3)
    core = smoothstep(0.35, 0.85, F.wound)
    col = lerp(np.broadcast_to(FLESH, (len(P), 3)).copy(), np.broadcast_to(FLESH_DEEP, (len(P), 3)), core * 0.85)
    col *= (0.74 + 0.42 * grain)[:, None]
    shallow = 1.0 - smoothstep(0.34, 0.5, F.wound)
    col = lerp(col, FAT, smoothstep(0.70, 0.82, mottle) * shallow * 0.32)
    bone = F.bone * smoothstep(0.40, 0.62, mottle * 0.4 + grain * 0.6)
    col = lerp(col, lerp(BONE * (0.8 + 0.25 * grain)[:, None], col, 0.3), bone * 0.85)
    return col


def process_sheet(char, entry, wounds, noise, style, out_dir, debug=False):
    maps = entry["maps"]
    classes = entry["classes"]
    albedo = load(maps["d"])
    h, w = albedo.shape[:2]
    sheet = bake.Sheet(entry["meshes"], char.bone_region)
    baked = sheet.bake(w, h)
    is_skin = any(c in SKIN_CLASSES for c in classes)
    is_soft = any(c in SOFT_CLASSES for c in classes)
    is_head = "head" in classes
    F = Fields(char, baked, wounds if (is_skin or is_soft) else [], noise, style)
    idx = F.idx
    rgb = albedo[..., :3].reshape(-1, 3)[idx].copy()
    P, N = F.P, F.N

    ao = np.ones(len(idx), np.float32)
    nmap = None
    if "n" in maps:
        nmap = load(maps["n"])
        if nmap.shape[:2] != (h, w):
            nmap = cv2.resize(nmap, (w, h), interpolation=cv2.INTER_LINEAR)
        ao = nmap[..., 2].reshape(-1)[idx].copy()
    mmap = None
    if "m" in maps:
        mmap = load(maps["m"])
        if mmap.shape[:2] != (h, w):
            mmap = cv2.resize(mmap, (w, h), interpolation=cv2.INTER_LINEAR)
    rough = mmap[..., 1].reshape(-1)[idx].copy() if mmap is not None else np.full(len(idx), 0.6, np.float32)
    metal = mmap[..., 0].reshape(-1)[idx].copy() if mmap is not None else np.zeros(len(idx), np.float32)

    skin = np.zeros(len(idx), np.float32)
    mask_path = maps["d"][:-6] + "_mask.png"
    if (is_skin or is_soft) and os.path.isfile(mask_path):
        mk = load(mask_path)
        if mk.shape[:2] != (h, w):
            mk = cv2.resize(mk, (w, h), interpolation=cv2.INTER_LINEAR)
        skin = mk[..., 0].reshape(-1)[idx].copy()
    elif is_skin:
        skin[:] = 1.0
    elif is_soft:
        skin = detect_skin(char, albedo, mmap, baked).reshape(-1)[idx].copy()
    has_skin = bool((skin > 0.5).mean() > 0.002)

    vein = np.zeros(len(idx), np.float32)
    age = style["cloth_age"]
    worn = lerp(rgb, luma(rgb)[:, None] * np.array([0.95, 0.97, 0.92], np.float32), 0.34 * age) * (1.0 - 0.14 * age)
    if has_skin:
        dead, vein = skin_colour(rgb, F, char, style, eyes=is_head)
        vein = vein * skin
        rgb = lerp(worn, dead, skin)
        rough = lerp(rough, np.clip(rough + 0.10, 0.0, 1.0), skin)
    else:
        rgb = worn

    low = smoothstep(75.0, 4.0, P[:, 2])
    hands = F.region("hand") + F.region("forearm") * 0.5
    crease = np.clip((1.0 - ao) * 1.6, 0.0, 1.0)
    drift = smoothstep(0.42, 0.72, noise.fbm(P + 900.0, 0.075, 5))
    grit = noise.fbm(P + 611.0, 1.4, 3)
    dirt = np.clip(drift * (0.30 + 0.55 * low + 0.3 * hands) + crease * 0.55 + low * 0.18, 0.0, 1.0)
    dirt *= (0.55 + 0.9 * grit) * style["dirt"] * (1.0 - 0.2 * skin)
    dirt = np.clip(dirt, 0.0, 1.0)
    rgb = lerp(rgb, rgb * (GRIME * 1.9), dirt * 0.8)
    rgb = lerp(rgb, GRIME * 0.7, dirt * dirt * 0.35)
    rough = lerp(rough, np.maximum(rough, 0.82), dirt * 0.8)
    metal = metal * (1.0 - dirt * 0.6)

    blood = F.blood
    age = smoothstep(0.35, 0.65, noise.fbm(P + 1234.0, 0.19, 3))
    colour = lerp(np.broadcast_to(FRESH_BLOOD, rgb.shape), np.broadcast_to(DRY_BLOOD, rgb.shape), age)
    thin = smoothstep(0.0, 0.5, blood)
    thick = smoothstep(0.38, 0.9, blood)
    rgb = lerp(rgb, rgb * np.array([0.62, 0.12, 0.10], np.float32), thin * 0.9)
    rgb = lerp(rgb, colour, thick * 0.93)
    wet = thick * (1.0 - age * 0.7)
    rough = lerp(rough, 0.30 + 0.2 * F.fine, wet * 0.9)
    rough = lerp(rough, np.maximum(rough, 0.62), thick * age * 0.6)
    metal = metal * (1.0 - thick)

    height = np.zeros(len(idx), np.float32)
    if is_skin or is_soft:
        gate = skin if is_skin else np.ones(len(idx), np.float32)
        wound = F.wound * gate
        rimmed = smoothstep(0.0, 0.16, wound)
        opened = smoothstep(0.16, 0.34, wound)
        bruised = lerp(rgb, rgb * np.array([0.55, 0.36, 0.44], np.float32), rimmed * (1.0 - opened) * 0.85)
        lip = smoothstep(0.10, 0.20, wound) * (1.0 - smoothstep(0.20, 0.32, wound))
        bruised = lerp(bruised, bruised * 1.18 + 0.02, lip * 0.3)
        fray = smoothstep(0.05, 0.2, wound) * (1.0 - opened)
        frayed = lerp(rgb, rgb * np.array([0.38, 0.14, 0.12], np.float32), fray * 0.9)
        threads = smoothstep(0.58, 0.7, noise.fbm(P + 66.0, 3.2, 2)) * fray
        frayed = lerp(frayed, frayed * 1.5 + 0.05, threads * 0.5)
        rgb = lerp(frayed, bruised, skin)
        rgb = lerp(rgb, flesh_colour(F, noise), opened)
        rough = lerp(rough, 0.40 + 0.22 * F.fine, opened * 0.9)
        rough = lerp(rough, np.maximum(rough, 0.5), F.bone * opened * 0.7)
        metal = metal * (1.0 - opened)
        ao = ao * (1.0 - 0.55 * smoothstep(0.2, 0.7, wound))
        relief = (noise.fbm(P + 505.0, 2.2, 3) - 0.5) * 0.08 * opened
        height = (F.height + relief) * gate + vein * 0.012

    out = {}
    result = albedo.copy()
    flat = result.reshape(-1, 4)
    flat[idx, :3] = np.clip(rgb, 0.0, 1.0)
    out["d"] = result

    if nmap is not None:
        nres = nmap.copy()
        nflat = nres.reshape(-1, 4)
        nflat[idx, 2] = np.clip(ao, 0.0, 1.0)
        if np.abs(height).max() > 1e-4:
            himg = F.to_image(height)
            himg = himg[baked.src_y, baked.src_x] * (baked.pad_dist <= PAD)
            himg = cv2.GaussianBlur(himg, (0, 0), 0.9)
            density = texel_density(sheet, w, h)
            sx = cv2.Sobel(himg, cv2.CV_32F, 1, 0, ksize=3) / 8.0 * density
            sy = cv2.Sobel(himg, cv2.CV_32F, 0, 1, ksize=3) / 8.0 * density
            nx = nres[..., 3] * 2.0 - 1.0
            ny = nres[..., 1] * 2.0 - 1.0
            nz = np.sqrt(np.clip(1.0 - nx * nx - ny * ny, 0.04, 1.0))
            tx = nx / nz - sx
            ty = ny / nz + sy
            inv = 1.0 / np.sqrt(tx * tx + ty * ty + 1.0)
            nx2, ny2 = tx * inv, ty * inv
            touched = (np.abs(sx) + np.abs(sy)) > 1e-5
            nres[..., 3] = np.where(touched, nx2 * 0.5 + 0.5, nres[..., 3])
            g = np.where(touched, ny2 * 0.5 + 0.5, nres[..., 1])
            nres[..., 0] = np.where(touched, g, nres[..., 0])
            nres[..., 1] = g
        out["n"] = nres
    if mmap is not None:
        mres = mmap.copy()
        mflat = mres.reshape(-1, 4)
        mflat[idx, 1] = np.clip(rough, 0.0, 1.0)
        mflat[idx, 0] = np.clip(metal, 0.0, 1.0)
        out["m"] = mres

    for suffix, image in out.items():
        src = load(maps[suffix])
        if image.shape[:2] != src.shape[:2]:
            image = cv2.resize(image, (src.shape[1], src.shape[0]), interpolation=cv2.INTER_AREA)
        save(image, os.path.join(out_dir, "textures", os.path.basename(maps[suffix])))
    if debug:
        dbg = np.stack([F.to_image(blood), F.to_image(F.wound), F.to_image(dirt)], -1)
        save(dbg, os.path.join(out_dir, "debug", os.path.basename(maps["d"])[:-6] + "_blood_wound_dirt.png"))
    return len(idx)


def process_eyes(entry, out_dir, rng):
    img = load(entry["maps"]["d"])
    h, w = img.shape[:2]
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    u, v = (xx + 0.5) / w - 0.5, (yy + 0.5) / h - 0.5
    r = np.sqrt(u * u + v * v)
    ang = np.arctan2(v, u)
    rgb = img[..., :3].copy()
    L = luma(rgb)[..., None]
    iris = smoothstep(0.205, 0.175, r)
    pupil = smoothstep(0.062, 0.035, r)
    fibres = (L - cv2.GaussianBlur(L[..., 0], (0, 0), 6)[..., None]) * 1.6
    haze = np.array([0.40, 0.45, 0.46], np.float32) + fibres
    rgb = lerp(rgb, haze, iris[..., None] * 0.86)
    rgb = lerp(rgb, np.array([0.24, 0.28, 0.30], np.float32), pupil[..., None] * 0.85)
    ring = smoothstep(0.165, 0.195, r) * smoothstep(0.225, 0.2, r)
    rgb = lerp(rgb, rgb * np.array([0.30, 0.28, 0.30], np.float32), ring[..., None] * 0.8)
    sclera = smoothstep(0.2, 0.235, r)[..., None]
    rgb = lerp(rgb, rgb * np.array([0.80, 0.68, 0.44], np.float32), sclera * 0.85)
    field = cv2.GaussianBlur(rng.random((h, w)).astype(np.float32), (0, 0), 26)
    field = (field - field.min()) / (field.max() - field.min())
    pooled = smoothstep(0.24, 0.44, r + (field - 0.5) * 0.24)[..., None] * sclera
    rgb = lerp(rgb, np.array([0.30, 0.03, 0.035], np.float32), pooled * 0.8)
    spokes = (np.sin(ang * 23.0 + field * 9.0) * 0.5 + 0.5) ** 6
    veins = (spokes * smoothstep(0.2, 0.3, r) * (field > 0.45))[..., None] * sclera
    rgb = lerp(rgb, np.array([0.40, 0.03, 0.03], np.float32), veins * 0.55)
    out = img.copy()
    out[..., :3] = rgb
    save(out, os.path.join(out_dir, "textures", os.path.basename(entry["maps"]["d"])))


def process_teeth(char, entry, noise, out_dir):
    maps = entry["maps"]
    img = load(maps["d"])
    h, w = img.shape[:2]
    rgb = img[..., :3].copy()
    mx, mn = rgb.max(-1), rgb.min(-1)
    sat = (mx - mn) / np.maximum(mx, 1e-4)
    tooth = smoothstep(0.42, 0.22, sat) * smoothstep(0.25, 0.5, mx)
    gum = 1.0 - tooth
    L = luma(rgb)[..., None]
    stained = lerp(rgb, L * np.array([0.70, 0.66, 0.58], np.float32), 0.85) * np.array([0.62, 0.59, 0.52], np.float32)
    plaque = cv2.GaussianBlur(np.random.default_rng(7).random((h, w)).astype(np.float32), (0, 0), 9)
    plaque = smoothstep(0.49, 0.53, plaque)[..., None]
    stained = lerp(stained, stained * np.array([0.42, 0.34, 0.26], np.float32), plaque * 0.8)
    dead = lerp(rgb, L * np.array([0.62, 0.44, 0.56], np.float32), 0.78) * 0.72
    rgb = stained * tooth[..., None] + dead * gum[..., None]
    gore = cv2.GaussianBlur(np.random.default_rng(11).random((h, w)).astype(np.float32), (0, 0), 14)
    gore = smoothstep(0.495, 0.525, gore)[..., None]
    rgb = lerp(rgb, FRESH_BLOOD * 0.9, gore * 0.75)
    out = img.copy()
    out[..., :3] = rgb
    save(out, os.path.join(out_dir, "textures", os.path.basename(maps["d"])))
    if "m" in maps:
        m = load(maps["m"])
        g = cv2.resize(gore[..., 0], (m.shape[1], m.shape[0]))
        t = cv2.resize(tooth, (m.shape[1], m.shape[0]))
        m[..., 1] = lerp(m[..., 1], np.maximum(m[..., 1], 0.5), t * 0.8)
        m[..., 1] = lerp(m[..., 1], 0.22, g * 0.8)
        save(m, os.path.join(out_dir, "textures", os.path.basename(maps["m"])))


def run(exported, cast_path, out_dir, seed=1, debug=False, style=None):
    style = dict(STYLE, **(style or {}))
    index = manifest.character_index(exported)
    char = Character(cast_path, index)
    rng = np.random.default_rng(seed)
    noise = Noise(seed)
    wounds = place_wounds(char, rng, style["wounds"])
    print("landmarks eyes=%s mouth=%s face_scale=%.2f wounds=%d" % (
        [tuple(np.round(e, 1)) for e in char.eyes], tuple(np.round(char.mouth, 1)), char.face_scale, len(wounds)))
    for path, entry in char.sheets.items():
        classes = entry["classes"]
        name = os.path.basename(path)
        if "eye" in classes:
            process_eyes(entry, out_dir, rng)
            print("  eyes   %s" % name)
        elif any(c in ("teeth", "tongue", "mouth") for c in classes):
            process_teeth(char, entry, noise, out_dir)
            print("  teeth  %s" % name)
        elif any(c in ("eyelash", "hair", "glass") for c in classes):
            print("  kept   %s (%s)" % (name, ",".join(sorted(set(classes)))))
        else:
            n = process_sheet(char, entry, wounds, noise, style, out_dir, debug)
            print("  sheet  %s (%s) %d texels" % (name, ",".join(sorted(set(classes))), n))
    return char, wounds


def main():
    exported, cast_path, out_dir = sys.argv[1:4]
    seed = int(sys.argv[sys.argv.index("--seed") + 1]) if "--seed" in sys.argv else 1
    run(exported, cast_path, out_dir, seed, "--debug" in sys.argv)


if __name__ == "__main__":
    main()
