import struct
import sys

_ESZ = {"b": 1, "h": 2, "i": 4, "f": 4, "l": 8, "d": 8}
_FMT = {"b": "B", "h": "H", "i": "I", "l": "Q", "f": "f", "d": "d"}


class Node:
    __slots__ = ("id", "hash", "props", "kids")

    def __init__(self, ident, h):
        self.id, self.hash, self.props, self.kids = ident, h, {}, []

    def find(self, ident):
        return [k for k in self.kids if k.id == ident]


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
                vals = []
                for _ in range(cnt):
                    e = data.index(b"\0", p)
                    vals.append(data[p:e].decode("latin1"))
                    p = e + 1
                n.props[name] = vals
            else:
                comp = int(chr(code[0])) if code[1:2] == b"v" else 1
                kind = "f" if code[1:2] == b"v" else chr(code[0])
                count = cnt * comp
                vals = struct.unpack_from("<%d%s" % (count, _FMT[kind]), data, p)
                p += count * _ESZ[kind]
                n.props[name] = (vals, comp)
        q = p
        for _ in range(cc):
            k, q = node(q)
            n.kids.append(k)
        return n, pos + nsize

    pos, out = 16, []
    for _ in range(roots):
        n, pos = node(pos)
        out.append(n)
    return out


class Mesh:
    def __init__(self, n):
        g = lambda k: n.props[k][0] if k in n.props else None
        vp = n.props["vp"][0]
        self.positions = [tuple(vp[i:i + 3]) for i in range(0, len(vp), 3)]
        vn = g("vn")
        self.normals = [tuple(vn[i:i + 3]) for i in range(0, len(vn), 3)] if vn else []
        uv = g("u0")
        self.uvs = [tuple(uv[i:i + 2]) for i in range(0, len(uv), 2)] if uv else []
        self.colours = list(g("vc") or [])
        f = g("f")
        self.tris = [tuple(f[i:i + 3]) for i in range(0, len(f), 3)]
        self.material_hash = (g("m") or [0])[0]


def load_meshes(path):
    roots = read_cast(path)
    model = roots[0].find("modl")[0]
    mats = {m.hash: (m.props.get("n") or [""])[0] for m in model.find("matl")}
    return [Mesh(m) for m in model.find("mesh")], mats


if __name__ == "__main__":
    meshes, mats = load_meshes(sys.argv[1])
    for i, m in enumerate(meshes):
        xs = [p[0] for p in m.positions]
        ys = [p[1] for p in m.positions]
        zs = [p[2] for p in m.positions]
        print("mesh %d: %d verts, %d tris, material %s, bounds (%.3f %.3f %.3f)-(%.3f %.3f %.3f)"
              % (i, len(m.positions), len(m.tris), mats.get(m.material_hash, hex(m.material_hash)),
                 min(xs), min(ys), min(zs), max(xs), max(ys), max(zs)))
