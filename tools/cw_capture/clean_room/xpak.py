"""Clean-room reader for Black Ops Cold War (T9) streaming packages: <pack>.xpak (index) + <pack>-NNNNN.xsub (data).

Everything here was derived from the game's own files and the game exe (IDA, Steam build TimeDateStamp 0x6a038464);
see docs/cw_clean_room/images.md for the spec and for which facts are VERIFIED vs INFERRED.

Memory: only the .xpak index (<= ~7 MB per pack) is held in RAM; .xsub data (hundreds of MB each) is read with
seek+read, one blob at a time. Nothing is written.

    python xpak.py list  core_hd            # header, xsub table, first records
    python xpak.py blob  core_hd 0x1192a98ff9a4a [out.bin]
    python xpak.py scan  core_hd            # decode-structure sanity scan over a sample of records
"""
import bisect
import ctypes
import os
import struct
import sys

ZONE_DIR = r'G:\SteamLibrary\steamapps\common\Call of Duty Black Ops Cold War\zone'
OODLE_DLL = r'G:\SteamLibrary\steamapps\common\Call of Duty Black Ops Cold War\oo2core_8_win64.dll'

XPAK_MAGIC = 0x4950414B
SEGMENT_SPAN = 0x100000
SEGMENT_MIN_HEADER = 0x80
OFFSET_UNIT = 0x80
CHUNK_CODECS_OODLE = (8, 9)
SECTION_TABLE_OFFSET = 0x7A0
XSUB_TABLE_OFFSET = 0x800


class Oodle:

    def __init__(self, path=OODLE_DLL):
        self.dll = ctypes.WinDLL(path)
        fn = self.dll.OodleLZ_Decompress
        fn.restype = ctypes.c_ssize_t
        fn.argtypes = [ctypes.c_char_p, ctypes.c_ssize_t, ctypes.c_char_p, ctypes.c_ssize_t,
                       ctypes.c_int, ctypes.c_int, ctypes.c_int,
                       ctypes.c_void_p, ctypes.c_ssize_t, ctypes.c_void_p, ctypes.c_void_p,
                       ctypes.c_void_p, ctypes.c_ssize_t, ctypes.c_int]
        self._fn = fn

    def decompress(self, comp, raw_len):
        out = ctypes.create_string_buffer(raw_len + 64)
        n = self._fn(comp, len(comp), out, raw_len, 1, 0, 0, None, 0, None, None, None, 0, 3)
        if n != raw_len:
            raise ValueError('OodleLZ_Decompress returned %d, wanted %d' % (n, raw_len))
        return out.raw[:raw_len]


class Record:
    __slots__ = ('key', 'size_flag', 'slot', 'unit_offset')

    def __init__(self, key, size_flag, slot, unit_offset):
        self.key, self.size_flag, self.slot, self.unit_offset = key, size_flag, slot, unit_offset

    @property
    def stored(self):
        return not (self.size_flag & 1)

    @property
    def blob_bytes(self):
        return (self.size_flag >> 1) & 0x3FFFFFFF

    @property
    def offset(self):
        return self.unit_offset * OFFSET_UNIT


class Xpak:
    def __init__(self, name_or_path, zone_dir=ZONE_DIR):
        path = name_or_path if os.path.isfile(name_or_path) else os.path.join(zone_dir, name_or_path + '.xpak')
        self.path = path
        self.zone_dir = os.path.dirname(path)
        self.name = os.path.splitext(os.path.basename(path))[0]
        with open(path, 'rb') as f:
            h = f.read(0x30)
            (self.magic, self.version, self.header_size, self.kind0, self.kind,
             self.slot_bits, self.file_size, self.pack_id, self.xsub_count) = struct.unpack_from('<IHHQIIQQI', h, 0)
            if self.magic != XPAK_MAGIC:
                raise ValueError('not an xpak: magic %08x' % self.magic)
            f.seek(SECTION_TABLE_OFFSET)
            self.record_count, self.records_offset, self.records_bytes = struct.unpack('<QQQ', f.read(24))
            f.seek(XSUB_TABLE_OFFSET)
            t = f.read(11 * self.xsub_count)
            self.xsubs = [(struct.unpack_from('<Q', t, i * 11)[0], int.from_bytes(t[i * 11 + 8:i * 11 + 11], 'little'))
                          for i in range(self.xsub_count)]
            f.seek(self.records_offset)
            self.index = f.read(self.records_bytes)
        self.shift = 32 - self.slot_bits
        self._keys = None
        self._files = {}

    def record(self, i):
        key, size_flag, packed = struct.unpack_from('<QII', self.index, i * 16)
        return Record(key, size_flag, packed >> self.shift, packed & ((1 << self.shift) - 1))

    def find(self, key):
        lo, hi = 0, self.record_count
        while lo < hi:
            mid = (lo + hi) >> 1
            k = struct.unpack_from('<Q', self.index, mid * 16)[0]
            if k < key:
                lo = mid + 1
            else:
                hi = mid
        if lo < self.record_count and struct.unpack_from('<Q', self.index, lo * 16)[0] == key:
            return self.record(lo)
        return None

    def __iter__(self):
        for i in range(self.record_count):
            yield self.record(i)

    def xsub_path(self, slot):
        file_no = self.xsubs[slot][1] & 0xFFFF
        return os.path.join(self.zone_dir, '%s-%05d.xsub' % (self.name, file_no))

    def _xsub(self, slot):
        f = self._files.get(slot)
        if f is None:
            f = self._files[slot] = open(self.xsub_path(slot), 'rb')
        return f

    def close(self):
        for f in self._files.values():
            f.close()
        self._files.clear()

    def read_blob(self, rec, oodle=None):
        f = self._xsub(rec.slot)
        base, total = rec.offset, rec.blob_bytes
        if rec.stored:
            f.seek(base)
            return f.read(total)
        oodle = oodle or default_oodle()
        out = bytearray()
        seg_pos = 0
        while seg_pos < total:
            f.seek(base + seg_pos)
            head = f.read(8)
            count, raw_before = struct.unpack('<II', head)
            if raw_before != len(out):
                raise ValueError('segment raw offset %d != decoded %d' % (raw_before, len(out)))
            table = struct.unpack('<%dI' % count, f.read(4 * count))
            header_len = max(SEGMENT_MIN_HEADER, 8 + 4 * count)
            f.seek(base + seg_pos + header_len)
            for entry in table:
                size, codec = entry & 0xFFFFFF, entry >> 24
                data = f.read(size)
                if codec in CHUNK_CODECS_OODLE:
                    raw_len, = struct.unpack_from('<I', data, 0)
                    out += oodle.decompress(data[4:], raw_len)
                elif codec == 0:
                    out += data
                else:
                    raise NotImplementedError('chunk codec %d (exe also has 2/3; never seen in the shipped packs)' % codec)
            seg_pos += SEGMENT_SPAN
        return bytes(out)


_oodle = None


def default_oodle():
    global _oodle
    if _oodle is None:
        _oodle = Oodle()
    return _oodle


class Zone:

    def __init__(self, zone_dir=ZONE_DIR, names=None):
        self.zone_dir = zone_dir
        names = names or sorted(os.path.splitext(n)[0] for n in os.listdir(zone_dir) if n.endswith('.xpak'))
        names.sort(key=lambda n: (not n.endswith('_hd'), n))
        self.names = names
        self._packs = {}

    def pack(self, name):
        p = self._packs.get(name)
        if p is None:
            p = self._packs[name] = Xpak(name, self.zone_dir)
        return p

    def find(self, key):
        for n in self.names:
            p = self.pack(n)
            r = p.find(key)
            if r is not None:
                yield p, r


def _cmd_list(argv):
    x = Xpak(argv[0])
    print('%s: version %d, kind %d, slot_bits %d, pack id %016x, size %#x, records %d (at %#x, %#x bytes), xsubs %d'
          % (x.name, x.version, x.kind, x.slot_bits, x.pack_id, x.file_size, x.record_count, x.records_offset,
             x.records_bytes, x.xsub_count))
    for i, (xid, idx) in enumerate(x.xsubs[:8]):
        print('  xsub slot %d: id %016x index %#x -> %s' % (i, xid, idx, os.path.basename(x.xsub_path(i))))
    for i in range(min(8, x.record_count)):
        r = x.record(i)
        print('  rec %d: key %016x %s blob %d bytes slot %d offset %#x' % (
            i, r.key, 'stored' if r.stored else 'chunked', r.blob_bytes, r.slot, r.offset))


def _cmd_blob(argv):
    x = Xpak(argv[0])
    r = x.find(int(argv[1], 0))
    if r is None:
        sys.exit('key not in this pack')
    data = x.read_blob(r)
    print('decoded %d bytes (blob %d bytes on disk, %s)' % (len(data), r.blob_bytes, 'stored' if r.stored else 'chunked'))
    if len(argv) > 2:
        with open(argv[2], 'wb') as f:
            f.write(data)


def _cmd_scan(argv):
    import random
    x = Xpak(argv[0])
    random.seed(1)
    ok = bad = 0
    sizes = {}
    for i in random.sample(range(x.record_count), min(200, x.record_count)):
        r = x.record(i)
        try:
            d = x.read_blob(r)
            ok += 1
            sizes[len(d)] = sizes.get(len(d), 0) + 1
        except Exception as e:
            bad += 1
            print('  rec %d key %016x: %s' % (i, r.key, e))
    print('decoded ok %d bad %d; raw sizes: %s' % (ok, bad, sorted(sizes.items())))


if __name__ == '__main__':
    cmds = {'list': _cmd_list, 'blob': _cmd_blob, 'scan': _cmd_scan}
    if len(sys.argv) < 3 or sys.argv[1] not in cmds:
        sys.exit(__doc__)
    cmds[sys.argv[1]](sys.argv[2:])
