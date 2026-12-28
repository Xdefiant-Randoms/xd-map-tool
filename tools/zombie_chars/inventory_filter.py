import os

import castio
import textures

SKIP = ("viewarms", "viewlegs", "_1p_", "_head", "_face", "headgear", "helmet", "secondary",
        "skeleton", "_rig", "underwear", "fpm_body", "base_characters", "_test", "mannequin",
        "combined", "bot001")


def full_bodies(exported):
    root = os.path.join(exported, "models", "pegasus", "baked", "art", "character")
    out = []
    for folder, _dirs, files in os.walk(root):
        for name in sorted(files):
            low = (folder + "/" + name).lower().replace("\\", "/")
            if not name.endswith(".cast") or any(s in low for s in SKIP):
                continue
            path = os.path.join(folder, name)
            kinds = set()
            height = 0.0
            for model in castio.models(castio.read_cast(path)):
                mats = {m.hash: m.get("n") for m in model.find("matl")}
                for mesh in model.find("mesh"):
                    kinds.add(textures.classify(mats.get(int(mesh.get("m")[0]), ""), mesh.get("n") or ""))
                    height = max(height, float(mesh.get("vp")[:, 2].max()))
            if "body" in kinds and "head" in kinds and height > 150:
                out.append(path)
    return sorted(out)
