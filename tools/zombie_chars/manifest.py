import json
import os
import sys

import numpy as np
from PIL import Image

import castio
import textures


def character_index(exported):
    return textures.TextureIndex(os.path.join(exported, "images", "pegasus", "baked", "art", "character"))


def _load(path):
    return np.asarray(Image.open(path).convert("RGBA"))


def _save(arr, path):
    Image.fromarray(arr).save(path, compress_level=1)


def _newer(target, sources):
    if not os.path.isfile(target):
        return False
    stamp = os.path.getmtime(target)
    return all(os.path.getmtime(s) <= stamp for s in sources)


def unpack_set(maps, stem, pbr_dir):
    out = {}
    if "d" in maps:
        out["base"] = maps["d"]
    if "e" in maps:
        out["emissive"] = maps["e"]
    if "n" in maps:
        target = os.path.join(pbr_dir, stem + "_normal.png")
        if not _newer(target, [maps["n"]]):
            n = _load(maps["n"]).astype(np.float32) / 255.0
            x = n[..., 3] * 2.0 - 1.0
            y = n[..., 1] * 2.0 - 1.0
            z = np.sqrt(np.clip(1.0 - x * x - y * y, 0.0, 1.0))
            rgb = np.stack([x, y, z], -1) * 0.5 + 0.5
            _save((np.clip(rgb, 0, 1) * 255.0 + 0.5).astype(np.uint8), target)
        out["normal"] = target
    if "n" in maps or "m" in maps:
        srcs = [maps[k] for k in ("n", "m") if k in maps]
        target = os.path.join(pbr_dir, stem + "_orm.png")
        if not _newer(target, srcs):
            ref = _load(srcs[0])
            h, w = ref.shape[:2]
            orm = np.zeros((h, w, 3), np.uint8)
            orm[..., 0] = 255
            orm[..., 1] = 160
            if "n" in maps:
                ao = Image.open(maps["n"]).convert("RGBA").getchannel("B")
                orm[..., 0] = np.asarray(ao.resize((w, h)))
            if "m" in maps:
                m = np.asarray(Image.open(maps["m"]).convert("RGBA").resize((w, h)))
                orm[..., 1] = m[..., 1]
                orm[..., 2] = m[..., 0]
            _save(orm, target)
        out["orm"] = target
    return out


def build(cast_path, index, out_dir, override_dir=None, unpack=False):
    pbr_dir = os.path.join(out_dir, "pbr")
    if unpack:
        os.makedirs(pbr_dir, exist_ok=True)
    out = {"cast": os.path.abspath(cast_path), "materials": {}}
    for model in castio.models(castio.read_cast(cast_path)):
        mesh_of = {}
        for mesh in model.find("mesh"):
            mesh_of.setdefault(int(mesh.get("m")[0]), mesh.get("n") or "")
        for mat in model.find("matl"):
            name = mat.get("n")
            found, stem = index.resolve(name)
            maps = {}
            for suffix, path in found.items():
                if override_dir:
                    swapped = os.path.join(override_dir, os.path.basename(path))
                    if os.path.isfile(swapped):
                        path = swapped
                maps[suffix] = os.path.abspath(path)
            pbr = {}
            if maps and unpack:
                stem_file = os.path.basename(maps["d"])[:-6]
                pbr = {k: os.path.abspath(v) for k, v in unpack_set(maps, stem_file, pbr_dir).items()}
            out["materials"][name] = {
                "class": textures.classify(name, mesh_of.get(mat.hash, "")),
                "stem": stem,
                "maps": maps,
                "pbr": pbr,
            }
    return out


def main():
    exported, cast_path, out_dir = sys.argv[1:4]
    override = sys.argv[sys.argv.index("--textures") + 1] if "--textures" in sys.argv else None
    os.makedirs(out_dir, exist_ok=True)
    data = build(cast_path, character_index(exported), out_dir, override, "--unpack" in sys.argv)
    with open(os.path.join(out_dir, "manifest.json"), "w") as f:
        json.dump(data, f, indent=1)
    for name, info in data["materials"].items():
        print("%-48s %-8s %s" % (name, info["class"], ",".join(sorted(info["maps"])) or "UNRESOLVED"))


if __name__ == "__main__":
    main()
