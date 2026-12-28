import sys

import numpy as np

import castio


def main():
    path = sys.argv[1]
    show_bones = "--bones" in sys.argv
    show_props = "--props" in sys.argv
    roots = castio.read_cast(path)
    for r in roots:
        print("root", r.id, {k: (v if isinstance(v, str) else len(v)) for k, v in r.props.items()},
              [k.id for k in r.kids])
        for meta in r.find("meta"):
            print(" meta", {k: v for k, v in meta.props.items() if isinstance(v, str)})
    for m in castio.models(roots):
        print("model", m.get("n"))
        mats = {}
        for mat in m.find("matl"):
            files = {f.hash: f.get("p") for f in mat.find("file")}
            slots = {}
            for k, v in mat.props.items():
                if k in ("n", "t"):
                    continue
                slots[k] = files.get(int(v[0]), "?") if not isinstance(v, str) else v
            mats[mat.hash] = (mat.get("n"), mat.get("t"), slots)
        total_v = total_f = 0
        for mesh in m.find("mesh"):
            vp = mesh.get("vp")
            f = mesh.get("f")
            total_v += len(vp)
            total_f += len(f) // 3
            mh = int(mesh.get("m")[0]) if mesh.get("m") is not None else 0
            name = mats.get(mh, ("?",))[0]
            lo, hi = vp.min(0), vp.max(0)
            extra = ""
            if show_props:
                extra = " props=" + ",".join("%s:%s" % (k, mesh.kinds[k]) for k in mesh.props)
            print("  mesh %-44s v=%6d f=%6d mi=%s ul=%s mat=%s  bbox=[%.1f %.1f %.1f]..[%.1f %.1f %.1f]%s" % (
                mesh.get("n"), len(vp), len(f) // 3,
                mesh.get("mi")[0] if mesh.get("mi") is not None else "-",
                mesh.get("ul")[0] if mesh.get("ul") is not None else "-",
                name, lo[0], lo[1], lo[2], hi[0], hi[1], hi[2], extra))
        print("  total v=%d f=%d" % (total_v, total_f))
        for h, (name, kind, slots) in mats.items():
            print("  material %s (%s)" % (name, kind))
            for k, v in slots.items():
                print("     %-10s %s" % (k, v))
        skel = m.first("skel")
        if skel is not None:
            bones = skel.find("bone")
            print("  skeleton bones=%d" % len(bones))
            if show_bones:
                for i, b in enumerate(bones):
                    par = int(np.int32(b.get("p")[0])) if b.get("p") is not None else -1
                    wp = b.get("wp")
                    lp = b.get("lp")
                    pos = wp[0] if wp is not None else (lp[0] if lp is not None else (0, 0, 0))
                    print("    %3d %-40s parent=%3d  %s=(%.2f %.2f %.2f)%s" % (
                        i, b.get("n"), par, "wp" if wp is not None else "lp", pos[0], pos[1], pos[2],
                        " keys=" + ",".join(b.props) if i == 0 else ""))


main()
