#!/usr/bin/env python3
import os, sys, json, struct, math, collections, re, subprocess
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.setrecursionlimit(20000)
import dxlib, shader_info, alpha_fit

if len(sys.argv) < 2:
    raise SystemExit("usage: build_shading_table.py <capture folder> [output dir]")
EX = os.path.abspath(sys.argv[1])
OUT = os.path.abspath(sys.argv[2]) if len(sys.argv) > 2 else os.path.join(EX, "tints")
MASK60 = 0x0FFFFFFFFFFFFFFF
LIVE = os.path.join(EX, "tints", "live_unreadable")
os.makedirs(OUT, exist_ok=True)
for _root, _dirs, _files in os.walk(os.path.join(EX, "terrain_source")):
    if "evidence.json" in _files and os.path.basename(_root) == "research":
        os.environ["CW_TERRAIN_RESEARCH"] = _root
        break
DXC = r"C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\dxc.exe"
SHDIR = os.path.join(EX, "tints", "shaders")
DUMP = os.path.join(OUT, "dxc_dump")
EVCAP = os.environ.get("CW_TERRAIN_RESEARCH", "")
M64 = (1 << 64) - 1
SEM_FALLBACK = {"colorMap": "0xA0AB1041", "normalMap": "0x59D30D0F", "tintMask": "0x199A03D3"}
CH = "rgba"
TYPE_N = {"float": 1, "float2": 2, "float3": 3, "float4": 4, "uint": 1, "bool": 1, "int": 1, "uint2": 2, "uint3": 3, "uint4": 4}


def fnv60(name):
    h = 0xCBF29CE484222325
    for c in name.lower().encode():
        h = ((h ^ c) * 0x100000001B3) & M64
    return h & 0x0FFFFFFFFFFFFFFF


def ensure_dumps():
    os.makedirs(DUMP, exist_ok=True)
    for f in sorted(os.listdir(SHDIR)):
        if not f.endswith(".dxil"):
            continue
        o = os.path.join(DUMP, f + ".txt")
        if not os.path.exists(o) or os.path.getsize(o) == 0:
            r = subprocess.run([DXC, "-dumpbin", os.path.join(SHDIR, f)], capture_output=True)
            open(o, "wb").write(r.stdout)


def ensure_live_dumps():
    d = os.path.join(OUT, "dxc_dump_live")
    os.makedirs(d, exist_ok=True)
    sd = os.path.join(LIVE, "shaders")
    for f in sorted(os.listdir(sd)):
        if f.endswith("_s3.dxil"):
            o = os.path.join(d, f + ".txt")
            if not os.path.exists(o) or os.path.getsize(o) == 0:
                open(o, "wb").write(subprocess.run([DXC, "-dumpbin", os.path.join(sd, f)], capture_output=True).stdout)
    return d


SEM = json.load(open(os.path.join(HERE, "member_semantic.json")))
SEM_STATIC = {}
def sem(member):
    if member in SEM:
        return SEM[member]["semantic"]
    return SEM_FALLBACK.get(member) or SEM_STATIC.get(member)


def tex_ref(member, comp):
    return {"member": member, "semantic": sem(member), "channel": CH[comp]}


def techset_facts(th, paths, order=(13, 14)):
    pu = next(p for p in order if p in paths)
    prim = paths[pu]
    s = dxlib.load(prim)
    info = shader_info.analyse(prim)
    f = {"pass_used": pu, "layout_size": s.elem_size, "members": info["members"],
         "n_targets": info["n_targets"], "resources": info["resources"],
         "targets": sorted(s.target_stores())}
    tint = {}
    for member, t in info["tint"].items():
        if member.startswith(("wldSpace", "grass")):
            continue
        e = {"mode": t["mode"]}
        if t.get("mask"):
            e["mask"] = tex_ref(t["mask"][0], t["mask"][1])
        tint[member] = e
    f["tint"] = tint
    f["vertex_colour_albedo_channels"] = info["vertex_colour_albedo_channels"]
    f["vertex_colour_any_channels"] = info["vertex_colour_any_channels"]
    f["uses_vertex_colour_rgb"] = info["vertex_colour_albedo_channels"] == "xyz"
    f["uses_vertex_alpha"] = bool(info["vertex_alpha_albedo"] or info["vertex_alpha_alpha"])
    tg = s.target_stores()
    wref = tg[0].get(3)
    alpha = None
    if wref is not None and not isinstance(wref, float) and s.deps(wref):
        fam, leaves = alpha_fit.fit(s, wref)
        res = info["resources"]
        if any(l[0] == "const" and l[1] == "samplesAndHeightScale" for l in leaves):
            kind = "pom_height"
            f["pom_height_in_target0w"] = True
        elif "volDecalRevealTexture" in res or "volDecalInstanceBuffer" in res:
            kind = "volume_decal"
        else:
            kind = fam
        if kind != "pom_height":
            alpha = {"mode": "blend", "formula": kind, "premultiplied": bool(info["albedo_includes_alpha_deps"]),
                     "factors": factors(leaves), "primary": primary_source(leaves)}
            if kind == "volume_decal":
                alpha["note"] = "projected decal: alpha = reveal function of volDecalRevealTexture/revealMap with depth (floatZSampler) clip; not reproducible from a mesh. Approximate with colorMap.a * revealMap.r"
    f["alpha"] = alpha
    at = None
    if s.discards:
        tests = alpha_fit.alpha_test_info(s)
        t0 = next((t for t in tests if t.get("x_leaves") is not None and t.get("threshold") is not None), None)
        if t0 is not None:
            leaves = [tuple(l) for l in t0["x_leaves"]]
            at = {"discard_if": "x < %g" % t0["threshold"] if t0.get("pred", "").endswith("lt") else "x %s %g" % (t0.get("pred"), t0["threshold"]),
                  "threshold": t0["threshold"], "formula": t0["x_family"], "factors": factors(leaves),
                  "primary": primary_source(leaves), "n_discard_sites": len(tests)}
            if "floatZSampler" in info["resources"]:
                at["formula"] = "depth_clip"
        else:
            at = {"formula": "unparsed", "n_discard_sites": len(tests)}
    f["alpha_test"] = at
    f["blend"] = "alpha" if alpha else "opaque"
    return f


def factors(leaves):
    out = []
    for kind, name, comp in leaves:
        if kind == "tex":
            out.append({"tex": tex_ref(name, comp)})
        elif kind == "const":
            out.append({"const": name, "comp": comp})
        elif kind == "in":
            if name == "COLOR1" or (name == "COLOR0" and comp == 3):
                out.append({"vertex_alpha": True})
            elif name == "COLOR0":
                out.append({"vertex_colour": "xyzw"[comp]})
            else:
                out.append({"input": name, "comp": comp})
    return out


PRIO = ["alphaMap", "revealMap", "colorMap"]
def primary_source(leaves):
    tl = [(n, c) for k, n, c in leaves if k == "tex"]
    for m in PRIO:
        for n, c in tl:
            if n == m:
                return tex_ref(n, c)
    return tex_ref(*tl[0]) if tl else None


def legacy_facts(th, paths):
    f = techset_facts(th, paths, order=(3, 5, 6, 7))
    texts = [open(path, encoding="utf-8").read() for path in paths.values()]
    f["no_constant_buffers"] = bool(texts) and all(
        "Resource Bindings:" in text and "define void" in text
        and not re.search(r"^;.*\bcbuffer\b", text, re.M)
        and "dx.op.cbufferLoad" not in text for text in texts)

    if f["pass_used"] == 3:
        f["blend"] = "normal_only" if 0 not in f["targets"] else ("alpha" if f["alpha"] else "opaque")
        f["blend_src"] = "read"
    else:
        f["blend"] = "alpha" if f["alpha"] else None
        f["blend_src"] = "inferred-low"
    return f


def vote_static_semantics(live_rows, TECH_L):
    known = {m: v["semantic"] for m, v in SEM.items()}
    known.update(SEM_FALLBACK)
    known_sems = set(known.values())
    skip = ("code_", "g", "Per", "$", "model", "light", "visible", "ref", "shader", "resolved", "floatZ")
    votes = collections.defaultdict(collections.Counter)
    for r in live_rows:
        T = TECH_L.get(r["techset_hash"][2:].lower().zfill(16))
        if not T or "error" in T:
            continue
        names = {n for n in T["resources"] if n not in known and not n.startswith(skip) and n.endswith(("Map", "Mask", "Tex"))}
        sems = {"0x%08X" % int(i["semantic"], 16) for i in r["image_table"]} - known_sems
        if len(names) == 1 and len(sems) == 1:
            votes[next(iter(names))][next(iter(sems))] += 1
    out = {}
    for n, c in votes.items():
        (sv, k), = c.most_common(1)
        if k >= 3 and len(c) == 1:
            out[n] = sv
    return out


class Evidence:
    def __init__(self):
        import evidence_lib as ev
        self.ev = ev
        self.ts = {}
        for k in ev.ST:
            if k.startswith("techsets/"):
                self.ts[ev.u64(ev.blob(k), 0)] = k
        os.makedirs(os.path.join(OUT, "evdump"), exist_ok=True)

    def ps_text(self, x):
        f = os.path.join(self.ev.CAP, "shaders", "0x%X.dxil.bin" % x)
        if not os.path.exists(f):
            return None
        out = os.path.join(OUT, "evdump", os.path.basename(f) + ".txt")
        if not os.path.exists(out):
            r = subprocess.run([DXC, "-dumpbin", f], capture_output=True)
            open(out, "wb").write(r.stdout)
        return out

    def legacy(self, th):
        k = self.ts.get(th)
        if not k:
            return None
        ev = self.ev
        b = ev.blob(k)
        res = {}
        for i in range(18):
            p = ev.u64(b, 24 + 8 * i)
            if not p:
                continue
            st = ev.blob("techniques/0x%X.stages.bin" % p)
            if not st:
                continue
            x = ev.u64(st, 24)
            path = self.ps_text(x) if x else None
            if not path:
                continue
            s = dxlib.load(path)
            tg = s.target_stores()
            wref = tg[0].get(3)
            wd = frozenset() if wref is None or isinstance(wref, float) else s.deps(wref)
            res[i] = {"targets": sorted(tg), "alpha_write": bool(wd), "discard": bool(s.discards),
                      "alpha_tex": sorted({"%s.%s" % (l[1], CH[l[2]]) for l in wd if l[0] == "tex"}),
                      "textures": sorted(n for (c, _), n in s.res.items() if c == 0 and n not in ("code_2DTextures", "g_MaterialInstanceData"))}
        return res


def decode(words, members, member):
    t, off = members[member]
    n = TYPE_N.get(t, 1)
    w = words[off // 4: off // 4 + n]
    if len(w) < n:
        return None
    if t.startswith("float"):
        v = list(struct.unpack("<%df" % n, struct.pack("<%dI" % n, *w)))
        if not all(math.isfinite(x) for x in v):
            return None
        return [round(x, 6) for x in v] if n > 1 else round(v[0], 6)
    return w[0] if n == 1 else list(w)


def merge_legacy_constants(table):
    path = os.path.join(EX, "tints", "legacy", "consts.json")
    if not os.path.isfile(path):
        return
    consts = {int(k, 16) & MASK60: v for k, v in json.load(open(path)).items()}
    tint_masked = set()
    live = os.path.join(LIVE, "unreadable.jsonl")
    if os.path.isfile(live):
        for line in open(live):
            r = json.loads(line)
            if any(int(i.get("semantic", "0"), 16) == 0x199A03D3 for i in r.get("image_table", [])):
                tint_masked.add(int(r["name_hash"], 16) & MASK60)
    merged = tinted = glass = 0
    for key, rec in table.items():
        h = int(key, 16) & MASK60
        c = consts.get(h)
        if rec.get("status") != "instance_unreadable" or not c:
            continue
        merged += 1
        rec["status"] = "decoded_legacy"
        rec["shader_constants"] = dict(c)
        rec["colorTint_src"] = "legacy constant region (legacy_consts.py)"
        tints = {k: v for k, v in c.items() if "Tint" in k and isinstance(v, list) and len(v) >= 3}
        if tints:
            rec["tints"] = tints
        if isinstance(c.get("colorTint"), list) and len(c["colorTint"]) >= 3:
            rgb = [float(x) for x in c["colorTint"][:3]]
            rec["colorTint"] = rgb
            rec["tint_applied"] = True
            rec["primary_tint"] = {"member": "colorTint", "value": rgb, "mode": "lerp"}
            masked = h in tint_masked
            rec["tint_mask_member"] = "tintMask" if masked else "colorMap"
            rec["tint_mask_channel"] = "r" if masked else "a"
            rec["tint_mask_semantic"] = "0x199A03D3" if masked else "0xA0AB1041"
            tinted += 1
        alpha_members = ("alphaScalar", "alphaScalar2", "baseAlphaScalar",
                         "alphaRevealRamp", "alphaRevealSoftEdge", "invertRevealMap",
                         "revealScale", "revealOffset", "revealRotation")
        for field in ("alpha", "alpha_test"):
            alpha = rec.get(field)
            if alpha:
                params = alpha.setdefault("params", {})
                for member in alpha_members:
                    if member in c:
                        params[member] = c[member]
        if "tintAmount" in c and rec.get("blend") == "alpha":
            opacity = min(1.0, max(0.0, 0.08 + 0.92 * float(c["tintAmount"])))
            alpha = rec.get("alpha") or {"mode": "blend", "formula": "glass", "factors": [], "primary": None}
            alpha.setdefault("params", {})["alphaScalar"] = opacity
            rec["alpha"] = alpha
            glass += 1
    print("legacy constants: %d materials merged, %d tinted, %d glass opacities" % (merged, tinted, glass))


def main():
    ensure_dumps()
    by_ts = collections.defaultdict(dict)
    for fn in os.listdir(DUMP):
        th, p = fn.split("_p")
        by_ts[th][int(p[:2])] = os.path.join(DUMP, fn)
    TECH = {}
    for th, paths in sorted(by_ts.items()):
        try:
            TECH[th] = techset_facts(th, paths)
        except Exception as e:
            TECH[th] = {"error": repr(e)}
    live_rows, TECH_L = [], {}
    if os.path.exists(os.path.join(LIVE, "unreadable.jsonl")) and not os.environ.get("CW_NO_LIVE"):
        d = ensure_live_dumps()
        by_l = collections.defaultdict(dict)
        for fn in os.listdir(d):
            th, p = fn.split("_")[:2]
            by_l[th][int(p[1:])] = os.path.join(d, fn)
        for th, paths in sorted(by_l.items()):
            try:
                TECH_L[th] = legacy_facts(th, paths)
            except Exception as e:
                TECH_L[th] = {"error": repr(e)}
        live_rows = [json.loads(ln) for ln in open(os.path.join(LIVE, "unreadable.jsonl"))]
        SEM_STATIC.update(vote_static_semantics(live_rows, TECH_L))
        json.dump({"techsets": TECH_L, "static_semantics": SEM_STATIC}, open(os.path.join(OUT, "techset_report_live.json"), "w"), indent=1, default=list)
        print("live legacy techsets with a PS:", len(TECH_L), "| static semantics voted:", SEM_STATIC)
    json.dump(TECH, open(os.path.join(OUT, "techset_report.json"), "w"), indent=1, default=list)

    rows = {}
    dup = collections.Counter()
    for ln in open(os.path.join(EX, "tints", "materials.jsonl")):
        r = json.loads(ln)
        h = int(r["name_hash"], 16)
        if h in rows:
            dup[h] += 1
            if rows[h].get("error") and not r.get("error"):
                rows[h] = r
            continue
        rows[h] = r
    evi = Evidence()
    table = {}
    before_live = {}
    stats = collections.Counter()
    prior_cmp = collections.Counter()
    for h, r in rows.items():
        key = "0x%X" % h
        th = r["techset_hash"][2:].lower().zfill(16)
        rec = {"name": r.get("name"), "techset": r["techset_hash"], "status": None, "colorTint": None, "tints": {},
               "tint_applied": None, "tint_mask_semantic": None, "tint_mask_member": None, "tint_mask_channel": None,
               "alpha": None, "alpha_test": None, "blend": None, "uses_vertex_colour_rgb": None, "uses_vertex_alpha": None,
               "derivation": {}}
        T = TECH.get(th)
        if r.get("error"):
            rec["status"] = "instance_unreadable"
            lg = evi.legacy(int(r["techset_hash"], 16))
            if lg:
                g = lg.get(3)
                rec["legacy_pass3"] = g
                if g:
                    if 0 not in g["targets"]:
                        rec["blend"] = "normal_only"
                    elif g["alpha_write"]:
                        rec["blend"] = "alpha"
                    else:
                        rec["blend"] = "opaque"
                    rec["derivation"]["blend"] = "inferred (terrain-evidence pass-3 PS output targets; constants unreadable)"
                    if g["alpha_tex"]:
                        rec["alpha"] = {"mode": "blend" if g["alpha_write"] else "test", "primary": {"member": g["alpha_tex"][0].split(".")[0], "semantic": None, "channel": g["alpha_tex"][0].split(".")[1]}}
                else:
                    rec["derivation"]["blend"] = "unknown (no pass-3 PS in evidence)"
            else:
                rec["derivation"]["blend"] = "unknown (techset not captured, instance pointer null)"
            stats["unreadable"] += 1
            before_live[key] = rec["blend"]
            L = TECH_L.get(th)
            if L and "error" not in L:
                rec["legacy_pass"] = L["pass_used"]
                rec["blend"] = L["blend"]
                if L["blend"]:
                    rec["derivation"]["blend"] = "read (live legacy pass-3 PS output targets / Target0.w)" if L["pass_used"] == 3 else "inferred-low (live forward-pass PS: Target0.w written => alpha; engine blend state unknown)"
                else:
                    rec["derivation"]["blend"] = "unknown (forward pass without alpha write)"
                tinf = L["tint"].get("colorTint")
                if tinf:
                    rec["tint_applied"] = tinf["mode"] in ("lerp", "multiply")
                    if tinf["mode"] == "lerp" and tinf.get("mask"):
                        rec["tint_mask_semantic"] = sem(tinf["mask"]["member"])
                        rec["tint_mask_member"] = tinf["mask"]["member"]
                        rec["tint_mask_channel"] = tinf["mask"]["channel"]
                for k in ("alpha", "alpha_test"):
                    if L[k]:
                        a = json.loads(json.dumps(L[k]))
                        a["params"] = {}
                        for t in a.get("factors", []):
                            if "tex" in t:
                                t["tex"]["semantic"] = sem(t["tex"]["member"])
                        if a.get("primary"):
                            a["primary"]["semantic"] = sem(a["primary"]["member"])
                        rec[k] = a
                rec["uses_vertex_colour_rgb"] = L["uses_vertex_colour_rgb"]
                if L["vertex_colour_any_channels"] and not L["uses_vertex_colour_rgb"]:
                    rec["vertex_colour_partial_channels"] = L["vertex_colour_any_channels"]
                rec["uses_vertex_alpha"] = L["uses_vertex_alpha"]
                rec["colorTint_src"] = "unknown (legacy materials: per-material constant image not recoverable offline)"
                if L.get("no_constant_buffers"):
                    rec["status"] = "decoded_legacy"
                    rec["tint_applied"] = False
                    rec["colorTint_src"] = "absent: captured legacy pixel shaders have no constant buffers"
                    rec["derivation"]["constants"] = "verified absent in all captured legacy pixel shaders"
                stats["unreadable_with_live_shader"] += 1
            stats["unreadable_blend_" + str(rec["blend"])] += 1
            table[key] = rec
            continue
        if not T or "error" in T:
            rec["status"] = "no_shader"
            stats["no_shader"] += 1
            table[key] = rec
            continue
        words = [int(w, 16) for w in r["words"]]
        if T["layout_size"] != len(words) * 4:
            rec["status"] = "layout_mismatch"
            stats["layout_mismatch"] += 1
            table[key] = rec
            continue
        rec["status"] = "decoded"
        mem = T["members"]
        rec["shader_constants"] = {name: value for name in mem
                                   if (value := decode(words, mem, name)) is not None}
        for m, (t, off) in mem.items():
            if "Tint" in m and t == "float3" and not m.startswith(("spec", "wldSpace")):
                v = decode(words, mem, m)
                if v is not None:
                    rec["tints"][m] = v
        ct = rec["tints"].get("colorTint")
        rec["colorTint"] = ct
        for m in ("colorTint", "colorTintSoftLight", "colorTintColorLight", "colorTint1", "frayTint", "transColorTint"):
            if m in rec["tints"]:
                rec["primary_tint"] = {"member": m, "value": rec["tints"][m], "mode": T["tint"].get(m, {}).get("mode")}
                break
        tinf = T["tint"].get("colorTint")
        if tinf:
            rec["tint_applied"] = tinf["mode"] in ("lerp", "multiply")
            if tinf["mode"] == "lerp" and tinf.get("mask"):
                rec["tint_mask_semantic"] = tinf["mask"]["semantic"]
                rec["tint_mask_member"] = tinf["mask"]["member"]
                rec["tint_mask_channel"] = tinf["mask"]["channel"]
            elif tinf["mode"] == "multiply":
                rec["tint_mask_member"] = None
        rec["derivation"]["colorTint"] = "read (payload word offset from PS g_MaterialInstanceData layout)" if ct else ("n/a (shader has no colorTint member)" if "colorTint" not in mem else "read failed")
        rec["derivation"]["tint_mask"] = "read (DXIL lerp(1,tint,M) dataflow; member->semantic voted over terrain evidence)" if rec["tint_mask_member"] else "n/a"
        extra = {}
        for m, tt in T["tint"].items():
            if m != "colorTint" and m in rec["tints"]:
                extra[m] = {"mode": tt["mode"], "mask": tt.get("mask")}
        if extra:
            rec["tint_layers"] = extra
        if T["alpha"]:
            a = json.loads(json.dumps(T["alpha"]))
            params = {}
            for m in ("alphaScalar", "alphaScalar2", "baseAlphaScalar", "alphaRevealRamp", "alphaRevealSoftEdge"):
                if m in mem:
                    params[m] = decode(words, mem, m)
            if "invertRevealMap" in mem:
                params["invertRevealMap"] = bool(decode(words, mem, "invertRevealMap"))
            a["params"] = params
            rec["alpha"] = a
            rec["derivation"]["alpha"] = "read (Target0.w cone fitted numerically to closed form; params read from payload)" if a["formula"] not in ("complex", "volume_decal", "height_decal") else "inferred (sources from DXIL deps; formula not closed-form fitted)"
        if T["alpha_test"]:
            a = json.loads(json.dumps(T["alpha_test"]))
            params = {}
            for m in ("alphaScalar", "alphaScalar2", "baseAlphaScalar", "alphaRevealRamp", "alphaRevealSoftEdge"):
                if m in mem:
                    params[m] = decode(words, mem, m)
            if "invertRevealMap" in mem:
                params["invertRevealMap"] = bool(decode(words, mem, "invertRevealMap"))
            a["params"] = params
            rec["alpha_test"] = a
        rec["blend"] = T["blend"]
        rec["derivation"]["blend"] = "read (decal PS writes alpha to Target0.w with premultiplied colour => alpha; else opaque). Blend state itself is not in the shader; multiply/add not present in GBuffer passes"
        rec["uses_vertex_colour_rgb"] = T["uses_vertex_colour_rgb"]
        if T["vertex_colour_any_channels"] and not T["uses_vertex_colour_rgb"]:
            rec["vertex_colour_partial_channels"] = T["vertex_colour_any_channels"]
        rec["uses_vertex_alpha"] = T["uses_vertex_alpha"]
        if T["uses_vertex_colour_rgb"]:
            rec["vertex_colour_formula"] = "albedo.rgb *= COLOR0.rgb (per channel, linear; numerically verified on 183/185 such techsets)"
        rec["derivation"]["vertex"] = "read (DXIL COLOR0.xyz / COLOR1 dataflow to Target0.xyz, Target0.w, discard predicate); VS mapping of vertex RGBA->COLOR0/COLOR1 inferred"
        rec["techset_pass_used"] = T["pass_used"]
        stats["decoded"] += 1
        if ct:
            stats["decoded_with_colorTint"] += 1
        if r.get("colorTint"):
            prior_cmp["prior_tint_equal" if all(abs(a - b) < 1e-5 for a, b in zip(ct or [9, 9, 9], r["colorTint"])) else "prior_tint_differs"] += 1
        table[key] = rec

    vote = collections.defaultdict(collections.Counter)
    semset = {}
    for h, r in rows.items():
        if r.get("error"):
            ss = frozenset(r["image_semantics"])
            semset[h] = ss
            rec = table["0x%X" % h]
            if rec["blend"] and "evidence" in rec["derivation"].get("blend", ""):
                vote[ss][rec["blend"]] += 1
    for h, ss in semset.items():
        rec = table["0x%X" % h]
        if rec["blend"] is None and ss in vote:
            c = vote[ss]
            if len(c) == 1 and sum(c.values()) >= 3:
                rec["blend"] = next(iter(c))
                rec["derivation"]["blend"] = "inferred-low (same image-semantic set as %d evidence-covered unreadable materials, all '%s')" % (sum(c.values()), rec["blend"])
                stats["unreadable_blend_voted"] += 1
    stats["unreadable_blend_still_unknown"] = sum(1 for h in semset if table["0x%X" % h]["blend"] is None)
    for rec in table.values():
        d = rec.pop("derivation", {})
        rec["blend_src"] = "read" if rec["status"] == "decoded" else ("inferred" if rec["blend"] else "unknown")
        if d.get("blend", "").startswith("read (live"):
            rec["blend_src"] = "read"
        elif d.get("blend", "").startswith("inferred-low (live"):
            rec["blend_src"] = "inferred-low"
        if rec["status"] == "instance_unreadable":
            rec.pop("legacy_pass3", None) if not rec["blend"] else None
        if "inferred-low" in d.get("blend", ""):
            rec["blend_src"] = "inferred-low"
    merge_legacy_constants(table)
    json.dump(table, open(os.path.join(OUT, "shading_table.json"), "w"), separators=(",", ":"), default=list)

    world = json.load(open(os.path.join(EX, "world", "materials.json")))
    wh = {int(v["name_hash"], 16) for v in world.values()}
    root = os.path.join(EX, "assets", "models")
    mh = {}
    for m in os.listdir(root):
        d = os.path.join(root, m, "_mat_info")
        if not os.path.isdir(d):
            continue
        for fn in os.listdir(d):
            if fn.endswith("_images_failed.txt") or not fn.endswith(".txt"):
                continue
            first = open(os.path.join(d, fn), errors="replace").readline().strip()
            name = first.split(": ", 1)[1] if ": " in first else fn[:-4]
            hh = int(name[10:], 16) if name.startswith("xmaterial_") else fnv60(name)
            mh[hh] = name

    def cov(hs, label):
        c = collections.Counter()
        for h in hs:
            rec = table.get("0x%X" % h)
            if not rec:
                c["not_in_capture"] += 1
                continue
            c[rec["status"]] += 1
            if rec["status"] == "decoded":
                c["colorTint_decoded"] += bool(rec["colorTint"])
                c["tint_mask_known"] += bool(rec["tint_mask_member"])
                c["alpha_blend"] += bool(rec["alpha"])
                c["alpha_test"] += bool(rec["alpha_test"])
                c["uses_vertex_colour_rgb"] += bool(rec["uses_vertex_colour_rgb"])
                c["uses_vertex_alpha"] += bool(rec["uses_vertex_alpha"])
            else:
                c["blend_inferred_" + str(rec["blend"])] += 1
                c["legacy_blend_known"] += rec["blend"] is not None
                c["legacy_tint_mask_known"] += bool(rec["tint_mask_member"])
                c["legacy_alpha_or_test"] += bool(rec["alpha"] or rec["alpha_test"])
                c["legacy_vertex_flags_known"] += rec["uses_vertex_alpha"] is not None
                c["legacy_uses_vertex_colour_rgb"] += bool(rec["uses_vertex_colour_rgb"])
        c["total"] = len(hs)
        return dict(c)
    prio = {k: table[k] for k in ("0x%X" % h for h in (wh | set(mh))) if k in table}
    json.dump(prio, open(os.path.join(OUT, "shading_table_priority.json"), "w"), separators=(",", ":"), default=list)
    cover = {"world_279": cov(wh, "world"), "model_materials": cov(set(mh), "models"), "all_capture": dict(stats),
             "duplicate_name_hash_rows": sum(dup.values()), "prior_worker_tint_vs_layout": dict(prior_cmp)}
    tc = collections.Counter()
    for th, T in TECH.items():
        if "error" in T:
            tc["error"] += 1
            continue
        tc["techsets"] += 1
        tc["blend_" + T["blend"]] += 1
        if T["alpha"]:
            tc["alpha_" + T["alpha"]["formula"]] += 1
        if T["alpha_test"]:
            tc["alpha_test_" + str(T["alpha_test"].get("formula"))] += 1
        tc["uses_vertex_colour_rgb"] += bool(T["uses_vertex_colour_rgb"])
        tc["uses_vertex_alpha"] += bool(T["uses_vertex_alpha"])
        ct = T["tint"].get("colorTint")
        tc["colorTint_" + (ct["mode"] + ":" + (ct["mask"]["member"] if ct.get("mask") else "-") if ct else "no_member")] += 1
    cover["techset_stats"] = dict(tc)
    json.dump(cover, open(os.path.join(OUT, "coverage.json"), "w"), indent=1)
    write_meta()
    print(json.dumps(cover, indent=1))


def write_meta():
    meta = {
        "keys": "name_hash as '0x%X' (uppercase, no leading zeros), identical to materials.jsonl / world\\materials.json",
        "albedo": "albedo.rgb = colorMap.rgb * lerp(1, colorTint, M) [* COLOR0.rgb when uses_vertex_colour_rgb];  M = tintMask.r when tint_mask_member=='tintMask' else colorMap.a;"
                  " lerp(1,t,M) = 1 + M*(t-1).  Detail/mix shaders add colorTint1/2 layers (tint_layers) with their own masks (colorMapDetail2.a, ...).",
        "alpha": {
            "blend": "premultiplied output: Target0.rgb = albedo * a, Target0.w = a  => ordinary 'over' with straight colour albedo and coverage a",
            "formulas": {
                "product": "a = product of listed factors (tex channel values, payload consts such as alphaScalar, vertex_alpha=COLOR1)",
                "reveal": "R = invertRevealMap ? 1-revealMap.r : revealMap.r; t=sat(v*0.998+0.001); u=sat(1-t); p=sat(alphaRevealRamp); s=alphaRevealSoftEdge;"
                          " lo=sat(u - s*t^p); hi=sat(s*u^p + u); a = sat((R-lo)/(hi-lo))  (v = vertex alpha; v==1 -> hi==lo -> a = R>0 ? 1 : 0)",
                "colorMap.a*reveal*v": "a = colorMap.a * v * reveal(R, v)",
                "alphaMap.r*alphaScalar*v*reveal": "a = alphaMap.r * alphaScalar * v * reveal(R, v)",
                "volume_decal": "projected decal (depth clip + volDecalRevealTexture); approximate with primary source",
                "complex": "sources listed, closed form not fitted"},
            "alpha_test": "discard if x < threshold (always 0.5 except volume decals' depth clip); x per alpha_test.formula",
            "vertex_alpha": "COLOR1 scalar (x, or w when COLOR0 is present); assumed = world vertex RGBA8 alpha (VS not captured)",
        },
        "derivation": {"status=decoded": "all fields read: colorTint/tints from payload words at DXIL layout offsets; tint mask, alpha, blend, vertex flags from DXIL dataflow (blend_src=read)",
                       "status=instance_unreadable": "colorTint/alpha/vertex flags unknown (no MaterialInstanceData; legacy $Globals constants not captured); blend inferred from terrain-evidence pass-3 PS (blend_src=inferred) or by image-semantic-set vote (inferred-low) else null (unknown)"},
        "legacy_unreadable": {
            "what": "status=instance_unreadable materials have a null MaterialInstanceData: legacy (non-bindless) techsets whose PS reads a static-resource + $Globals interface",
            "source": "<capture>/tints/live_unreadable (read-only live dump): PS of pass 3 (legacy GBuffer) else 5/6/7 (forward) reflected with dxc -dumpbin",
            "fields": "blend, tint_mask_*, alpha/alpha_test (formula + sources, params empty), uses_vertex_colour_rgb, uses_vertex_alpha, legacy_pass; colorTint stays null",
            "colorTint": "not recoverable offline: the Material+0x38 blob of these materials is a resource/descriptor table, identical (<=3 distinct values per word) across all materials of a techset, with no per-material float constants",
            "blend": "pass 3: read from Target outputs (normal_only = never writes SV_Target0, i.e. volume normal decals; alpha = Target0.w written; opaque). Forward-only materials: 'alpha' is inferred-low (Target0.w written; engine blend state could be add/multiply), null when Target0.w constant",
            "vertex": "COLOR0 is RGBA in forward pass-5 shaders (COLOR0.w = vertex alpha); in pass 3/6/7 COLOR0.xyz rgb + COLOR1 scalar alpha, same as bindless"},
        "blend_states": "opaque | alpha | normal_only | null. multiply/add do not occur in the captured GBuffer passes; the engine blend state is not in the shader",
        "member_semantic": SEM,
    }
    json.dump(meta, open(os.path.join(OUT, "shading_table_meta.json"), "w"), indent=1)


if __name__ == "__main__":
    main()
