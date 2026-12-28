import re, functools

SIZES = {"float": 4, "uint": 4, "int": 4, "bool": 4, "float2": 8, "uint2": 8, "float3": 12, "uint3": 12,
         "float4": 16, "uint4": 16, "int2": 8, "int3": 12, "int4": 16}

RE_ASSIGN = re.compile(r"^\s*%(\d+) = (.*)$")
RE_REF = re.compile(r"%(\d+)")


class Inst:
    __slots__ = ("id", "text", "op", "refs", "block")

    def __init__(self, id, text, block):
        self.id, self.text, self.block = id, text, block
        self.refs = [int(x) for x in RE_REF.findall(text)]
        self.op = None


def parse_layout(txt):
    i = txt.find("Resource bind info for g_MaterialInstanceData")
    if i < 0:
        return None, None
    j = txt.find("; Resource Bindings:", i)
    members, stack, size = [], [], None
    for ln in txt[i:j].splitlines():
        ln = ln.lstrip(";").rstrip()
        m = re.match(r"\s*struct (\S+)\s*$", ln)
        if m:
            stack.append(m.group(1))
            continue
        m = re.match(r"\s*\} (\S+);\s*; Offset:\s*(\d+)(?: Size:\s*(\d+))?", ln)
        if m:
            if stack:
                stack.pop()
            if m.group(1) == "$Element":
                if m.group(3):
                    size = int(m.group(3))
                break
            continue
        m = re.match(r"\s*(\w+(?:<[^>]*>)?) (\w+)(\[\d+\])?;\s*; Offset:\s*(\d+)", ln)
        if m:
            members.append((m.group(2), m.group(1), int(m.group(4))))
    return members, size


def parse_globals(txt):
    i = txt.find("; cbuffer $Globals")
    if i < 0:
        return []
    j = txt.find("} $Globals;", i)
    out = []
    for ln in txt[i:j].splitlines():
        m = re.match(r";\s*(\w+(?:<[^>]*>)?) (\w+)(\[\d+\])?;\s*; Offset:\s*(\d+)", ln)
        if m:
            out.append((m.group(2), m.group(1), int(m.group(4))))
    return out


def parse_bindings(txt):
    i = txt.find("; Resource Bindings:")
    j = txt.find("; ViewId state:", i)
    out = {}
    for ln in txt[i:j].splitlines():
        m = re.match(r";\s*(\S+)\s+(sampler|texture|cbuffer|UAV)\s+\S+\s+\S+\s+([TSCU][BAV]?)(\d+)\s", ln)
        if m:
            cls = {"T": 0, "S": 3, "CB": 2, "U": 1}.get(m.group(3), 9)
            out[(cls, int(m.group(4)))] = m.group(1)
    return out


def parse_sigs(txt):
    def block(title):
        i = txt.find("; %s signature:" % title)
        out = []
        while i >= 0:
            j = txt.find(";\n;\n", i + 5)
            out.append(txt[i:j])
            i = txt.find("; %s signature:" % title, j)
        return out
    ib, ob = block("Input"), block("Output")
    def rows(blk, ncols):
        r = []
        for ln in blk.splitlines():
            m = re.match(r";\s*(\w+)\s+(\d+)\s+(\w+)\s+(\d+)\s+(\w+)\s+(\w+)\s*(\w*)", ln)
            if m and m.group(1) != "Name":
                r.append(m.groups())
        return r
    ins = rows(ib[0], 7) if ib else []
    psv = []
    if len(ib) > 1:
        for ln in ib[1].splitlines():
            m = re.match(r";\s*(\w+)\s+(\d+)\s+(\w+)", ln)
            if m and m.group(1) != "Name" and not set(m.group(1)) <= set("-"):
                psv.append((m.group(1), int(m.group(2))))
    info = {(r[0], int(r[1])): (r[2], r[6]) for r in ins}
    sig_in = {}
    for sid, (nm, ix) in enumerate(psv):
        mask, used = info.get((nm, ix), ("", ""))
        sig_in[sid] = (nm, ix, mask, used)
    outs = [(r[0], int(r[1]), r[2], r[6]) for r in rows(ob[0], 7)] if ob else []
    return sig_in, outs


class Shader:
    def __init__(self, txt):
        self.members, self.elem_size = parse_layout(txt)
        self.members = self.members or []
        self.sig_in, self.sig_out = parse_sigs(txt)
        self.res = parse_bindings(txt)
        self.globals = parse_globals(txt)
        self.mid_id = next((k[1] for k, v in self.res.items() if v == "g_MaterialInstanceData"), None)
        self.tex_id = next((k[1] for k, v in self.res.items() if v == "code_2DTextures"), None)
        self.values = {}
        self.stores = []
        self.discards = []
        self.block_cond = {}
        self.phis = {}
        self._parse_body(txt)
        self._deps = {}
        self.mid_handle = set()
        self._mid_find()

    def _parse_body(self, txt):
        i = txt.find("define void @ps_main")
        body = txt[i:txt.find("\n}\n", i)]
        block = 0
        for ln in body.splitlines()[1:]:
            m = re.match(r"; <label>:(\d+)", ln)
            if m:
                block = int(m.group(1))
                continue
            m = RE_ASSIGN.match(ln)
            if m:
                inst = Inst(int(m.group(1)), m.group(2).split(";")[0], block)
                self.values[inst.id] = inst
                continue
            s = ln.strip()
            if s.startswith("call void @dx.op.storeOutput"):
                mm = re.match(r"call void @dx\.op\.storeOutput\.\w+\(i32 5, i32 (\d+), i32 \d+, i8 (\d+), (?:float|i32) ([^)]+)\)", s)
                if mm:
                    v = mm.group(3).strip()
                    self.stores.append((int(mm.group(1)), int(mm.group(2)), int(v[1:]) if v.startswith("%") else float_of(v)))
            elif s.startswith("call void @dx.op.discard"):
                mm = re.match(r"call void @dx\.op\.discard\(i32 82, i1 ([^)]+)\)", s)
                v = mm.group(1).strip() if mm else "true"
                self.discards.append((int(v[1:]) if v.startswith("%") else v, block))
            elif s.startswith("br i1"):
                mm = re.match(r"br i1 %(\d+), label %(\d+), label %(\d+)", s)
                if mm:
                    c = int(mm.group(1))
                    self.block_cond.setdefault(int(mm.group(2)), []).append((c, True))
                    self.block_cond.setdefault(int(mm.group(3)), []).append((c, False))

    def _mid_find(self):
        for v in self.values.values():
            if re.search(r"createHandle\(i32 57, i8 0, i32 %d, i32 \d+, i1" % (self.mid_id if self.mid_id is not None else -1), v.text):
                self.mid_handle.add(v.id)

    def target_stores(self):
        import collections as _c
        out = _c.defaultdict(dict)
        for row, col, ref in self.stores:
            if row < len(self.sig_out) and self.sig_out[row][0] == "SV_Target":
                out[self.sig_out[row][1]][col] = ref
            elif not self.sig_out:
                out[row][col] = ref
        return out

    def member_at(self, off):
        best = None
        for name, ty, o in self.members:
            sz = SIZES.get(ty, 4)
            if o <= off < o + sz:
                best = (name, (off - o) // 4)
        return best

    def deps(self, ref):
        if isinstance(ref, float) or ref is None:
            return frozenset()
        if ref in self._deps:
            return self._deps[ref]
        self._deps[ref] = frozenset()
        v = self.values.get(ref)
        if v is None:
            return frozenset()
        r = self._deps_inst(v)
        self._deps[ref] = r
        return r

    def _union(self, v, skip=()):
        out = set()
        for k, r in enumerate(v.refs):
            if k in skip:
                continue
            out |= self.deps(r)
        return frozenset(out)

    def _deps_inst(self, v):
        t = v.text
        if t.startswith("extractvalue"):
            m = re.match(r"extractvalue %dx\.types\.(?:ResRet|CBufRet)\.\w+ %(\d+), (\d+)", t)
            if m:
                src = self.values.get(int(m.group(1)))
                comp = int(m.group(2))
                if src is not None:
                    return self._resret(src, comp)
            return self._union(v)
        if "@dx.op.loadInput" in t:
            m = re.search(r"loadInput\.\w+\(i32 4, i32 (\d+), i32 \d+, i8 (\d+)", t)
            if m:
                nm, ix, mask, used = self.sig_in.get(int(m.group(1)), ("?", 0, "", ""))
                return frozenset([("in", "%s%d" % (nm, ix), int(m.group(2)))])
        if "@dx.op.createHandle" in t:
            return frozenset([("handle", self._handle_member(v))])
        if "@dx.op.sample" in t or "@dx.op.textureLoad" in t or "@dx.op.textureGather" in t:
            return self._resret(v, None)
        if "@dx.op.bufferLoad" in t or "@dx.op.cbufferLoadLegacy" in t:
            return self._resret(v, None)
        return self._union(v)

    def _handle_member(self, v):
        m = re.search(r"createHandle\(i32 57, i8 (\d), i32 (\d+), i32 (%?\d+), i1", v.text)
        if not m:
            return ("?",)
        cls, rng, idx = int(m.group(1)), int(m.group(2)), m.group(3)
        rname = self.res.get((cls, rng), "?")
        if cls == 0 and rng != self.tex_id and rng != self.mid_id and not idx.startswith("%"):
            return ("tex", rname)
        if cls == 0 and rng != self.tex_id and rng != self.mid_id:
            return ("tex", rname + "[]")
        if idx.startswith("%"):
            src = self.values.get(int(idx[1:]))
            if src is not None and src.text.startswith("add i32 %"):
                a = src.refs[0]
                member = self._mid_word_member(a)
                if member:
                    return ("tex" if cls == 0 else "smp", member)
            return ("dyn", cls, rng)
        return ("static", cls, rng, idx)

    def _mid_word_member(self, ref):
        v = self.values.get(ref)
        if v is None or not v.text.startswith("extractvalue"):
            return None
        m = re.match(r"extractvalue %dx\.types\.ResRet\.i32 %(\d+), 0", v.text)
        if not m:
            return None
        ld = self.values.get(int(m.group(1)))
        if ld is None:
            return None
        mm = re.search(r"bufferLoad\.i32\(i32 68, %dx\.types\.Handle %(\d+), i32 %\d+, i32 (\d+)\)", ld.text)
        if not mm or int(mm.group(1)) not in self.mid_handle:
            return None
        r = self.member_at(int(mm.group(2)))
        return r[0] if r else "?off%s" % mm.group(2)

    def _resret(self, v, comp):
        t = v.text
        if "@dx.op.bufferLoad" in t:
            mm = re.search(r"bufferLoad\.\w+\(i32 68, %dx\.types\.Handle %(\d+), i32 %\d+, i32 (\d+)\)", t)
            if mm and int(mm.group(1)) in self.mid_handle:
                if comp is None:
                    comp = 0
                r = self.member_at(int(mm.group(2)) + 4 * comp)
                if r:
                    return frozenset([("const", r[0], r[1])])
                return frozenset([("const", "?off%d" % (int(mm.group(2)) + 4 * comp), 0)])
            return frozenset([("buf", "other", comp or 0)])
        if "@dx.op.cbufferLoadLegacy" in t:
            mm = re.search(r"cbufferLoadLegacy\.\w+\(i32 59, %dx\.types\.Handle %(\d+), i32 (\d+)\)", t)
            row = int(mm.group(2)) if mm else -1
            hv = self.values.get(int(mm.group(1))) if mm else None
            cbname = "?"
            if hv is not None:
                hm = re.search(r"createHandle\(i32 57, i8 2, i32 (\d+),", hv.text)
                if hm:
                    cbname = self.res.get((2, int(hm.group(1))), "?")
            if cbname == "$Globals" and self.globals and self.mid_id is None:
                off = row * 16 + 4 * (comp or 0)
                best = None
                for name, ty, o in self.globals:
                    if o <= off < o + max(SIZES.get(ty, 4), 4):
                        best = (name, (off - o) // 4)
                if best:
                    return frozenset([("const", best[0], best[1])])
            return frozenset([("gc", row, comp or 0)])
        if "@dx.op.sample" in t or "@dx.op.textureLoad" in t or "@dx.op.textureGather" in t:
            hid = v.refs[0] if v.refs else None
            hv = self.values.get(hid)
            hm = self._handle_member(hv) if hv is not None and "createHandle" in hv.text else ("?",)
            member = hm[1] if hm[0] == "tex" else "?" + str(hm)
            return frozenset([("tex", member, comp if comp is not None else 0)])
        return self._union(v)


def float_of(s):
    s = s.strip()
    if s.startswith("0x"):
        import struct
        return struct.unpack(">d", bytes.fromhex(s[2:].zfill(16)))[0]
    try:
        return float(s)
    except ValueError:
        return None


@functools.lru_cache(maxsize=None)
def load(path):
    return Shader(open(path, errors="replace").read())
