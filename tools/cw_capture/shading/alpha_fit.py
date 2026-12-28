import random, re, math, sys
import dxlib, dxeval
from alpha_families import reveal, sat, make_leaf

def _rev(L, g):
    r = L("tex", "revealMap", 0)
    return reveal(1 - r if L("const", "invertRevealMap", 0) else r, g("v"), L("const", "alphaRevealSoftEdge", 0), L("const", "alphaRevealRamp", 0))

HYP = {
    "reveal": _rev,
    "colorMap.a*reveal*v": lambda L, g: L("tex", "colorMap", 3) * g("v") * _rev(L, g),
    "alphaMap.r*alphaScalar*v*reveal": lambda L, g: L("tex", "alphaMap", 0) * L("const", "alphaScalar", 0) * g("v") * _rev(L, g),
}

def fit(s, ref, trials=16):
    deps = s.deps(ref)
    leaves = sorted({l for l in deps if l[0] in ("tex", "const", "in")})
    rng = random.Random(11)
    cands = {"product": True}
    for h in HYP:
        cands[h] = True
    for tr in range(trials):
        state = {"invert": tr % 2}
        leaf = make_leaf(rng, state)
        ev = dxeval.Evaluator(s, leaf)
        try:
            got = ev.ev(ref)
        except Exception:
            return "unsupported", leaves
        L = make_leaf(rng, state)
        vkey = next((k for k in state if k[0] == "in" and (k[1] == "COLOR1" or (k[1] == "COLOR0" and k[2] == 3))), None)
        gv = lambda n, state=state, vkey=vkey: state[vkey] if vkey else 1.0
        p = 1.0
        for k, name, comp in leaves:
            p *= L(k, name, comp)
        if not abs(p - got) < 2e-3 * max(1.0, abs(p)):
            cands["product"] = False
        for h, f in HYP.items():
            try:
                e = f(L, gv)
            except Exception:
                cands[h] = False
                continue
            if not abs(e - got) < 2e-3 * max(1.0, abs(e)):
                cands[h] = False
    for k in ("product", "reveal", "colorMap.a*reveal*v", "alphaMap.r*alphaScalar*v*reveal"):
        if cands.get(k):
            return k, leaves
    return "complex", leaves

def alpha_test_info(s):
    out = []
    for c, b in s.discards:
        for cc, pol in s.block_cond.get(b, []):
            v = s.values.get(cc)
            info = {"polarity_discard_when_true": pol}
            m = re.match(r"fcmp(?: fast)? (\w+) \w+ (.*)$", v.text) if v else None
            if m:
                a = dxeval._split_args(m.group(2))
                (k0, v0), (k1, v1) = dxeval._val(a[0]), dxeval._val(a[1])
                info["pred"] = m.group(1)
                if k1 == "const" and k0 == "ref":
                    info["threshold"] = v1; xref = v0
                elif k0 == "const" and k1 == "ref":
                    info["threshold"] = v0; xref = v1; info["pred"] = "swapped:" + m.group(1)
                else:
                    xref = None
                if xref is not None:
                    fam, leaves = fit(s, xref)
                    info["x_family"] = fam
                    info["x_leaves"] = [list(l) for l in leaves]
            else:
                info["pred"] = "other"
                fam, leaves = fit(s, cc) if v else ("none", [])
                info["x_family"] = fam; info["x_leaves"] = [list(l) for l in leaves]
            out.append(info)
    return out

if __name__ == "__main__":
    import os, collections
    sys.setrecursionlimit(20000)
    D = os.path.join(os.path.dirname(os.path.abspath(__file__)), "dump")
    C = collections.Counter(); ex = {}
    for fn in sorted(os.listdir(D)):
        s = dxlib.load(os.path.join(D, fn))
        if not s.discards: continue
        for info in alpha_test_info(s):
            key = (info.get("pred"), info.get("threshold"), info.get("x_family"), tuple(tuple(l[:3]) for l in info.get("x_leaves", []) if l[0] != "in"), tuple(l[1] for l in info.get("x_leaves", []) if l[0] == "in"))
            C[key] += 1; ex.setdefault(key, fn)
    for k, v in C.most_common(40): print(v, k, ex[k])
