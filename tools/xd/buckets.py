"""XDefiant (Snowdrop) world placements and layers: .mbucket, _header and _loadtimesections.

Read docs/xd/world_layers.md first. Everything here follows the S3 client loader
(s3XDefiant_dump.exe, image base 0x140000000):

    sub_14052E0F0  world header loader      (_header.mbakedlevel: tiles, tbN, layerBuckets)
    sub_14052CC70  tag registration         (reads _loadtimesections mutexLayer tags first)
    sub_1425AB680  mutexLayer parser        (uid -> tag indices table at loader+1616)
    sub_140531B90  bucket path builder      (t[x,y,z]_b[n]_[tag].mbucket) + entity reader
    sub_142DD3270  dict key lookup          (pairs > 16 are BINARY-SEARCHED: keys must be sorted)

All three file kinds are the same "BV2" container (magic FF 42 56 32): five varint counts and a
root ref, a string table, a flat word table and one kind byte per node. Table below reads and
writes it byte-exactly (the per-string / per-node "used as dict key" flags are derived).

    python buckets.py roundtrip <files...>           parse + serialize, compare bytes
    python buckets.py info <file>                    bucket / header / loadtimesections summary
    python buckets.py indices <_loadtimesections>    tag table + layer indices (server side)
    python buckets.py free <_header> W D             free tile region for a W x D metre footprint
    python buckets.py demo <_header> <_loadtimesections> <out_dir>   stock-prop smoke layer
    python buckets.py selftest                       transform / tile / tag-rule checks (no game files)

Python 3, no third-party packages.
"""
import hashlib
import math
import os
import struct
import sys

MAGIC = b"\xffBV2"
FIXED = {1: 1, 2: 2, 3: 1, 4: 1, 5: 4, 6: 4, 7: 3, 8: 3, 9: 2, 10: 2, 11: 4, 12: 4, 13: 4}
K_TABLE, K_F4, K_I4, K_F3, K_I3, K_GUID = 0, 5, 6, 7, 8, 11
NULL_REF, TRUE_REF, FALSE_REF = 3, 7, 11
TILE = 40
RADII = (4.0, 5.0, 10.0, 30.0, 300.0, math.inf)
KEYWORDS = ["DEFAULT", "STATIC", "UNDERGROUND"] + ["Boo_Low1_L%d" % i for i in range(7)] + [
    "LastStand_Enabled", "LastStand_Disabled"] + ["Settlement_Village_L%d" % i for i in range(5)] + [
    "Boo_temp", "Settlement_Village_L5"]


def _s32(w):
    w &= 0xFFFFFFFF
    return w - (1 << 32) if w >= 1 << 31 else w


def _rd(data, pos, signed=False):
    kind = data[pos] & 3
    size = (1, 2, 4, 5)[kind]
    if pos + size > len(data):
        raise ValueError("truncated number")
    raw = int.from_bytes(data[pos + (kind == 3):pos + size], "little", signed=signed)
    return (raw if kind == 3 else raw >> 2), pos + size


def _wu(v):
    if v < 0x40:
        return bytes([v << 2])
    if v < 0x4000:
        return ((v << 2) | 1).to_bytes(2, "little")
    if v < 0x40000000:
        return ((v << 2) | 2).to_bytes(4, "little")
    return b"\x03" + v.to_bytes(4, "little")


def _ws(w):
    s = _s32(w)
    if -32 <= s <= 31:
        return ((s << 2) & 0xFF).to_bytes(1, "little")
    if -8192 <= s <= 8191:
        return (((s << 2) | 1) & 0xFFFF).to_bytes(2, "little")
    if -536870912 <= s <= 536870911:
        return (((s << 2) | 2) & 0xFFFFFFFF).to_bytes(4, "little")
    return b"\x03" + (w & 0xFFFFFFFF).to_bytes(4, "little")


class Table:

    def __init__(self, version, root, strings, nodes):
        self.version, self.root = version, root & 0xFFFFFFFF
        self.strings, self.nodes = list(strings), [(k, list(b)) for k, b in nodes]
        self._sidx = None

    @classmethod
    def parse(cls, data):
        data = bytes(data)
        if data[:4] != MAGIC:
            raise ValueError("not a BV2 table")
        pos = 4
        hdr = []
        for _ in range(5):
            v, pos = _rd(data, pos)
            hdr.append(v)
        version, ns, nn, _hashed, nw = hdr
        if version != 4:
            raise ValueError("unsupported BV2 version %d" % version)
        root, pos = _rd(data, pos, True)
        lens = []
        for _ in range(ns):
            v, pos = _rd(data, pos)
            lens.append(v >> 1)
        strings = []
        for n in lens:
            if data[pos + n] != 0:
                raise ValueError("unterminated string")
            strings.append(data[pos:pos + n].decode("utf-8"))
            pos += n + 1
        words = []
        for _ in range(nw):
            v, pos = _rd(data, pos, True)
            words.append(v & 0xFFFFFFFF)
        kinds = []
        for _ in range(nn):
            v, pos = _rd(data, pos)
            kinds.append(v >> 1)
        if pos != len(data):
            raise ValueError("unconsumed data")
        nodes, off = [], 0
        for k in kinds:
            size = words[off] + 2 * (words[off + 1] + 1) if k == 0 else FIXED[k]
            nodes.append((k, words[off:off + size]))
            off += size
        if off != nw:
            raise ValueError("unconsumed words")
        return cls(version, root, strings, nodes)

    def serialize(self):
        order, state = [], [0] * len(self.nodes)
        for start in range(len(self.nodes)):
            pending = [(start, False)]
            while pending:
                index, leaving = pending.pop()
                if leaving:
                    state[index] = 2
                    order.append(index)
                    continue
                if state[index] == 2:
                    continue
                if state[index] == 1:
                    raise ValueError("cyclic BV2 node reference")
                state[index] = 1
                pending.append((index, True))
                kind, words = self.nodes[index]
                if kind == K_TABLE:
                    for ref in reversed(words[2:]):
                        if ref & 3 == 3 and ref >> 2 >= 3:
                            child = (ref >> 2) - 3
                            if child >= len(self.nodes):
                                raise ValueError("BV2 node reference out of range")
                            pending.append((child, False))
        if order == list(range(len(self.nodes))):
            return self._serialize_ordered()
        mapping = {old: new for new, old in enumerate(order)}

        def remap(ref):
            if ref & 3 == 3 and ref >> 2 >= 3:
                return self.node_ref(mapping[(ref >> 2) - 3])
            return ref

        nodes = []
        for old in order:
            kind, words = self.nodes[old]
            if kind == K_TABLE:
                n, m = words[:2]
                array = [remap(ref) for ref in words[2:2 + n]]
                pairs = sorted(((remap(k), remap(v)) for k, v in
                                zip(words[2 + n:2 + n + m], words[2 + n + m:])),
                               key=lambda pair: _s32(pair[0]))
                words = [n, m] + array + [k for k, _ in pairs] + [v for _, v in pairs]
            nodes.append((kind, words))
        return Table(self.version, remap(self.root), self.strings, nodes)._serialize_ordered()

    def _serialize_ordered(self):
        skey, nkey = [False] * len(self.strings), [False] * len(self.nodes)
        for k, b in self.nodes:
            if k == 0:
                for r in b[2 + b[0]:2 + b[0] + b[1]]:
                    if r & 3 == 2 and (r >> 3) < len(skey):
                        skey[r >> 3] = True
                    elif r & 3 == 3 and (r >> 2) >= 3 and (r >> 2) - 3 < len(nkey):
                        nkey[(r >> 2) - 3] = True
        words = [w for _, b in self.nodes for w in b]
        out = bytearray(MAGIC)
        for v in (self.version, len(self.strings), len(self.nodes), sum(nkey), len(words)):
            out += _wu(v)
        out += _ws(self.root)
        enc = [s.encode("utf-8") for s in self.strings]
        for e, f in zip(enc, skey):
            out += _wu((len(e) << 1) | f)
        for e in enc:
            out += e + b"\0"
        for w in words:
            out += _ws(w)
        for (k, _), f in zip(self.nodes, nkey):
            out += _wu((k << 1) | f)
        return bytes(out)

    @staticmethod
    def node_ref(i):
        return ((i + 3) << 2) | 3

    @staticmethod
    def imm(v):
        return (v << 2) & 0xFFFFFFFF

    def _idx(self):
        if self._sidx is None:
            self._sidx = {x: i for i, x in enumerate(self.strings)}
        return self._sidx

    def intern(self, s):
        idx = self._idx()
        if s not in idx:
            idx[s] = len(self.strings)
            self.strings.append(s)
        return (idx[s] << 3) | 2

    def add(self, kind, words):
        self.nodes.append((kind, [w & 0xFFFFFFFF for w in words]))
        return self.node_ref(len(self.nodes) - 1)

    def node(self, ref):
        if ref & 3 == 3 and (ref >> 2) >= 3:
            return self.nodes[(ref >> 2) - 3]
        return None

    def string(self, ref):
        return self.strings[ref >> 3] if ref & 3 == 2 else None

    def integer(self, ref):
        return _s32(ref) >> 2 if ref & 3 == 0 else None

    def number(self, ref):
        if ref & 3 == 1:
            return struct.unpack("<f", struct.pack("<I", ref & ~3))[0]
        return self.integer(ref)

    def guid(self, hex32, kind=K_GUID):
        hi, lo = int(hex32[:16], 16), int(hex32[16:], 16)
        return self.add(kind, [hi & 0xFFFFFFFF, hi >> 32, lo & 0xFFFFFFFF, lo >> 32])

    def guid_hex(self, ref):
        k, w = self.node(ref)
        assert k in (11, 12)
        return "%016X%016X" % (w[0] | w[1] << 32, w[2] | w[3] << 32)

    def f4(self, *v):
        return self.add(K_F4, [struct.unpack("<I", struct.pack("<f", x))[0] for x in v])

    def f3(self, *v):
        return self.add(K_F3, [struct.unpack("<I", struct.pack("<f", x))[0] for x in v])

    def i3(self, x, y, z):
        return self.add(K_I3, [x, y, z])

    def ints(self, ref):
        return tuple(_s32(w) for w in self.node(ref)[1])

    def floats(self, ref):
        return tuple(struct.unpack("<f", struct.pack("<I", w))[0] for w in self.node(ref)[1])

    def items(self, ref):
        _, b = self.node(ref)
        c, p = b[0], b[1]
        return list(zip(b[2 + c:2 + c + p], b[2 + c + p:2 + c + 2 * p]))

    def array(self, ref):
        _, b = self.node(ref)
        return list(b[2:2 + b[0]])

    def get(self, ref, key):
        i = self._idx().get(key)
        for k, v in self.items(ref):
            if i is not None and k == (i << 3) | 2:
                return v
        return None

    def keys(self, ref):
        return {self.string(k): v for k, v in self.items(ref) if k & 3 == 2}

    def set_value(self, ref, key, value):
        kind, b = self.node(ref)
        c, p = b[0], b[1]
        ks = self.intern(key)
        for i in range(p):
            if b[2 + c + i] == ks:
                b[2 + c + p + i] = value & 0xFFFFFFFF
                return
        raise KeyError(key)

    def new_list(self, refs):
        return self.add(K_TABLE, [len(refs), 0] + list(refs))

    def new_dict(self, items):
        pairs = sorted(((self.intern(k), v) for k, v in items.items()), key=lambda kv: _s32(kv[0]))
        return self.add(K_TABLE, [0, len(pairs)] + [k for k, _ in pairs] + [v for _, v in pairs])

    def new_dict_refs(self, pairs):
        pairs = sorted(pairs, key=lambda kv: _s32(kv[0]))
        return self.add(K_TABLE, [0, len(pairs)] + [k for k, _ in pairs] + [v for _, v in pairs])

    def append(self, list_ref, refs):
        _, b = self.node(list_ref)
        assert b[1] == 0
        b[0] += len(refs)
        b.extend(refs)


def quat_to_rows(q, scale, pos):
    x, y, z, w = q
    n = math.sqrt(x * x + y * y + z * z + w * w) or 1.0
    x, y, z, w = x / n, y / n, z / n, w / n
    s = (scale,) * 3 if isinstance(scale, (int, float)) else tuple(scale)
    r = ((1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)),
         (2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)),
         (2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)))
    return [tuple(r[i][j] * s[j] for j in range(3)) + (pos[i],) for i in range(3)]


def rows_to_trs(rows):
    m = [r[:3] for r in rows]
    s = tuple(math.sqrt(sum(m[i][j] ** 2 for i in range(3))) or 1.0 for j in range(3))
    r = [[m[i][j] / s[j] for j in range(3)] for i in range(3)]
    t = r[0][0] + r[1][1] + r[2][2]
    if t > 0:
        k = math.sqrt(t + 1) * 2
        q = ((r[2][1] - r[1][2]) / k, (r[0][2] - r[2][0]) / k, (r[1][0] - r[0][1]) / k, k / 4)
    elif r[0][0] >= r[1][1] and r[0][0] >= r[2][2]:
        k = math.sqrt(1 + r[0][0] - r[1][1] - r[2][2]) * 2
        q = (k / 4, (r[0][1] + r[1][0]) / k, (r[0][2] + r[2][0]) / k, (r[2][1] - r[1][2]) / k)
    elif r[1][1] >= r[2][2]:
        k = math.sqrt(1 + r[1][1] - r[0][0] - r[2][2]) * 2
        q = ((r[0][1] + r[1][0]) / k, k / 4, (r[1][2] + r[2][1]) / k, (r[0][2] - r[2][0]) / k)
    else:
        k = math.sqrt(1 + r[2][2] - r[0][0] - r[1][1]) * 2
        q = ((r[0][2] + r[2][0]) / k, (r[1][2] + r[2][1]) / k, k / 4, (r[1][0] - r[0][1]) / k)
    return (rows[0][3], rows[1][3], rows[2][3]), q, s


def make_uid(map_uid_hex, index):
    return map_uid_hex[:16] + "%016X" % (0x8000000000000000 | index)


def tile_of(pos, tile=TILE):
    return tuple((math.ceil(c / tile) - 1) * tile for c in pos)


def bucket_for_radius(r):
    return next(i for i, m in enumerate(RADII) if r <= m)


def bucket_name(tile, b, tag="", static=False):
    return "%s[%d,%d,%d]_b[%d]%s.mbucket" % ("ts" if static else "t", *tile, b, "_[%s]" % tag if tag else "")


def _scalar(t, v):
    if isinstance(v, bool):
        return TRUE_REF if v else FALSE_REF
    if isinstance(v, int):
        return t.imm(v)
    if isinstance(v, float):
        return (struct.unpack("<I", struct.pack("<f", v))[0] & ~3) | 1
    return t.intern(v)


def write_bucket(path, placements, stream_tag=""):
    t = Table(4, 0, [], [])
    ents = []
    zero_row = t.add(K_I4, [0, 0, 0, 1])
    for p in placements:
        rows = quat_to_rows(p.get("rotation", (0, 0, 0, 1)), p.get("scale", 1.0), p["position"])
        mat = t.new_list([t.f4(*r) for r in rows] + [zero_row])
        e = {"allowTwoSidedLastLod": FALSE_REF, "canGenerateCoverSets": FALSE_REF,
             "juiceHasClientData": t.imm(0), "matrix": mat,
             "name": t.intern(p.get("name") or os.path.splitext(os.path.basename(p["graphobject_path"]))[0]),
             "resource": t.intern(p["graphobject_path"]),
             "streamTag": t.intern(p.get("stream_tag", stream_tag)), "type": t.intern("Prop"),
             "uid": t.guid(p["uid"])}
        if p.get("graph_input"):
            e["graphInput"] = t.new_dict_refs([(t.imm(k), _scalar(t, v)) for k, v in p["graph_input"].items()])
        ents.append(t.new_dict(e))
    t.root = t.new_list(ents)
    data = t.serialize()
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)
    pts = [p["position"] for p in placements]
    return {"count": len(pts), "min": tuple(min(c) for c in zip(*pts)), "max": tuple(max(c) for c in zip(*pts)),
            "bytes": len(data)}


def parse_bucket(data):
    t = Table.parse(data)
    out = []
    for e in t.array(t.root):
        d = t.keys(e)
        r = {"type": t.string(d["type"]), "name": t.string(d.get("name", 0)), "resource": t.string(d.get("resource", 0)),
             "streamTag": t.string(d.get("streamTag", 0)), "uid": t.guid_hex(d["uid"]) if "uid" in d else None}
        if "matrix" in d:
            rows = [t.floats(x) for x in t.array(d["matrix"])[:3]]
            r["rows"] = rows
            r["position"], r["rotation"], r["scale"] = rows_to_trs(rows)
        out.append(r)
    return out


class LoadTime(Table):
    def mutex_layers(self):
        out = []
        for s in self.array(self.root):
            m = self.get(s, "mutexLayer")
            if m is None:
                continue
            md = self.keys(m)
            vars_ = {}
            for k, v in self.items(md["vars"]):
                vars_[self.guid_hex(k)] = [self.string(x) for x in self.array(self.keys(v)["tags"])]
            out.append((self.guid_hex(md["uid"]), vars_))
        return out

    def tag_table(self, keywords=KEYWORDS):
        new = sorted({t for _, v in self.mutex_layers() for tags in v.values() for t in tags if t})
        return list(keywords) + [t for t in new if t not in keywords]

    def layer_indices(self, keywords=KEYWORDS):
        tab = self.tag_table(keywords)
        out = {}
        for _, v in self.mutex_layers():
            for uid, tags in v.items():
                for t in tags:
                    if t and tab.index(t) not in out.setdefault(uid, []):
                        out[uid].append(tab.index(t))
        return out

    def add_mutex_layer(self, layer_uid, map_uid, tag, aabb):
        lo, hi = aabb
        var = self.new_dict({"aabbmax": self.f3(*hi), "aabbmin": self.f3(*lo),
                             "tags": self.new_list([self.intern(tag)])})
        layer = self.new_dict({"uid": self.guid(layer_uid), "aabbmax": self.f3(*hi), "aabbmin": self.f3(*lo),
                               "vars": self.new_dict_refs([(self.guid(map_uid), var)])})
        self.append(self.root, [self.new_dict({"mutexLayer": layer})])


class Header(Table):
    def info(self):
        d = self.keys(self.root)
        return {"rootPath": self.string(d["rootPath"]), "tileSize": self.integer(d["tileSizeInMeters"]),
                "numBuckets": self.integer(d["numBuckets"]), "numTiles": self.integer(d["numTiles"]),
                "bucketRadii": [self.number(self.keys(r)["maxRadius"]) for r in self.array(d["tileBucketInfo"])]}

    def tiles(self):
        out = []
        for ref in self.array(self.keys(self.root)["tiles"]):
            d = self.keys(ref)
            tile = {"id": self.ints(d["id"]), "buckets": {}, "ref": ref}
            for k, v in d.items():
                if k.startswith("tb"):
                    b = self.keys(v)
                    tile["buckets"][int(k[2:])] = {
                        "min": self.ints(b["aMin"]), "max": self.ints(b["aMax"]), "count": self.integer(b["numEntities"]),
                        "entries": [{"fileType": self.integer(self.keys(e)["fileType"]),
                                     "streamTag": self.string(self.keys(e)["streamTag"]),
                                     "uid": self.guid_hex(self.keys(e)["uid"])} for e in self.array(b["layerBuckets"])]}
            out.append(tile)
        return out

    def add_tile(self, tile_id, buckets, tag, zero_uid=None):
        d = self.keys(self.root)
        root_path = self.string(d["rootPath"])
        if not hasattr(self, "_ids"):
            self._ids = {t["id"] for t in self.tiles()}
        if tuple(tile_id) in self._ids:
            raise ValueError("tile %s already exists" % (tile_id,))
        self._ids.add(tuple(tile_id))
        zero_uid = zero_uid or self.guid("0" * 32)
        tile = {"id": self.i3(*tile_id)}
        for n, b in buckets.items():
            entry = self.new_dict({"file": self.intern("%s/%s" % (root_path, bucket_name(tile_id, n, tag))),
                                   "fileType": self.imm(1), "streamTag": self.intern(tag), "uid": zero_uid})
            tile["tb%d" % n] = self.new_dict({
                "aMax": self.i3(*[math.ceil(c) for c in b["max"]]), "aMin": self.i3(*[math.floor(c) for c in b["min"]]),
                "layerBuckets": self.new_list([entry]), "numEntities": self.imm(b["count"])})
        tiles_ref = d["tiles"]
        self.append(tiles_ref, [self.new_dict(tile)])
        self.set_value(self.root, "numTiles", self.imm(self.integer(d["numTiles"]) + 1))


def free_region(header, w, d, margin=400, mode="outside"):
    cells = {(t["id"][0], t["id"][2]) for t in header.tiles() if abs(t["id"][0]) < 1_000_000}
    xs, zs = [c[0] for c in cells], [c[1] for c in cells]
    if mode == "outside":
        return ((max(xs) + TILE + margin) // TILE * TILE, (min(zs) + max(zs)) // 2 // TILE * TILE)
    nx, nz, m = -(-w // TILE), -(-d // TILE), margin // TILE
    for x in range(min(xs), max(xs), TILE):
        for z in range(min(zs), max(zs), TILE):
            if all((x + i * TILE, z + j * TILE) not in cells
                   for i in range(-m, nx + m) for j in range(-m, nz + m)):
                return x, z
    raise ValueError("no free region")


def plan(placements, tag, radius_default=10.0):
    out = {}
    for p in placements:
        b = p.get("bucket", bucket_for_radius(p.get("radius", radius_default)))
        out.setdefault(tile_of(p["position"]), {}).setdefault(b, []).append(p)
    return out


def add_layer(header_bytes, loadtime_bytes, placements, out_dir, *, map_uid, tag=None, mutex_uid=None,
              keywords=KEYWORDS, radius_default=10.0):
    h, lt = Header.parse(header_bytes), LoadTime.parse(loadtime_bytes)
    tab = lt.tag_table(keywords)
    if tag:
        if tag in tab:
            raise ValueError("tag already present")
        if any(t > tag for t in tab[len(keywords):]):
            raise ValueError("tag must sort after every existing tag (use a map uid starting with FF) or "
                             "the indices of retail layers shift")
    for n, p in enumerate(placements):
        p.setdefault("uid", make_uid(map_uid, n))
    root = h.info()["rootPath"]
    world_dir = os.path.join(out_dir, *root.lower().split("/"))
    spec = {}
    for tile, bks in plan(placements, tag, radius_default).items():
        spec[tile] = {}
        for b, ps in bks.items():
            m = write_bucket(os.path.join(world_dir, bucket_name(tile, b, (tag or "").lower())), ps, tag or "")
            r = max(p.get("radius", radius_default) for p in ps)
            spec[tile][b] = {"count": m["count"], "min": tuple(c - r for c in m["min"]), "max": tuple(c + r for c in m["max"])}
    for tile, bks in spec.items():
        h.add_tile(tile, bks, tag or "")
    info = {"tiles": len(spec), "buckets": sum(len(b) for b in spec.values()), "root": root}
    if tag:
        lo = tuple(min(b["min"][i] for bks in spec.values() for b in bks.values()) for i in range(3))
        hi = tuple(max(b["max"][i] for bks in spec.values() for b in bks.values()) for i in range(3))
        lt.add_mutex_layer(mutex_uid or map_uid[:16] + "0" * 15 + "1", map_uid, tag, (lo, hi))
        info["tag_index"] = lt.tag_table(keywords).index(tag)
        info["tag"] = tag
    return h.serialize(), (lt.serialize() if tag else bytes(loadtime_bytes)), info


def validate(header_bytes, loadtime_bytes, keywords=KEYWORDS):
    h, lt = Header.parse(header_bytes), LoadTime.parse(loadtime_bytes)
    bad, tab, inf = [], lt.tag_table(keywords), h.info()
    tiles = h.tiles()
    if len(tiles) != inf["numTiles"]:
        bad.append("numTiles %d != %d tiles" % (inf["numTiles"], len(tiles)))
    for t in tiles:
        for n, b in t["buckets"].items():
            if n >= inf["numBuckets"]:
                bad.append("tile %s bucket %d >= numBuckets" % (t["id"], n))
            for e in b["entries"]:
                if e["streamTag"] and (e["streamTag"] not in tab or tab.index(e["streamTag"]) <= 0):
                    bad.append("tile %s b%d: streamTag %s not resolvable" % (t["id"], n, e["streamTag"]))
    for tab_ in (h, lt):
        for k, b in tab_.nodes:
            if k == 0 and b[1]:
                ks = [_s32(x) for x in b[2 + b[0]:2 + b[0] + b[1]]]
                if any(ks[i] >= ks[i + 1] for i in range(len(ks) - 1)):
                    bad.append("unsorted dict keys")
                    break
    return bad


def _read(p):
    with open(p, "rb") as f:
        return f.read()


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 1
    cmd = argv[1]
    if cmd == "roundtrip":
        bad = 0
        for p in argv[2:]:
            d = _read(p)
            ok = Table.parse(d).serialize() == d
            bad += not ok
            print("%s %s (%d bytes)" % ("ok  " if ok else "FAIL", p, len(d)))
        return 1 if bad else 0
    if cmd == "info":
        d = _read(argv[2])
        name = os.path.basename(argv[2])
        if name.startswith("_header"):
            h = Header.parse(d)
            print(h.info(), "tiles:", len(h.tiles()))
        elif name.startswith("_loadtime"):
            lt = LoadTime.parse(d)
            print("mutex layers:", len(lt.mutex_layers()), "tags:", len(lt.tag_table()))
        else:
            for e in parse_bucket(d)[:20]:
                print(e["type"], e["name"], e.get("resource"), e.get("position"))
        return 0
    if cmd == "indices":
        lt = LoadTime.parse(_read(argv[2]))
        tab = lt.tag_table()
        print(len(tab), "tags; last:", tab[-1])
        for uid, idx in list(lt.layer_indices().items())[:80]:
            print(uid, idx)
        return 0
    if cmd == "free":
        print(free_region(Header.parse(_read(argv[2])), int(argv[3]), int(argv[4])))
        return 0
    if cmd == "selftest":
        import random
        random.seed(1)
        for _ in range(200):
            q = [random.uniform(-1, 1) for _ in range(4)]
            n = math.sqrt(sum(c * c for c in q))
            q = tuple(c / n for c in q)
            sc = tuple(random.uniform(.2, 5) for _ in range(3))
            pos = tuple(random.uniform(-2000, 2000) for _ in range(3))
            p2, q2, s2 = rows_to_trs(quat_to_rows(q, sc, pos))
            assert max(abs(a - b) for a, b in zip(sc, s2)) < 1e-9 and max(abs(a - b) for a, b in zip(pos, p2)) < 1e-9
            assert abs(sum(a * b for a, b in zip(q, q2))) > 1 - 1e-9
        assert tile_of((-1304.18, 0.0, 760.44)) == (-1320, -40, 760) and tile_of((12.6, 40.0, 8.1)) == (0, 0, 0)
        assert [bucket_for_radius(r) for r in (1, 4.5, 8, 20, 100, 1e4)] == [0, 1, 2, 3, 4, 5]
        t = Table(4, 0, [], [])
        d = t.new_dict({"zz": t.imm(1), "aa": t.imm(2), "mm": t.imm(3)})
        ks = [_s32(k) for k, _ in t.items(d)]
        assert ks == sorted(ks) and t.get(d, "aa") == t.imm(2)
        lt = LoadTime(4, 0, [], [])
        lt.root = lt.new_list([])
        lt.add_mutex_layer("A" * 32, "B" * 32, "FFFF", ((0, 0, 0), (1, 1, 1)))
        assert LoadTime.parse(lt.serialize()).tag_table()[-1] == "FFFF" and len(lt.tag_table()) == 20
        print("selftest ok")
        return 0
    if cmd == "demo":
        h, lt, out = _read(argv[2]), _read(argv[3]), argv[4]
        map_uid = "FF" + hashlib.sha1(b"xd-demo").hexdigest()[:30].upper()
        x0, z0 = free_region(Header.parse(h), 80, 80)
        props = [{"graphobject_path": "battlecat/graph objects/prop/PR_SGN_0391_A.mgraphobject",
                  "position": (x0 + 10 + 8 * i, 0.0, z0 + 20 + 6 * (i % 3)), "rotation": (0, math.sin(i / 2), 0, math.cos(i / 2)),
                  "radius": 4.0} for i in range(6)]
        nh, nlt, info = add_layer(h, lt, props, out, map_uid=map_uid, tag=map_uid)
        wdir = os.path.join(out, *info["root"].lower().split("/"))
        for name, data in (("_header.mbakedlevel", nh), ("_loadtimesections.mbakedlevel", nlt)):
            with open(os.path.join(wdir, name), "wb") as f:
                f.write(data)
        print(info, "problems:", validate(nh, nlt))
        return 0
    print(__doc__)
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
