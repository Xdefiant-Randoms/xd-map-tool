import os, random, math, collections, json, sys
import dxlib, dxeval

def sat(x):
    return 0.0 if x != x else min(1.0, max(0.0, x))

def reveal(R, v, s, p):
    t = sat(v * 0.998 + 0.001); u = sat(1 - t); pp = sat(p)
    lo = sat(u - s * t ** pp); hi = sat(s * u ** pp + u)
    d = hi - lo
    if d == 0:
        return 1.0 if R > lo else 0.0
    return sat((R - lo) / d)

def make_leaf(rng, state):
    def leaf(kind, name, comp):
        key = (kind, name, comp)
        if key not in state:
            if kind == "tex": state[key] = rng.random()
            elif kind == "const":
                if name in ("invertRevealMap",): state[key] = state.get("invert", 0)
                elif name == "alphaRevealRamp": state[key] = rng.uniform(0.1, 3)
                elif name == "alphaRevealSoftEdge": state[key] = rng.uniform(0.05, 1)
                elif name.startswith("alphaScalar"): state[key] = rng.uniform(0.1, 1.5)
                else: state[key] = rng.uniform(0.2, 1.2)
            elif kind == "in": state[key] = rng.uniform(0.05, 0.95)
            else: state[key] = 0.5
        return state[key]
    return leaf

def families(s):
    wref = next((r for row, col, r in s.stores if row == 0 and col == 3), None)
    if wref is None or isinstance(wref, float):
        return {}
    rng = random.Random(5)
    res = {}
    hyps = {
        "colorMap.a*v": lambda L, g: L("tex", "colorMap", 3) * g("v"),
        "alphaMap.r*alphaScalar*v": lambda L, g: L("tex", "alphaMap", 0) * L("const", "alphaScalar", 0) * g("v"),
        "reveal(revealMap.r)": lambda L, g: reveal(1 - L("tex", "revealMap", 0) if L("const", "invertRevealMap", 0) else L("tex", "revealMap", 0), g("v"), L("const", "alphaRevealSoftEdge", 0), L("const", "alphaRevealRamp", 0)),
        "colorMap.a*v*reveal": lambda L, g: L("tex", "colorMap", 3) * g("v") * reveal(1 - L("tex", "revealMap", 0) if L("const", "invertRevealMap", 0) else L("tex", "revealMap", 0), g("v"), L("const", "alphaRevealSoftEdge", 0), L("const", "alphaRevealRamp", 0)),
        "alphaMap.r*alphaScalar*v*reveal": lambda L, g: L("tex", "alphaMap", 0) * L("const", "alphaScalar", 0) * g("v") * reveal(1 - L("tex", "revealMap", 0) if L("const", "invertRevealMap", 0) else L("tex", "revealMap", 0), g("v"), L("const", "alphaRevealSoftEdge", 0), L("const", "alphaRevealRamp", 0)),
    }
    ok = {h: True for h in hyps}
    n_ok = 0
    for trial in range(24):
        state = {"invert": trial % 2}
        leaf = make_leaf(rng, state)
        ev = dxeval.Evaluator(s, leaf)
        try:
            got = ev.ev(wref)
        except Exception:
            return {"_unsupported": True}
        vkey = next((k for k in state if k[0] == "in" and k[1] == "COLOR1"), None)
        gv = lambda name, state=state, vkey=vkey: state[vkey] if vkey else 1.0
        L = make_leaf(rng, state)
        for h, f in hyps.items():
            try:
                exp = f(L, gv)
            except (KeyError, ZeroDivisionError, ValueError):
                ok[h] = False
                continue
            if not (abs(exp - got) < 2e-3 * max(1.0, abs(exp))):
                ok[h] = False
        n_ok += 1
    return {h: v for h, v in ok.items() if v}

if __name__ == "__main__":
    D = os.path.join(os.path.dirname(os.path.abspath(__file__)), "dump")
    fam = collections.Counter(); ex = {}
    sys.setrecursionlimit(20000)
    for fn in sorted(os.listdir(D)):
        s = dxlib.load(os.path.join(D, fn))
        wref = next((r for row, col, r in s.stores if row == 0 and col == 3), None)
        if wref is None or isinstance(wref, float):
            continue
        try:
            f = families(s)
        except Exception as e:
            f = {"_error": True}
        key = tuple(sorted(f)) or ("NONE",)
        fam[key] += 1; ex.setdefault(key, fn)
    for k, v in fam.most_common(): print(v, k, ex[k])
