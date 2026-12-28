import ctypes
import os
import struct

GAME = r"G:\SteamLibrary\steamapps\common\Call of Duty Black Ops Cold War"
ZONE = os.path.join(GAME, "zone")

_oodle = None


def oodle():
    global _oodle
    if _oodle is None:
        _oodle = ctypes.WinDLL(os.path.join(GAME, "oo2core_8_win64.dll"))
        _oodle.OodleLZ_Decompress.restype = ctypes.c_ssize_t
        _oodle.OodleLZ_Decompress.argtypes = [ctypes.c_char_p, ctypes.c_ssize_t, ctypes.c_char_p, ctypes.c_ssize_t,
                                              ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_void_p, ctypes.c_ssize_t,
                                              ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_ssize_t,
                                              ctypes.c_int]
    return _oodle


def oodle_decompress(comp, raw_len):
    out = ctypes.create_string_buffer(raw_len + 64)
    n = oodle().OodleLZ_Decompress(comp, len(comp), out, raw_len, 1, 0, 0, None, 0, None, None, None, 0, 3)
    if n != raw_len:
        raise ValueError("oodle returned %d, wanted %d" % (n, raw_len))
    return out.raw[:raw_len]


def read_header(f):
    f.seek(0)
    magic, count = struct.unpack("<4sI", f.read(8))
    if magic != b"TAFF":
        raise ValueError("not a fastfile")
    recs = {}
    for _ in range(count):
        key, size = struct.unpack("<II", f.read(8))
        recs[key] = f.read(size)
    return recs, f.tell()


def chunks(f, start):
    pos = start
    f.seek(0, 2)
    end = f.tell()
    while pos + 16 <= end:
        f.seek(pos)
        cs, rs, cs2, own = struct.unpack("<4I", f.read(16))
        if cs == 0 or own != pos:
            return
        yield pos, cs, rs, f.read(cs)
        pos += 16 + cs2 if cs2 >= cs else 16 + cs


if __name__ == "__main__":
    import sys
    path = os.path.join(ZONE, sys.argv[1] if len(sys.argv) > 1 else "mp_nuketown6.ff")
    with open(path, "rb") as f:
        recs, start = read_header(f)
        print("tlv keys", [hex(k) for k in recs], "chunks start", hex(start))
        total = 0
        for i, (pos, cs, rs, comp) in enumerate(chunks(f, start)):
            raw = oodle_decompress(comp, rs)
            total += rs
            if i < 3 or i % 50 == 0:
                print(i, hex(pos), cs, rs, raw[:16].hex())
        print("total raw", total)


class Stream:

    def __init__(self, path):
        self.f = open(path, "rb")
        _recs, start = read_header(self.f)
        self.index = []
        raw = 0
        pos = start
        self.f.seek(0, 2)
        end = self.f.tell()
        while pos + 16 <= end:
            self.f.seek(pos)
            cs, rs, cs2, own = struct.unpack("<4I", self.f.read(16))
            if cs == 0 or own != pos:
                break
            self.index.append((raw, rs, pos, cs))
            raw += rs
            pos += 16 + (cs2 if cs2 >= cs else cs)
        self.size = raw
        self.cache = {}

    def chunk(self, i):
        if i not in self.cache:
            if len(self.cache) > 6:
                self.cache.pop(next(iter(self.cache)))
            raw, rs, pos, cs = self.index[i]
            self.f.seek(pos + 16)
            self.cache[i] = oodle_decompress(self.f.read(cs), rs)
        return self.cache[i]

    def read(self, off, n):
        out = bytearray()
        while n > 0:
            lo, hi = 0, len(self.index) - 1
            while lo < hi:
                mid = (lo + hi + 1) // 2
                if self.index[mid][0] <= off:
                    lo = mid
                else:
                    hi = mid - 1
            raw, rs, _pos, _cs = self.index[lo]
            c = self.chunk(lo)
            o = off - raw
            take = min(n, rs - o)
            out += c[o:o + take]
            off += take
            n -= take
        return bytes(out)
