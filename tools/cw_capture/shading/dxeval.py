import math, re, struct
import dxlib

OPS_UNARY = {6: abs, 7: lambda x: min(1.0, max(0.0, x)) if x == x else 0.0, 12: math.cos, 13: math.sin,
             21: lambda x: 2.0 ** x, 22: lambda x: x - math.floor(x), 23: lambda x: math.log2(x) if x > 0 else float("-inf"),
             24: lambda x: math.sqrt(x) if x >= 0 else float("nan"), 25: lambda x: (1.0 / math.sqrt(x)) if x > 0 else float("inf"),
             26: lambda x: float(round(x)), 27: math.floor, 28: math.ceil, 29: math.trunc,
             83: lambda x: 0.0, 84: lambda x: 0.0, 85: lambda x: 0.0, 86: lambda x: 0.0}


class Unsupported(Exception):
    pass


def _split_args(s):
    out, depth, cur = [], 0, ""
    for ch in s:
        if ch == "," and depth == 0:
            out.append(cur.strip()); cur = ""
            continue
        if ch in "({[<": depth += 1
        if ch in ")}]>": depth -= 1
        cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def _val(tok):
    tok = tok.strip().split(" ")[-1]
    if tok.startswith("%"):
        return ("ref", int(tok[1:]))
    if tok in ("undef", "poison"):
        return ("const", 0.0)
    if tok == "true":
        return ("const", 1)
    if tok == "false":
        return ("const", 0)
    if tok.startswith("0x"):
        return ("const", dxlib.float_of(tok))
    try:
        return ("const", int(tok)) if re.fullmatch(r"-?\d+", tok) else ("const", float(tok))
    except ValueError:
        raise Unsupported(tok)


class Evaluator:
    def __init__(self, shader, leaf):
        self.s, self.leaf, self.memo = shader, leaf, {}

    def val(self, tok):
        k, v = _val(tok)
        return self.ev(v) if k == "ref" else v

    def ev(self, ref):
        if ref in self.memo:
            return self.memo[ref]
        v = self.s.values.get(ref)
        if v is None:
            raise Unsupported("missing %%%d" % ref)
        r = self._ev(v)
        self.memo[ref] = r
        return r

    def _ev(self, v):
        t = v.text
        s = self.s
        if t.startswith("extractvalue"):
            m = re.match(r"extractvalue %dx\.types\.\w+\.\w+ %(\d+), (\d+)", t)
            if not m:
                raise Unsupported("extractvalue form")
            src = s.values[int(m.group(1))]
            lf = s._resret(src, int(m.group(2)))
            if len(lf) != 1:
                raise Unsupported("extract leaf")
            kind, name, comp = next(iter(lf))
            return self.leaf(kind, name, comp)
        if "@dx.op.loadInput" in t:
            lf = next(iter(s._deps_inst(v)))
            return self.leaf("in", lf[1], lf[2])
        if t.startswith("phi"):
            m = re.search(r"\[\s*([^,\]]+),", t)
            return self.val(m.group(1))
        if t.startswith("select"):
            a = _split_args(t[len("select"):])
            c = self.val(a[0]); return self.val(a[1]) if c else self.val(a[2])
        mm = re.match(r"(fadd|fsub|fmul|fdiv|frem)\b(?: fast| nnan| ninf| nsz| arcp)* \w+ (.*)$", t)
        if mm:
            a = _split_args(mm.group(2))
            x, y = self.val(a[0]), self.val(a[1])
            op = mm.group(1)
            if op == "fadd": return x + y
            if op == "fsub": return x - y
            if op == "fmul": return x * y
            if op == "fdiv":
                if y == 0:
                    return float("nan") if x == 0 or x != x else math.copysign(float("inf"), x)
                return x / y
            return math.fmod(x, y)
        mm = re.match(r"fcmp(?: fast)? (\w+) \w+ (.*)$", t)
        if mm:
            a = _split_args(mm.group(2)); x, y = self.val(a[0]), self.val(a[1])
            p = mm.group(1)
            return int({"olt": x < y, "ult": not (x >= y), "ogt": x > y, "ugt": not (x <= y), "oge": x >= y, "uge": not (x < y),
                        "ole": x <= y, "ule": not (x > y), "oeq": x == y, "ueq": not (x != y), "one": x != y and x == x and y == y,
                        "une": x != y}[p])
        mm = re.match(r"icmp (\w+) \w+ (.*)$", t)
        if mm:
            a = _split_args(mm.group(2)); x, y = int(self.val(a[0])), int(self.val(a[1]))
            return int({"eq": x == y, "ne": x != y, "ult": x < y, "ule": x <= y, "ugt": x > y, "uge": x >= y,
                        "slt": x < y, "sle": x <= y, "sgt": x > y, "sge": x >= y}[mm.group(1)])
        mm = re.match(r"(add|sub|mul|and|or|xor|shl|lshr|ashr)\b(?: nuw| nsw| exact)* \w+ (.*)$", t)
        if mm:
            a = _split_args(mm.group(2)); x, y = int(self.val(a[0])), int(self.val(a[1]))
            return {"add": x + y, "sub": x - y, "mul": x * y, "and": x & y, "or": x | y, "xor": x ^ y,
                    "shl": x << y, "lshr": x >> y, "ashr": x >> y}[mm.group(1)] & 0xFFFFFFFF
        mm = re.match(r"(fptoui|fptosi|uitofp|sitofp|zext|trunc|bitcast)\b .*?(%\d+|[-\d.e+x]+) to", t)
        if mm:
            x = self.val(mm.group(2))
            if mm.group(1) in ("fptoui", "fptosi"): return int(x) if x == x and abs(x) < 4e9 else 0
            if mm.group(1) in ("uitofp", "sitofp"): return float(x)
            return x
        mm = re.match(r"call \S+ @dx\.op\.(\w+)(?:\.\w+)?\((.*)\)\s*$", t)
        if mm:
            name, args = mm.group(1), _split_args(mm.group(2))
            opc = int(_val(args[0])[1])
            if name == "unary":
                f = OPS_UNARY.get(opc)
                if f is None: raise Unsupported("unary %d" % opc)
                return f(self.val(args[1]))
            if name == "binary" and opc in (35, 36):
                x, y = self.val(args[1]), self.val(args[2])
                if x != x: return y
                if y != y: return x
                return max(x, y) if opc == 35 else min(x, y)
            if name == "tertiary" and opc in (46, 47):
                return self.val(args[1]) * self.val(args[2]) + self.val(args[3])
            if name in ("dot2", "dot3", "dot4"):
                n = int(name[-1]); a = [self.val(x) for x in args[1:]]
                return sum(a[i] * a[n + i] for i in range(n))
        raise Unsupported(t[:60])
