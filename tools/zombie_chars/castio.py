import struct

import numpy as np

_DTYPE = {"b": "<u1", "h": "<u2", "i": "<u4", "l": "<u8", "f": "<f4", "d": "<f8"}


class Node:
    __slots__ = ("id", "hash", "props", "kinds", "kids")

    def __init__(self, ident, h=0):
        self.id, self.hash, self.props, self.kinds, self.kids = ident, h, {}, {}, []

    def find(self, ident):
        return [k for k in self.kids if k.id == ident]

    def first(self, ident):
        for k in self.kids:
            if k.id == ident:
                return k
        return None

    def get(self, name, default=None):
        return self.props.get(name, default)

    def set(self, name, kind, value):
        self.props[name] = value
        self.kinds[name] = kind


def read_cast(path):
    data = open(path, "rb").read()
    magic, _ver, roots, _flags = struct.unpack_from("<4sIII", data, 0)
    if magic != b"cast":
        raise ValueError("not a cast file: %r" % magic)

    def node(pos):
        ident = data[pos:pos + 4].decode("latin1")
        nsize, h, pc, cc = struct.unpack_from("<IQII", data, pos + 4)
        n = Node(ident, h)
        p = pos + 24
        for _ in range(pc):
            code = data[p:p + 2]
            nlen, cnt = struct.unpack_from("<HI", data, p + 2)
            p += 8
            name = data[p:p + nlen].decode("latin1")
            p += nlen
            if code[0:1] == b"s":
                e = data.index(b"\0", p)
                n.props[name] = data[p:e].decode("utf-8", "replace")
                n.kinds[name] = "s"
                p = e + 1
            elif code[1:2] == b"v":
                comp = int(chr(code[0]))
                arr = np.frombuffer(data, "<f4", cnt * comp, p).reshape(cnt, comp)
                n.props[name] = arr
                n.kinds[name] = "%dv" % comp
                p += cnt * comp * 4
            else:
                kind = chr(code[0])
                dt = np.dtype(_DTYPE[kind])
                n.props[name] = np.frombuffer(data, dt, cnt, p)
                n.kinds[name] = kind
                p += cnt * dt.itemsize
        for _ in range(cc):
            kid, p = node(p)
            n.kids.append(kid)
        return n, pos + nsize

    out, pos = [], 16
    for _ in range(roots):
        n, pos = node(pos)
        out.append(n)
    return out


def _pack(n):
    body = bytearray()
    for name, value in n.props.items():
        kind = n.kinds[name]
        raw_name = name.encode("latin1")
        if kind == "s":
            body += struct.pack("<2sHI", b"s\0", len(raw_name), 1) + raw_name
            body += value.encode("utf-8") + b"\0"
        elif kind.endswith("v"):
            arr = np.ascontiguousarray(value, "<f4").reshape(-1, int(kind[0]))
            body += struct.pack("<2sHI", kind.encode(), len(raw_name), len(arr)) + raw_name
            body += arr.tobytes()
        else:
            arr = np.ascontiguousarray(value, _DTYPE[kind]).reshape(-1)
            body += struct.pack("<2sHI", kind.encode() + b"\0", len(raw_name), len(arr)) + raw_name
            body += arr.tobytes()
    for kid in n.kids:
        body += _pack(kid)
    head = n.id.encode("latin1") + struct.pack("<IQII", 24 + len(body), n.hash, len(n.props), len(n.kids))
    return head + bytes(body)


def write_cast(path, roots):
    blob = b"cast" + struct.pack("<III", 1, len(roots), 0)
    for r in roots:
        blob += _pack(r)
    with open(path, "wb") as f:
        f.write(blob)


def int_kind(max_value):
    if max_value <= 0xFF:
        return "b"
    if max_value <= 0xFFFF:
        return "h"
    return "i"


def models(roots):
    out = []
    for r in roots:
        out += r.find("modl")
    return out
