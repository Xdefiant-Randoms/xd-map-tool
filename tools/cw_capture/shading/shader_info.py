import os, re, collections
import dxlib

SIGN = "xyzw"

def tex_leaves(deps):
    return sorted({(l[1], l[2]) for l in deps if l[0] == "tex"})

def const_leaves(deps):
    return sorted({l[1] for l in deps if l[0] == "const"})

def in_leaves(deps):
    return sorted({(l[1], l[2]) for l in deps if l[0] == "in"})

def _users(s):
    u = collections.defaultdict(list)
    for v in s.values.values():
        for r in v.refs:
            u[r].append(v)
    return u

def _is_num(text, k):
    return re.search(r", %s\s*$" % re.escape(k), text) is not None

def _const_operand(v, val):
    for m in re.finditer(r"(?:^|[ ,(])(0x[0-9A-Fa-f]{16}|-?\d+\.\d+e[+-]\d+)(?=[ ,)]|$)", v.text):
        x = dxlib.float_of(m.group(1))
        if x is not None and abs(x - val) < 1e-6:
            return True
    return False

def tint_value_refs(s, member):
    off = next((o for n, t, o in (s.members or s.globals) if n == member), None)
    if off is None:
        return None
    refs = {}
    if s.mid_id is None:
        for v in s.values.values():
            m = re.match(r"extractvalue %dx\.types\.CBufRet\.f32 %(\d+), (\d)", v.text)
            if not m:
                continue
            ld = s.values.get(int(m.group(1)))
            mm = re.search(r"cbufferLoadLegacy\.f32\(i32 59, %dx\.types\.Handle %(\d+), i32 (\d+)\)", ld.text) if ld else None
            if not mm:
                continue
            hv = s.values.get(int(mm.group(1)))
            hm = re.search(r"createHandle\(i32 57, i8 2, i32 (\d+),", hv.text) if hv else None
            if not hm or s.res.get((2, int(hm.group(1)))) != "$Globals":
                continue
            byte = int(mm.group(2)) * 16 + int(m.group(2)) * 4
            for c in range(3):
                if byte == off + 4 * c:
                    refs[c] = v.id
        return refs
    for v in s.values.values():
        m = re.match(r"extractvalue %dx\.types\.ResRet\.f32 %(\d+), (\d)", v.text)
        if not m:
            continue
        ld = s.values.get(int(m.group(1)))
        if ld is None:
            continue
        mm = re.search(r"bufferLoad\.f32\(i32 68, %dx\.types\.Handle %(\d+), i32 %\d+, i32 (\d+)\)", ld.text)
        if mm and int(mm.group(1)) in s.mid_handle and int(mm.group(2)) == off:
            refs[int(m.group(2))] = v.id
    return refs

def classify_tint(s, member, users):
    refs = tint_value_refs(s, member)
    if not refs:
        return {"mode": "absent"}
    modes = collections.Counter()
    masks = collections.Counter()
    for c, rid in refs.items():
        seen = False
        for u in users.get(rid, []):
            t = u.text
            if t.startswith("fadd") and _const_operand(u, -1.0):
                S = u.id
                for u2 in users.get(S, []):
                    if u2.text.startswith("fmul"):
                        other = [r for r in u2.refs if r != S]
                        if len(other) != 1:
                            continue
                        mdeps = s.deps(other[0])
                        tl = tex_leaves(mdeps)
                        if len(tl) == 1 and not (set(const_leaves(mdeps)) - {member}):
                            modes["lerp"] += 1
                            masks[tl[0]] += 1
                        else:
                            modes["lerp_complex"] += 1
                        seen = True
                    elif "FMad" in t or "tertiary" in u2.text:
                        modes["lerp_fma"] += 1
                        seen = True
                if not seen:
                    modes["tint_minus_one_other"] += 1
                    seen = True
            elif t.startswith("fmul"):
                other = [r for r in u.refs if r != rid]
                od = s.deps(other[0]) if other else frozenset()
                if any(l[0] == "tex" and l[1] == "colorMap" for l in od) or any(l[0] == "in" for l in od):
                    modes["multiply"] += 1
                else:
                    modes["multiply_other"] += 1
                seen = True
            elif "tertiary" in t:
                modes["fma"] += 1
                seen = True
        if not seen:
            modes["unused"] += 1
    top = modes.most_common(1)[0][0] if modes else "absent"
    mask = masks.most_common(1)[0][0] if masks else None
    return {"mode": top, "modes": dict(modes), "mask": mask}


def analyse(path):
    s = dxlib.load(path)
    users = _users(s)
    tg = s.target_stores()
    out = {"layout_size": s.elem_size, "n_targets": len(tg),
           "members": {n: [t, o] for n, t, o in (s.members or s.globals)}}
    alb = set()
    for c in range(3):
        r = tg[0].get(c)
        if r is not None and not isinstance(r, float):
            alb |= s.deps(r)
    wref = tg[0].get(3)
    wdeps = frozenset() if wref is None or isinstance(wref, float) else s.deps(wref)
    ddeps = set()
    nd = 0
    for c, b in s.discards:
        nd += 1
        for cc, pol in s.block_cond.get(b, []):
            ddeps |= s.deps(cc)
    colour_rgb_albedo = sorted({l[2] for l in alb if l[0] == "in" and l[1] == "COLOR0" and l[2] < 3})
    all_deps = set(alb) | set(wdeps) | set(ddeps)
    for row in tg:
        for c, r in tg[row].items():
            if not isinstance(r, float):
                all_deps |= s.deps(r)
    c0_any = sorted({l[2] for l in all_deps if l[0] == "in" and l[1] == "COLOR0" and l[2] < 3})
    c1_any = sorted({l[2] for l in all_deps if l[0] == "in" and (l[1] == "COLOR1" or (l[1] == "COLOR0" and l[2] == 3))})
    out["vertex_colour_albedo_channels"] = "".join(SIGN[c] for c in colour_rgb_albedo)
    out["vertex_colour_any_channels"] = "".join(SIGN[c] for c in c0_any)
    is_va = lambda l: l[0] == "in" and (l[1] == "COLOR1" or (l[1] == "COLOR0" and l[2] == 3))
    out["vertex_alpha_albedo"] = any(is_va(l) for l in alb)
    out["vertex_alpha_alpha"] = any(is_va(l) for l in wdeps | frozenset(ddeps))
    out["vertex_alpha_any"] = bool(c1_any)
    out["has_colour0_input"] = any(v[0] == "COLOR" and v[1] == 0 for v in s.sig_in.values())
    out["alpha_write"] = {"deps_tex": tex_leaves(wdeps), "deps_const": const_leaves(wdeps),
                          "nonconst": bool(wdeps)}
    out["alpha_test"] = {"n_discard": nd, "deps_tex": tex_leaves(ddeps), "deps_const": const_leaves(ddeps),
                         "vertex_alpha": any(is_va(l) for l in ddeps),
                         "vertex_colour": any(l[0] == "in" and l[1] == "COLOR0" for l in ddeps)}
    wl = {l for l in wdeps if l[0] in ("tex", "const", "in")}
    out["albedo_includes_alpha_deps"] = bool(wl) and wl <= set(alb)
    out["albedo_tex"] = tex_leaves(alb)
    out["albedo_const"] = const_leaves(alb)
    names = {n for n, t, o in (s.members or s.globals)}
    out["tint"] = {}
    for member in sorted(n for n in names if "Tint" in n and "spec" not in n.lower()):
        out["tint"][member] = classify_tint(s, member, users)
    out["resources"] = sorted(set(s.res.values()))
    return out
