import os
import sys

import castio
import textures

SKIP = ("viewarms", "viewlegs", "_1p_", "_head", "_face", "headgear", "helmet", "secondary",
        "skeleton", "_rig", "underwear", "fpm_body")


def main():
    root = sys.argv[1]
    show_all = "--all" in sys.argv
    models = os.path.join(root, "models", "pegasus", "baked", "art", "character")
    index = textures.TextureIndex(os.path.join(root, "images", "pegasus", "baked", "art", "character"))
    print("indexed %d textures" % len(index.by_stem))
    rows = []
    for folder, _dirs, files in os.walk(models):
        for name in sorted(files):
            if not name.endswith(".cast"):
                continue
            low = (folder + "/" + name).lower().replace("\\", "/")
            if not show_all and any(s in low for s in SKIP):
                continue
            path = os.path.join(folder, name)
            for m in castio.models(castio.read_cast(path)):
                mats = {mat.hash: mat.get("n") for mat in m.find("matl")}
                verts = faces = 0
                kinds = {}
                missing = []
                seen = set()
                height = 0.0
                for mesh in m.find("mesh"):
                    verts += len(mesh.get("vp"))
                    faces += len(mesh.get("f")) // 3
                    height = max(height, float(mesh.get("vp")[:, 2].max()))
                    mat = mats.get(int(mesh.get("m")[0]), "?")
                    if mat in seen:
                        continue
                    seen.add(mat)
                    kind = textures.classify(mat, mesh.get("n") or "")
                    kinds[kind] = kinds.get(kind, 0) + 1
                    found, _how = index.resolve(mat)
                    if not found:
                        missing.append(mat)
                skel = m.first("skel")
                bones = len(skel.find("bone")) if skel is not None else 0
                rows.append((os.path.relpath(path, models).replace("\\", "/"), verts, faces, bones, height,
                             kinds, missing))
    for rel, verts, faces, bones, height, kinds, missing in rows:
        print("%-78s v=%6d f=%6d bones=%3d h=%5.1f %s" % (
            rel, verts, faces, bones, height,
            " ".join("%s:%d" % kv for kv in sorted(kinds.items()))))
        for mat in missing:
            print("      unresolved: %s" % mat)
    total = sum(len(r[6]) for r in rows)
    print("%d casts, %d unresolved materials" % (len(rows), total))


main()
