import json, os, struct
CAP = os.environ.get("CW_TERRAIN_RESEARCH", "")
E = json.load(open(os.path.join(CAP, "evidence.json"))) if CAP else {"storage": {}, "materials": []}
ST = E["storage"]
_cache = {}
def blob(key):
    s = ST.get(key)
    if not s:
        return None
    f = s["file"]
    if f not in _cache:
        _cache[f] = open(os.path.join(CAP, f), "rb")
    h = _cache[f]
    h.seek(s["offset"])
    return h.read(s["bytes"])
M64 = (1 << 64) - 1
def h60(s):
    h = 0xCBF29CE484222325
    for c in s.lower().encode():
        h ^= c
        h = (h * 0x100000001B3) & M64
    return h & 0x0FFFFFFFFFFFFFFF
EV = {int(m["name_hash"], 16): m for m in E["materials"]}
def u64(b, o): return struct.unpack_from("<Q", b, o)[0]
def u32(b, o): return struct.unpack_from("<I", b, o)[0]
def f32(b, o): return struct.unpack_from("<f", b, o)[0]
