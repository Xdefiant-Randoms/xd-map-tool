"""XDefiant (Snowdrop) .mgraphobject reader / byte-exact writer / new-prop writer.

Format notes, evidence and open items: docs/xd/graphobject.md.

A .mgraphobject is a "BV2" binary table (magic FF 42 56 32), the same container as
.mbakedlevel / .muigraph / .mmaterial / .mbucket. Layers here:

  Bv2          container: strings, nodes (kind + words), root ref. parse()/serialize() are
               byte-exact (all 26,337 retail graph objects, see selftest).
  decode()     Bv2 -> python tree.  int, float (tag-1 ref), str, bool, None, list, dict, Hybrid
               (array + pairs), Vec (kinds 5-10), Uid (11/12), Native (other kinds).
  compile()    python tree -> Bv2 (children before parents, strings in first-use order).
  GraphObject  parse(bytes) / serialize() (byte-exact) + mesh_nodes() / connections().
  write_graphobject(path, mmb_path, bindings)   new prop: one prefab:MeshNormal per mesh name,
               shader + texture pins taken from the shader's own pinId table, no collision.

Usage: python graphobject.py selftest | info FILE | roundtrip FILE... | shader NAME
"""
import os
import re
import struct
import sys

MAGIC = b"\xffBV2"
WORDS = {1: 1, 2: 2, 3: 1, 4: 1, 5: 4, 6: 4, 7: 3, 8: 3, 9: 2, 10: 2, 11: 4, 12: 4, 13: 4}
NULL, TRUE, FALSE = 3, 7, 11
SHADER_ROOTS = [os.environ.get("XD_SHADER_ROOT", ""),
                r"../xd-server/Dumps/exported_files/raw_files"]
JUICE = (b"include snowdrop/modules/core/graphobject/graphobject_extradata.fruit\r\n\r\n"
         b"GraphObjectExtraData myExtraData\r\n{\r\n\tmyIsValid TRUE\r\n}\r\n\r\n")


def _rd(b, p, signed=False):
    k = b[p] & 3
    n = (1, 2, 4, 5)[k]
    v = int.from_bytes(b[p + (k == 3):p + n], "little", signed=signed)
    return (v if k == 3 else v >> 2), p + n


def _wr(v, signed=False):
    if signed:
        v &= 0xFFFFFFFF
        s = v - (1 << 32) if v & 0x80000000 else v
        sizes = ((-32 <= s < 32), (-8192 <= s < 8192), (-(1 << 29) <= s < (1 << 29)))
    else:
        s = v
        sizes = (v < 0x40, v < 0x4000, v < 0x40000000)
    for tag, ok in enumerate(sizes):
        if ok:
            return (((s << 2) | tag) & ((1 << (8 * (1, 2, 4)[tag])) - 1)).to_bytes((1, 2, 4)[tag], "little")
    return b"\x03" + (v & 0xFFFFFFFF).to_bytes(4, "little")


class Bv2:
    def __init__(self, version, root, strings, nodes):
        self.version, self.root, self.strings, self.nodes = version, root, strings, nodes

    @classmethod
    def parse(cls, data):
        if data[:4] != MAGIC:
            raise ValueError("not a BV2 table")
        p = 4
        hdr = []
        for _ in range(5):
            v, p = _rd(data, p)
            hdr.append(v)
        ver, ns, nn, _hashed, nw = hdr
        root, p = _rd(data, p, True)
        lens = []
        for _ in range(ns):
            v, p = _rd(data, p)
            lens.append(v >> 1)
        strings = []
        for n in lens:
            if data[p + n] != 0:
                raise ValueError("unterminated string")
            strings.append(data[p:p + n].decode("utf-8"))
            p += n + 1
        words = []
        for _ in range(nw):
            v, p = _rd(data, p, True)
            words.append(v & 0xFFFFFFFF)
        kinds = []
        for _ in range(nn):
            v, p = _rd(data, p)
            kinds.append(v >> 1)
        if p != len(data):
            raise ValueError("trailing bytes")
        nodes, o = [], 0
        for k in kinds:
            n = words[o] + 2 * (words[o + 1] + 1) if k == 0 else WORDS[k]
            nodes.append((k, words[o:o + n]))
            o += n
        if o != nw:
            raise ValueError("word count mismatch")
        return cls(ver, root & 0xFFFFFFFF, strings, nodes)

    def serialize(self):
        skey = [False] * len(self.strings)
        nkey = [False] * len(self.nodes)
        for k, b in self.nodes:
            if k == 0:
                for r in b[2 + b[0]:2 + b[0] + b[1]]:
                    if r & 3 == 2 and (r >> 3) < len(skey):
                        skey[r >> 3] = True
                    elif r & 3 == 3 and 0 <= (r >> 2) - 3 < len(nkey):
                        nkey[(r >> 2) - 3] = True
        words = [w for _, b in self.nodes for w in b]
        out = bytearray(MAGIC)
        for v in (self.version, len(self.strings), len(self.nodes), sum(nkey), len(words)):
            out += _wr(v)
        out += _wr(self.root, True)
        raw = [s.encode("utf-8") for s in self.strings]
        for r, f in zip(raw, skey):
            out += _wr((len(r) << 1) | f)
        for r in raw:
            out += r + b"\0"
        for w in words:
            out += _wr(w, True)
        for (k, _), f in zip(self.nodes, nkey):
            out += _wr((k << 1) | f)
        return bytes(out)


class PStr(str):
    pass


class Vec(tuple):
    kind = 0

    def __new__(cls, kind, vals):
        o = tuple.__new__(cls, vals)
        o.kind = kind
        return o

    def __eq__(self, other):
        return isinstance(other, Vec) and self.kind == other.kind and tuple.__eq__(self, other)

    __hash__ = tuple.__hash__


class Uid:
    def __init__(self, kind, hexstr):
        self.kind, self.hex = kind, hexstr

    def __eq__(self, o):
        return isinstance(o, Uid) and (self.kind, self.hex) == (o.kind, o.hex)

    def __hash__(self):
        return hash((self.kind, self.hex))


class Native:
    def __init__(self, kind, words):
        self.kind, self.words = kind, list(words)

    def __eq__(self, o):
        return isinstance(o, Native) and (self.kind, self.words) == (o.kind, o.words)

    def __hash__(self):
        return hash((self.kind, tuple(self.words)))


class Hybrid:

    def __init__(self, arr, d):
        self.arr, self.d = arr, d

    def __eq__(self, o):
        return isinstance(o, Hybrid) and self.arr == o.arr and self.d == o.d

    __hash__ = None


def _f32(w):
    return struct.unpack("<f", struct.pack("<I", w & 0xFFFFFFFF))[0]


def _s32(w):
    return w - (1 << 32) if w & 0x80000000 else w


def _packed_float_bits(ref):
    bits = (_s32(ref) >> 2) & 0x9FFFFFFF
    return (bits + 0x30000000) & 0xFFFFFFFF if bits & 0x7FFFFFFF else bits


def _pack_float_bits(bits):
    payload = ((bits - 0x30000000) & 0x7FFFFFFF) if bits & 0x7FFFFFFF else 0
    ref = ((payload << 2) & 0x7FFFFFFF) | (bits & 0x80000000) | 1
    return ref if _packed_float_bits(ref) == bits else None


def decode(bv):
    sys.setrecursionlimit(max(sys.getrecursionlimit(), 20000))

    def val(r):
        t = r & 3
        if t == 0:
            return _s32(r) >> 2
        if t == 1:
            return _f32(_packed_float_bits(r))
        if t == 2:
            return PStr(bv.strings[r >> 3]) if r & 4 else bv.strings[r >> 3]
        i = (r >> 2) - 3
        if i < 0:
            return (None, True, False)[i + 3]
        k, b = bv.nodes[i]
        if k == 0:
            c, p = b[0], b[1]
            arr = [val(x) for x in b[2:2 + c]]
            if not p:
                return arr
            d = {val(a): val(v) for a, v in zip(b[2 + c:2 + c + p], b[2 + c + p:])}
            return Hybrid(arr, d) if c else d
        if k in (11, 12):
            return Uid(k, "%016X%016X" % (b[0] | b[1] << 32, b[2] | b[3] << 32))
        if k in (5, 7, 9):
            return Vec(k, [_f32(x) for x in b])
        if k in (6, 8, 10):
            return Vec(k, [_s32(x) for x in b])
        return Native(k, b)

    return val(bv.root)


def _ksort(k):
    return (0, k, "") if isinstance(k, int) else (1, 0, k) if isinstance(k, str) else (2, 0, "%s%s" % (getattr(k, "kind", ""), getattr(k, "hex", k)))


class _Compiler:
    def __init__(self):
        self.strings, self.sidx, self.nodes, self.shared = [], {}, [], {}

    def s(self, v):
        if v not in self.sidx:
            self.sidx[v] = len(self.strings)
            self.strings.append(v)
        return self.sidx[v] << 3 | 2

    def node(self, kind, body):
        key = (kind, tuple(body))
        if key not in self.shared:
            self.nodes.append((kind, list(body)))
            self.shared[key] = (len(self.nodes) - 1 + 3) << 2 | 3
        return self.shared[key]

    def ref(self, v):
        if v is None:
            return NULL
        if v is True:
            return TRUE
        if v is False:
            return FALSE
        if isinstance(v, int):
            if not -(1 << 29) <= v < (1 << 29):
                raise ValueError("int out of immediate range: %r" % v)
            return (v << 2) & 0xFFFFFFFF
        if isinstance(v, float):
            bits = struct.unpack("<I", struct.pack("<f", v))[0]
            ref = _pack_float_bits(bits)
            return self.node(4, [bits]) if ref is None else ref
        if isinstance(v, str):
            return self.s(v) | (4 if isinstance(v, PStr) else 0)
        if isinstance(v, Vec):
            if v.kind in (5, 7, 9):
                return self.node(v.kind, [struct.unpack("<I", struct.pack("<f", x))[0] for x in v])
            return self.node(v.kind, [x & 0xFFFFFFFF for x in v])
        if isinstance(v, Uid):
            hi, lo = int(v.hex[:16], 16), int(v.hex[16:], 16)
            return self.node(v.kind, [hi & 0xFFFFFFFF, hi >> 32, lo & 0xFFFFFFFF, lo >> 32])
        if isinstance(v, Native):
            return self.node(v.kind, v.words)
        arr, d = (v.arr, v.d) if isinstance(v, Hybrid) else (v, {}) if isinstance(v, list) else ([], v)
        ar = [self.ref(x) for x in arr]
        pairs = []
        for k in sorted(d, key=_ksort):
            pairs.append((self.ref(k), self.ref(d[k])))
        pairs.sort(key=lambda kv: _s32(kv[0]))
        return self.node(0, [len(ar), len(pairs)] + ar + [k for k, _ in pairs] + [v for _, v in pairs])


def compile_tree(tree, version=4):
    c = _Compiler()
    root = c.ref(tree)
    return Bv2(version, root, c.strings, c.nodes)


class GraphObject:
    def __init__(self, bv):
        self.bv = bv

    @classmethod
    def parse(cls, data):
        return cls(Bv2.parse(data))

    def serialize(self):
        return self.bv.serialize()

    def tree(self):
        return decode(self.bv)

    @staticmethod
    def node_table(tree):
        t = tree.get("nodesById", {})
        out = {}
        if isinstance(t, Hybrid):
            out.update({i: n for i, n in enumerate(t.arr) if n is not None})
            out.update(t.d)
        elif isinstance(t, list):
            out.update({i: n for i, n in enumerate(t) if n is not None})
        else:
            out.update(t)
        return out

    def mesh_nodes(self):
        tr = self.tree()
        nodes = self.node_table(tr)
        conns = [c for c in tr.get("connectionsById", [])]
        res = []
        for i, n in sorted(nodes.items()):
            if not (isinstance(n, dict) and n.get("type") == "prefab:MeshNormal"):
                continue
            sh, vs = n.get("ShaderFile"), n.get("VertexShaderFile")
            pins = {}
            for a, ap, b, bp in conns:
                if b == i:
                    src = nodes.get(a)
                    pins[bp] = src.get("value") if isinstance(src, dict) and src.get("type") == "native:Constant" else ("<%s>" % (src or {}).get("type"))
            res.append(dict(id=i, MeshName=n.get("MeshName"), ModelFile=n.get("ModelFile"),
                            shaders=sh if isinstance(sh, list) else [sh], vshaders=vs if isinstance(vs, list) else [vs],
                            material=n.get("Material"), pins=pins))
        return res


def _norm(name):
    if name.startswith("my") and len(name) > 2 and name[2].isupper():
        name = name[2:]
    return name.lower()


class ShaderInfo:
    def __init__(self, path, header, blend, samplers, consts, semantics):
        self.path, self.header, self.blend = path, header, blend
        self.samplers = samplers
        self.consts = consts
        self.semantics = semantics

    @property
    def kind(self):
        h = self.header
        return "decal" if "decal = true" in h else "forward" if "forward = true" in h else "deferred" if "deferred = true" in h else "other"

    def pin_of(self, slot):
        if isinstance(slot, int):
            return slot if slot >= 9000 else self.pin_of_id(slot)
        s = _norm(str(slot))
        s = {"d": "color", "diffuse": "color", "albedo": "color", "n": "normal", "m": "material", "mask": "material"}.get(s, s)
        for name, pid, _ in self.samplers:
            if pid is not None and _norm(name) == s:
                return 9000 + pid
        for name, _, pid, _, stage in self.consts:
            if pid is not None and _norm(name) == s:
                return (10000 if stage == "pixel" else 20000) + pid
        raise KeyError("shader %s has no input %r" % (self.path, slot))

    def pin_of_id(self, pid):
        for _, p, _ in self.samplers:
            if p == pid:
                return 9000 + pid
        for _, _, p, _, stage in self.consts:
            if p == pid:
                return (10000 if stage == "pixel" else 20000) + pid
        raise KeyError(pid)

    def all_pins(self):
        out = [(9000 + p, "texture", d) for _, p, d in self.samplers if p is not None]
        out += [(10000 + p, "float%s" % ("" if len(d) == 1 else len(d)), d[0] if len(d) == 1 else d)
                for _, _, p, d, st in self.consts if p is not None and st == "pixel"]
        return out


_GREY, _FLATN, _ROUGH = ("snowdrop/baked/sd_gn_default_grey_d.dds",
                         "snowdrop/baked/snowdrop/dev/assets/textures/flat/sd_flat_normal_128_n.dds",
                         "snowdrop/baked/sd_gn_default_rough_plastic_m.dds")
BUILTIN = {
    "hunter/shaders/px_basic.mshader": ShaderInfo(
        "hunter/shaders/px_basic.mshader", "<deferred = true, shaderType = \"Object\">", "",
        [("Color", 101, _GREY), ("Normal", 102, _FLATN), ("Material", 103, _ROUGH)],
        [("myTiling", "float2", 110, (1.0, 1.0), "pixel"), ("myOffset", "float2", 111, (0.0, 0.0), "pixel")],
        {"Gfx_UV0", "Gfx_WorldSpaceNormal", "Gfx_TangentToWorld0", "Gfx_AlphaRef"}),
}


def _find_shader_text(path):
    for root in SHADER_ROOTS:
        for p in (path, path.lower()):
            f = os.path.join(root, p) if root else None
            if f and os.path.exists(f):
                return open(f, encoding="utf-8", errors="replace").read().replace("\r", "")
    return None


def shader_info(path):
    if path in BUILTIN:
        return BUILTIN[path]
    t = _find_shader_text(path)
    if t is None:
        raise FileNotFoundError("shader source not found (set XD_SHADER_ROOT): " + path)
    samplers, consts = [], []
    blend = re.search(r"\nblend\s*\{(.*?)\n\}", t, re.S)
    for sm in re.finditer(r"\n(pixel|vertex)\s*\n?\{", t):
        i, depth, j = sm.end(), 1, sm.end()
        while depth and j < len(t):
            depth += (t[j] == "{") - (t[j] == "}")
            j += 1
        body, stage = t[i:j], sm.group(1)
        for m in re.finditer(r"MR_Sampler\w+\s+(\w+)\s*:\s*MR_Texture\d+\s*(\{.*?\})?\s*(<[^;]*?>)?\s*;", body, re.S):
            pm = re.search(r"pinId\s*=\s*(\d+)", m.group(3) or "")
            tm = re.search(r'texture\s*=\s*"([^"]*)"', m.group(2) or "")
            if stage == "pixel":
                samplers.append((m.group(1), int(pm.group(1)) if pm else None, tm.group(1) if tm else None))
        for cs in re.finditer(r"struct\s+CustomData\s*\{(.*?)\};", body, re.S):
            for m in re.finditer(r"(float\d?)\s+(\w+)\s*(<(.*?)>)?\s*;", cs.group(1), re.S):
                a = m.group(4) or ""
                pm = re.search(r"pinId\s*=\s*(\d+)", a)
                dm = re.search(r"default\s*=\s*([^,>]*)", a)
                d = tuple(float(x) for x in dm.group(1).split()) if dm else (0.0,) * (int(m.group(1)[5:] or 1))
                consts.append((m.group(2), m.group(1), int(pm.group(1)) if pm else None, d, stage))
    mains = re.findall(r"\bmain\s*\((.*?)\)\s*\{", t, re.S)
    sem = set(re.findall(r":\s*(Gfx_\w+)", mains[0])) if mains else set()
    info = ShaderInfo(path, t.split("\n", 1)[0], " ".join(blend.group(1).split()) if blend else "", samplers, consts, sem)
    BUILTIN[path] = info
    return info


_FIXED_PINS = [
    (2, "float3", (0, 0, 0)), (3, "float3", (0, 0, 0)), (4, "float3", (1, 1, 1)), (5, "bool", False), (6, "bool", False),
    (1000, "bool", True), (1001, "bool", True), (1002, "bool", False), (1003, "bool", False), (1006, "bool", False),
    (1009, "bool", False), (1011, "float", 1), (1013, "bool", False), (1014, "bool", False), (1015, "bool", False),
    (1016, "bool", False), (1017, "bool", False), (1022, "integer", 0), (1024, "bool", False)]
_DEFAULT_SHADER = {"opaque": "hunter/shaders/px_basic.mshader", "alpha_test": "hunter/shaders/px_basic.mshader",
                   "blend": "hunter/shaders/px_glass_forward.mshader", "decal": "hunter/shaders/dx_colorblend.mshader"}


def _num(x):
    return int(x) if float(x).is_integer() else float(x)


def _enc(vt, v):
    if vt == "texture":
        return PStr(v)
    if vt in ("bool", "string", "integer"):
        return v
    if vt == "float":
        return _num(v[0] if isinstance(v, (tuple, list)) else v)
    n = int(vt[5:])
    v = [_num(x) for x in (v if isinstance(v, (tuple, list)) else [v])]
    if len(v) != n:
        raise ValueError("%s needs %d components" % (vt, n))
    isint = all(isinstance(x, int) for x in v)
    return Vec({2: (10, 9), 3: (8, 7), 4: (6, 5)}[n][0 if isint else 1], v if isint else [float(x) for x in v])


def game_relative(path):
    p = path.replace("\\", "/")
    m = re.search(r"(?:^|/)((?:battlecat|hunter|pegasus|rogue|snowdrop|xd_mount)/.*)$", p, re.I)
    return m.group(1) if m else p.lstrip("/")


def build_tree(mmb_path, bindings, extra_data_file="", savecount=1):
    nodes, conns, nid = {}, [], 30
    for idx, (mesh, b) in enumerate(bindings.items()):
        blend = b.get("blend", "opaque")
        shader = b.get("shader") or _DEFAULT_SHADER[blend]
        info = shader_info(shader)
        nid += 1
        mid = nid
        nodes[mid] = {"MeshName": mesh, "ModelFile": PStr(b.get("model") or mmb_path), "PreciseCameraPosition": 0, "ShaderFile": [PStr(shader)],
                      "StaticMeshAnim": 0, "VertexShaderFile": [PStr(b.get("vertex_shader", ""))], "WeatherMask": 1,
                      "editorData": {"nodeName": mesh, "position": Vec(10, [-300, 300 * idx])}, "type": "prefab:MeshNormal"}
        pins = [(p, vt, v) for p, vt, v in _FIXED_PINS]
        want = {}
        for slot, v in list(b.get("textures", {}).items()) + list(b.get("params", {}).items()):
            want[info.pin_of(slot)] = v
        for p, vt, d in info.all_pins():
            pins.append((p, vt, want.pop(p, d)))
        for p, v in want.items():
            pins.append((p, "texture" if isinstance(v, str) else "float", v))
        for p, vt, v in pins:
            nid += 1
            nodes[nid] = {"editorData": {"hidden": True}, "type": "native:Constant", "value": _enc(vt, v), "valueType": vt}
            conns.append((p, mid, nid))
    inputs = {"editorData": {"position": Vec(10, [0, 0])}, "lastId": 100, "pins": [], "type": "prefab:GraphObjectInputs"}
    conns.sort()
    return {"connectionsById": [Vec(6, [src, 0, dst, p]) for p, dst, src in conns],
            "graphTypeSpecific": {"ExtraDataFile": PStr(extra_data_file), "myType": "prop"},
            "lastNodeId": nid, "layers": [], "locComp": [],
            "nodesById": Hybrid([None, inputs], dict(sorted(nodes.items()))), "savecount": savecount}


def write_graphobject(path, mmb_path, bindings, game_path=None, juice=True, savecount=1):
    gp = game_path or game_relative(path)
    tree = build_tree(mmb_path, bindings, os.path.splitext(gp)[0] + ".juice", savecount)
    data = compile_tree(tree).serialize()
    with open(path, "wb") as f:
        f.write(data)
    if juice:
        with open(os.path.splitext(path)[0] + ".juice", "wb") as f:
            f.write(JUICE)
    return data


def _info(path):
    go = GraphObject.parse(open(path, "rb").read())
    tr = go.tree()
    print(path, "strings", len(go.bv.strings), "nodes", len(go.bv.nodes), "gts", tr.get("graphTypeSpecific"))
    for m in go.mesh_nodes():
        print(" ", m["id"], m["MeshName"], m["ModelFile"], m["shaders"], m["material"])
        for p, v in sorted(m["pins"].items()):
            if p >= 9000:
                print("     ", p, v)


def _roundtrip(files):
    exact = recomp = 0
    for f in files:
        raw = open(f, "rb").read()
        go = GraphObject.parse(raw)
        tr = go.tree()
        again = compile_tree(tr)
        ok = go.serialize() == raw and decode(again) == tr
        exact += ok
        recomp += again.serialize() == raw
        if len(files) <= 40 or not ok:
            print("OK " if ok else "BAD", os.path.basename(f))
    print("files %d  byte-identical %d  recompiled-identical %d" % (len(files), exact, recomp))
    return len(files) - exact


def _writer_test(tmp):
    out = os.path.join(tmp, "battlecat", "graph objects", "prop", "xd_selftest_a.mgraphobject")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    mmb = "battlecat/baked/art/props/xd_selftest/xd_selftest_a.mmb"
    tex = "battlecat/baked/art/props/xd_selftest/T_%s.dds"
    data = write_graphobject(out, mmb, {
        "XD_Wall": {"textures": {"d": tex % "Wall_D", "n": tex % "Wall_N", "m": tex % "Wall_M"}},
        "XD_Glass": {"blend": "blend", "textures": {"Color": tex % "Glass_D"}}})
    go = GraphObject.parse(data)
    assert go.serialize() == data and os.path.exists(out[:-len(".mgraphobject")] + ".juice")
    for k, b in go.bv.nodes:
        if k == 0 and b[1]:
            keys = [_s32(x) for x in b[2 + b[0]:2 + b[0] + b[1]]]
            assert keys == sorted(keys), "key refs not ascending"
    m = {x["MeshName"]: x for x in go.mesh_nodes()}
    assert m["XD_Wall"]["pins"][9101] == tex % "Wall_D" and m["XD_Wall"]["pins"][9103] == tex % "Wall_M"
    assert m["XD_Glass"]["shaders"] == ["hunter/shaders/px_glass_forward.mshader"] and m["XD_Glass"]["pins"][9101] == tex % "Glass_D"
    assert all(x["ModelFile"] == mmb for x in m.values())
    print("writer OK:", len(data), "bytes,", len(m), "mesh nodes,", len(go.bv.nodes), "BV2 nodes")


def _selftest(root):
    import random
    import tempfile
    files = []
    for top, _, fs in os.walk(root):
        files += [os.path.join(top, f) for f in fs if f.endswith(".mgraphobject")]
    random.Random(1).shuffle(files)
    bad = _roundtrip(files[:int(os.environ.get("N", 40))])
    with tempfile.TemporaryDirectory() as tmp:
        _writer_test(tmp)
    return bad


if __name__ == "__main__":
    a = sys.argv[1:]
    if a[:1] == ["selftest"]:
        sys.exit(_selftest(a[1] if len(a) > 1 else SHADER_ROOTS[1] + "/battlecat"))
    elif a[:1] == ["info"]:
        _info(a[1])
    elif a[:1] == ["roundtrip"]:
        sys.exit(_roundtrip(a[1:]))
    elif a[:1] == ["shader"]:
        s = shader_info(a[1])
        print(s.kind, "|", s.blend, "|", sorted(s.semantics))
        for p in s.all_pins():
            print(" ", p)
    else:
        print(__doc__)
