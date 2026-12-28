#!/usr/bin/env python3
import re
import struct
import sys

RE_LINE = re.compile(r'^\s*(?:%(\d+) = )?(.*?)\s*(?:;\s*(.*))?$')
HEXF = re.compile(r'^0x[0-9A-Fa-f]{16}$')


def fnum(tok):
    if HEXF.match(tok):
        v = struct.unpack('<d', struct.pack('<Q', int(tok, 16)))[0]
        return '%.9g' % v
    return tok


def parse_bindings(txt):
    names = {}
    i = txt.find('; Resource Bindings:')
    j = txt.find('; ViewId state:', i)
    cls = {'T': 0, 'U': 1, 'CB': 2, 'S': 3}
    for ln in txt[i:j].splitlines():
        m = re.match(r';\s*(\S+)\s+(sampler|texture|cbuffer|UAV)\s+\S+\s+\S+\s+([A-Z]+)(\d+)\s', ln)
        if m:
            names[(cls.get(m.group(3), 9), int(m.group(4)))] = m.group(1)
    return names


def parse_members(txt):
    i = txt.find('Resource bind info for g_MaterialInstanceData')
    if i < 0:
        return {}
    j = txt.find('; Resource Bindings:', i)
    out = {}
    for ln in txt[i:j].splitlines():
        m = re.match(r';\s*(\w+(?:<[^>]*>)?) (\w+)(\[\d+\])?;\s*; Offset:\s*(\d+)', ln)
        if m:
            out.setdefault(int(m.group(4)), m.group(2))
    return out


class Ins:
    __slots__ = ('id', 'text', 'cmt', 'op', 'args', 'block', 'uses')

    def __init__(self, id, text, cmt, block):
        self.id, self.text, self.cmt, self.block = id, text, cmt, block
        self.uses = 0


def split_args(s):
    out, depth, cur = [], 0, ''
    for ch in s:
        if ch in '([{<':
            depth += 1
        elif ch in ')]}>':
            depth -= 1
        if ch == ',' and depth == 0:
            out.append(cur.strip())
            cur = ''
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


class PP:
    PURE = ('fadd', 'fsub', 'fmul', 'fdiv', 'frem', 'add', 'sub', 'mul', 'and', 'or', 'xor', 'shl', 'lshr', 'ashr', 'uitofp', 'sitofp',
            'fptoui', 'fptosi', 'bitcast', 'select', 'fcmp', 'icmp', 'extractvalue', 'udiv', 'sdiv', 'urem', 'zext', 'sext', 'trunc')

    def __init__(self, txt, inline=True):
        self.txt = txt
        self.bind = parse_bindings(txt)
        self.members = parse_members(txt)
        self.ins = {}
        self.order = []
        self.inline = inline
        self.handle = {}
        self._parse()

    def _parse(self):
        i = self.txt.find('define void @')
        body = self.txt[i:].splitlines()[1:]
        block = 'entry'
        for ln in body:
            if ln.startswith('}'):
                break
            if ln.startswith('; <label>:') or re.match(r'^; <label>:(\d+)', ln):
                pass
            m = re.match(r'^; <label>:(\d+)', ln)
            if m:
                block = m.group(1)
                self.order.append(('label', block, ln.split(';', 2)[2].strip() if ln.count(';') > 1 else ''))
                continue
            if not ln.strip() or ln.strip().startswith('!'):
                continue
            m = RE_LINE.match(ln)
            if not m:
                continue
            vid = int(m.group(1)) if m.group(1) else None
            ins = Ins(vid, m.group(2), m.group(3) or '', block)
            if vid is not None:
                self.ins[vid] = ins
            self.order.append(('ins', ins))
        for kind, *rest in self.order:
            if kind != 'ins':
                continue
            ins = rest[0]
            for r in re.findall(r'%(\d+)', ins.text):
                v = int(r)
                if v in self.ins and v != ins.id:
                    self.ins[v].uses += 1

    def ref(self, tok, depth=0):
        tok = tok.strip()
        m = re.search(r'%(\d+)$', tok)
        if m:
            return self.val(int(m.group(1)), depth)
        m = re.search(r'(-?\d[\w.+\-]*|0x[0-9A-Fa-f]+|undef|true|false)$', tok)
        return fnum(m.group(1)) if m else tok

    def ptr(self, tok):
        m = re.search(r'%(\d+)$', tok.strip())
        if not m:
            return tok
        ins = self.ins.get(int(m.group(1)))
        if ins is None:
            return tok
        t = ins.text
        g = re.match(r'getelementptr (?:inbounds )?\[(\d+) x \w+\](?:, | addrspace\(3\)\*, )?[^%]*%(\d+)((?:, i32 [^\s,]+)+)', t)
        if g:
            idx = [x.strip().split()[-1] for x in g.group(3).split(',') if x.strip()]
            last = idx[-1]
            li = self.ref('i32 ' + last, 1) if last.startswith('%') else last
            return 'a%s[%s]' % (g.group(2), li)
        g = re.match(r'getelementptr (?:inbounds )?\[\d+ x \w+\], \[\d+ x \w+\] addrspace\(3\)\* @"?(.*?)"?, i32 0, i32 (\S+)$', t)
        if g:
            nm = re.search(r'\?(\w+?)@@', g.group(1))
            li = self.ref('i32 ' + g.group(2), 1) if g.group(2).startswith('%') else g.group(2)
            return 'lds_%s[%s]' % (nm.group(1) if nm else 'g', li)
        return 'ptr%s' % m.group(1)

    def handle_member(self, vid):
        ins = self.ins.get(vid)
        if not ins or 'createHandle' not in ins.text:
            return -1
        a = split_args(ins.text[ins.text.index('(') + 1:ins.text.rindex(')')])
        m = re.search(r'%(\d+)$', a[3].strip())
        if not m:
            return -1
        add = self.ins.get(int(m.group(1)))
        m = re.match(r'add i32 %(\d+), 256', add.text) if add else None
        if not m:
            return -1
        ev = self.ins.get(int(m.group(1)))
        m = re.match(r'extractvalue \S+ %(\d+), (\d+)', ev.text) if ev else None
        if not m:
            return -1
        bl = self.ins.get(int(m.group(1)))
        if not bl or 'bufferLoad' not in bl.text:
            return -1
        b = split_args(bl.text[bl.text.index('(') + 1:bl.text.rindex(')')])
        return int(b[3].split()[-1]) + 4 * int(m.group(2))

    def hname(self, vid):
        ins = self.ins.get(vid)
        if not ins or 'createHandle' not in ins.text:
            return '?h%d' % vid
        a = split_args(ins.text[ins.text.index('(') + 1:ins.text.rindex(')')])
        cls = int(a[1].split()[-1])
        rng = int(a[2].split()[-1])
        idx = a[3].split()[-1]
        if idx.startswith('%'):
            return 'bindless%s(%s)' % ('TEX' if cls == 0 else 'SMP', self.ref(a[3], 1))
        return self.bind.get((cls, rng), 'res%d_%d' % (cls, rng))

    def val(self, vid, depth=0):
        ins = self.ins.get(vid)
        if ins is None:
            return '%%%d' % vid
        if self.inline and ins.uses == 1 and self.is_pure(ins) and depth < 12:
            return '(' + self.expr(ins, depth + 1) + ')'
        return 'v%d' % vid

    def is_pure(self, ins):
        t = ins.text
        w = t.split()[0]
        if w in self.PURE:
            return True
        if w == 'call':
            m = re.search(r'@dx\.op\.(\w+)', t)
            if m and m.group(1).split('.')[0] in ('unary', 'binary', 'tertiary', 'dot3', 'dot2', 'dot4', 'cbufferLoadLegacy'):
                return True
        return False

    def expr(self, ins, depth=0):
        t = ins.text
        w = t.split()[0]
        R = lambda tok: self.ref(tok, depth)
        if w in ('fadd', 'fsub', 'fmul', 'fdiv', 'add', 'sub', 'mul', 'and', 'or', 'xor', 'shl', 'lshr', 'ashr', 'udiv', 'urem', 'frem', 'sdiv'):
            m = re.match(r'(\w+)(?: [a-z]+)* (?:float|i32|i1|i64|half|double) (\S+), (\S+)', t)
            a, b = R(m.group(2)), R(m.group(3))
            if w == 'fsub' and m.group(2) in ('-0.000000e+00', '-0.0'):
                return '-%s' % b
            op = {'fadd': '+', 'add': '+', 'fsub': '-', 'sub': '-', 'fmul': '*', 'mul': '*', 'fdiv': '/', 'udiv': '/', 'sdiv': '/', 'and': '&', 'or': '|', 'xor': '^',
                  'shl': '<<', 'lshr': '>>', 'ashr': '>>s', 'urem': '%', 'frem': '%'}[w]
            return '%s %s %s' % (a, op, b)
        if w in ('fcmp', 'icmp'):
            m = re.match(r'\w+ (?:fast )?(\w+) \S+ (\S+), (\S+)', t)
            return '%s %s %s' % (R(m.group(2)), m.group(1), R(m.group(3)))
        if w == 'select':
            m = re.match(r'select i1 (\S+), \S+ (\S+), \S+ (\S+)', t)
            return '%s ? %s : %s' % (R(m.group(1)), R(m.group(2)), R(m.group(3)))
        if w in ('uitofp', 'sitofp', 'fptoui', 'fptosi', 'bitcast', 'zext', 'sext', 'trunc'):
            m = re.match(r'\w+ \S+ (\S+) to (\S+)', t)
            return '%s(%s)' % (w, R(m.group(1)))
        if w == 'extractvalue':
            m = re.match(r'extractvalue \S+ %(\d+), (\d+)', t)
            src = self.ins.get(int(m.group(1)))
            c = 'xyzw'[int(m.group(2))] if int(m.group(2)) < 4 else str(m.group(2))
            if src is not None and 'dx.op.' in src.text:
                base = self.call_expr(src, int(m.group(2)), depth)
                if base is not None:
                    return base
            return '%s.%s' % (self.val(int(m.group(1)), depth), c)
        if w == 'call':
            return self.call_expr(ins, None, depth)
        if w == 'load':
            m = re.match(r'load \S+, [^%]*(%\d+)', t)
            return self.ptr(m.group(1)) if m else t
        return t

    def call_expr(self, ins, comp, depth):
        t = ins.text
        m = re.search(r'@dx\.op\.(\w+)(?:\.\w+)?\((.*)\)\s*$', t)
        if not m:
            return t
        opn, argstr = m.group(1), m.group(2)
        a = split_args(argstr)
        R = lambda tok: self.ref(tok, depth)
        cm = re.match(r'(\w+)\(', ins.cmt)
        nm = cm.group(1) if cm else opn
        if opn == 'loadInput':
            sig = a[1].split()[-1]
            row = a[2].split()[-1]
            col = 'xyzw'[int(a[3].split()[-1])]
            return 'in%s%s.%s' % (sig, '' if row == '0' else '[%s]' % row, col)
        if opn == 'cbufferLoadLegacy':
            reg = a[2].split()[-1]
            hn = self.hname(int(re.search(r'%(\d+)', a[1]).group(1)))
            c = 'xyzw'[comp] if comp is not None else '*'
            return '%s.reg%s.%s' % (hn, reg, c)
        if opn in ('bufferLoad', 'rawBufferLoad'):
            hn = self.hname(int(re.search(r'%(\d+)', a[1]).group(1)))
            idx = R(a[2])
            off = a[3].split()[-1]
            if off.lstrip('-').isdigit() and comp is not None:
                o = int(off) + 4 * comp
                mem = self.members.get(o) if 'MaterialInstanceData' in hn or hn.startswith('g_Material') else None
                return '%s[%s]@%d%s' % (hn, idx, o, '(%s)' % mem if mem else '')
            return '%s[%s]@%s' % (hn, idx, R(a[3]))
        if opn in ('sample', 'sampleLevel', 'sampleBias', 'sampleGrad', 'sampleCmp'):
            tex = self.hname(int(re.search(r'%(\d+)', a[1]).group(1)))
            smp = self.hname(int(re.search(r'%(\d+)', a[2]).group(1)))
            coords = [R(x) for x in a[3:7] if 'undef' not in x]
            extra = [R(x) for x in a[10:] if 'undef' not in x] if opn != 'sample' else []
            c = 'xyzw'[comp] if comp is not None else '*'
            return '%s.%s(%s; %s%s).%s' % (tex, opn, smp, ', '.join(coords), ('; ' + ', '.join(extra)) if extra else '', c)
        if opn == 'textureLoad':
            tex = self.hname(int(re.search(r'%(\d+)', a[1]).group(1)))
            c = 'xyzw'[comp] if comp is not None else '*'
            return '%s.load(mip=%s; %s).%s' % (tex, R(a[2]), ', '.join(R(x) for x in a[3:6] if 'undef' not in x), c)
        if opn in ('groupId', 'threadId', 'threadIdInGroup', 'flattenedThreadIdInGroup'):
            return '%s%s' % (opn, '.' + 'xyz'[int(a[1].split()[-1])] if len(a) > 1 else '')
        if opn in ('unary', 'binary', 'tertiary', 'dot3', 'dot2', 'dot4'):
            return '%s(%s)' % (nm, ', '.join(R(x) for x in a[1:]))
        return '%s(%s)' % (nm, ', '.join(R(x) for x in a[1:]))

    def emit(self):
        out = []
        for item in self.order:
            if item[0] == 'label':
                out.append('\nL%s:' % item[1])
                continue
            ins = item[1]
            t = ins.text
            w = t.split()[0]
            if ins.id is not None:
                if w in ('alloca', 'getelementptr') or (self.inline and ins.uses == 1 and self.is_pure(ins)):
                    continue
                if w == 'extractvalue':
                    pass
                if w == 'phi':
                    inc = re.findall(r'\[ (\S+), %(\d+) \]', t)
                    out.append('  v%d = phi(%s)' % (ins.id, ', '.join('%s from L%s' % (self.ref(a, 1), b) for a, b in inc)))
                    continue
                if w == 'call' and re.search(r'@dx\.op\.(createHandle|cbufferLoadLegacy|bufferLoad|sample\w*|textureLoad)', t) and 'extractvalue' not in t:
                    if 'createHandle' in t:
                        continue
                    continue
                out.append('  v%d = %s' % (ins.id, self.expr(ins)))
            else:
                if w == 'br':
                    m = re.match(r'br i1 (\S+), label %(\d+), label %(\d+)', t)
                    if m:
                        out.append('  if (%s) goto L%s else goto L%s' % (self.ref(m.group(1)), m.group(2), m.group(3)))
                    else:
                        m = re.match(r'br label %(\d+)', t)
                        out.append('  goto L%s' % m.group(1) if m else '  ' + t)
                elif w == 'store':
                    m = re.match(r'store (?:\S+) (\S+), [^%]*(%\d+)', t)
                    out.append('  %s = %s' % (self.ptr(m.group(2)), self.ref(m.group(1))) if m else '  ' + t)
                elif w == 'call':
                    m = re.search(r'@dx\.op\.(\w+)', t)
                    if m and m.group(1).startswith('storeOutput'):
                        a = split_args(t[t.index('(') + 1:t.rindex(')')])
                        out.append('  out%s[%s].%s = %s' % (a[1].split()[-1], a[2].split()[-1], 'xyzw'[int(a[3].split()[-1])], self.ref(a[4])))
                    elif m and m.group(1).startswith('bufferStore') or (m and m.group(1).startswith('textureStore')):
                        a = split_args(t[t.index('(') + 1:t.rindex(')')])
                        out.append('  %s %s' % (m.group(1), ', '.join(self.ref(x) for x in a[1:])))
                    elif m and m.group(1) == 'discard':
                        a = split_args(t[t.index('(') + 1:t.rindex(')')])
                        out.append('  discard if %s' % self.ref(a[1]))
                    else:
                        out.append('  ' + t[:180])
                elif w == 'ret':
                    out.append('  ret')
                else:
                    out.append('  ' + t[:180])
        return '\n'.join(out)


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument('txt')
    ap.add_argument('--out')
    ap.add_argument('--no-inline', action='store_true')
    a = ap.parse_args()
    txt = open(a.txt, encoding='latin1').read()
    pp = PP(txt, inline=not a.no_inline)
    s = pp.emit()
    if a.out:
        open(a.out, 'w').write(s)
        print('wrote', a.out, len(s.splitlines()), 'lines')
    else:
        print(s)


if __name__ == '__main__':
    main()


import math


class Evalr:
    def __init__(self, pp, leaf):
        self.pp, self.leaf, self.memo = pp, leaf, {}

    def tok(self, t):
        t = t.strip()
        m = re.search(r'%(\d+)$', t)
        if m:
            return self.val(int(m.group(1)))
        m = re.search(r'(-?\d[\w.+\-]*|0x[0-9A-Fa-f]{16})$', t)
        s = m.group(1) if m else t
        if s.startswith('0x'):
            return struct.unpack('<d', struct.pack('<Q', int(s, 16)))[0]
        return float(s)

    def val(self, vid):
        if vid in self.memo:
            return self.memo[vid]
        ins = self.pp.ins[vid]
        r = self.run(ins)
        self.memo[vid] = r
        return r

    def run(self, ins):
        t = ins.text
        w = t.split()[0]
        T = self.tok
        if w in ('fadd', 'fsub', 'fmul', 'fdiv', 'add', 'sub', 'mul'):
            m = re.match(r'(\w+)(?: [a-z]+)* (?:float|i32|i1|half|double) (\S+), (\S+)', t)
            a, b = T(m.group(2)), T(m.group(3))
            return {'fadd': a + b, 'add': a + b, 'fsub': a - b, 'sub': a - b, 'fmul': a * b, 'mul': a * b,
                    'fdiv': (a / b if b else math.inf)}[w] if w != 'fdiv' else (a / b if b else math.inf)
        if w == 'fcmp':
            m = re.match(r'fcmp (?:fast )?(\w+) \S+ (\S+), (\S+)', t)
            a, b = T(m.group(2)), T(m.group(3))
            return {'olt': a < b, 'ole': a <= b, 'ogt': a > b, 'oge': a >= b, 'oeq': a == b, 'one': a != b, 'ult': a < b, 'ule': a <= b,
                    'ugt': a > b, 'uge': a >= b, 'ueq': a == b, 'une': a != b}[m.group(1)]
        if w == 'icmp':
            m = re.match(r'icmp (\w+) \S+ (\S+), (\S+)', t)
            a, b = int(T(m.group(2))), int(T(m.group(3)))
            return {'eq': a == b, 'ne': a != b}[m.group(1)]
        if w == 'select':
            m = re.match(r'select i1 (\S+), \S+ (\S+), \S+ (\S+)', t)
            return T(m.group(2)) if T(m.group(1)) else T(m.group(3))
        if w in ('uitofp', 'sitofp', 'fptoui', 'fptosi', 'bitcast', 'zext'):
            m = re.match(r'\w+ \S+ (\S+) to', t)
            return T(m.group(1))
        if w == 'extractvalue':
            m = re.match(r'extractvalue \S+ %(\d+), (\d+)', t)
            src = self.pp.ins[int(m.group(1))]
            return self.call(src, int(m.group(2)))
        if w == 'call':
            return self.call(ins, None)
        raise NotImplementedError(t[:100])

    def call(self, ins, comp):
        t = ins.text
        m = re.search(r'@dx\.op\.(\w+)(?:\.\w+)?\((.*)\)\s*$', t)
        opn, a = m.group(1), split_args(m.group(2))
        cm = re.match(r'(\w+)\(', ins.cmt)
        nm = cm.group(1) if cm else opn
        T = self.tok
        if opn == 'loadInput':
            return self.leaf('in', (int(a[1].split()[-1]), int(a[3].split()[-1])))
        if opn == 'bufferLoad':
            off = int(a[3].split()[-1]) + 4 * (comp or 0)
            return self.leaf('buf', (off,))
        if opn in ('sample', 'sampleLevel', 'sampleBias'):
            coords = tuple(T(x) for x in a[3:5])
            return self.leaf('sample', (self.pp.handle_member(int(re.search(r'%(\d+)', a[1]).group(1))), coords, comp))
        if opn in ('unary', 'binary', 'tertiary', 'dot3', 'dot2'):
            v = [T(x) for x in a[1:]]
            f = {'Saturate': lambda x: min(1.0, max(0.0, x)), 'Exp': lambda x: 2.0 ** x, 'Log': lambda x: math.log2(x) if x > 0 else -math.inf,
                 'Sqrt': math.sqrt, 'Rsqrt': lambda x: 1 / math.sqrt(x), 'Sin': math.sin, 'Cos': math.cos, 'FAbs': abs, 'Frc': lambda x: x - math.floor(x),
                 'FMax': max, 'FMin': min, 'FMad': lambda x, y, z: x * y + z, 'Dot3': lambda *q: sum(q[i] * q[i + 3] for i in range(3)),
                 'Dot2': lambda *q: q[0] * q[2] + q[1] * q[3]}[nm]
            return f(*v)
        raise NotImplementedError(t[:100])
