"""Image asset (pool 0x10, 208 bytes) -> stream keys -> highest mip pixels.  Clean-room, read-only.

Layout comes from the exe (IDA, build 0x6a038464; see docs/cw_clean_room/images.md for addresses) and from the pool dump
Greyhound-era captures left on disk (lighting/image_pool_0x10.bin).  The 32-byte stream-entry array lives behind the
item's +0x30 pointer in the LIVE process, so the live path below is written from the IDA layout but NOT yet run against
the game: validate it with the user in game (the self-test in --live prints keys + sizes to eyeball).

    python image_stream.py offline NAME 0xKEY [out.png]   # item fields from the on-disk pool dump, key given by hand
    python image_stream.py live NAME [out.png|out.dds]    # game running: read slot + entries from process memory
"""
import os
import struct
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bcdec
from xpak import Zone

POOL_DUMP = r'E:\Tools\Tools\Greyhound-kxboo\exports\nuketown84\lighting\image_pool_0x10.bin'
IMAGE_POOL = 0x10
ITEM_SIZE = 208
ENTRY_SIZE = 32
M64 = (1 << 64) - 1


def name_hash(name):
    h = 0xCBF29CE484222325
    for c in name.lower().encode():
        h = ((h ^ c) * 0x100000001B3) & M64
    return h & 0x7FFFFFFFFFFFFFFF


class ImageItem:

    def __init__(self, raw):
        self.raw = raw
        self.hash, = struct.unpack_from('<Q', raw, 0x00)
        self.pixel_ptr, = struct.unpack_from('<Q', raw, 0x28)
        self.entries_ptr, = struct.unpack_from('<Q', raw, 0x30)
        self.flags, = struct.unpack_from('<I', raw, 0x90)
        self.total_bytes, self.dxgi = struct.unpack_from('<II', raw, 0x98)
        self.width, self.height, self.depth, self.flags2 = struct.unpack_from('<4H', raw, 0xA0)
        self.stream_count = raw[0xB8]

    def mip_sizes(self):
        out, w, h = [], self.width, self.height
        while True:
            out.append(bcdec.mip_bytes(self.dxgi, w, h))
            if w == 1 and h == 1:
                return out
            w, h = max(1, w >> 1), max(1, h >> 1)

    def mip_count(self):
        acc = 0
        for n, s in enumerate(self.mip_sizes(), 1):
            acc += s
            if acc == self.total_bytes:
                return n
        return None


class StreamEntry:

    def __init__(self, raw):
        self.key, self.rec_index, self.pack_slot, self.pack_gen, self.links, tail = struct.unpack('<QIHHQQ', raw)
        self.cum_end = (tail >> 4) & 0x1FFFFFFF


def entries_sizes(entries):
    prev, out = 0, []
    for e in entries:
        out.append(e.cum_end - prev)
        prev = e.cum_end
    return out


def raw_size(pack, rec):
    if rec.stored:
        return rec.blob_bytes
    f = pack._xsub(rec.slot)
    seg = ((rec.blob_bytes - 1) // 0x100000) * 0x100000
    f.seek(rec.offset + seg)
    count, raw_before = struct.unpack('<II', f.read(8))
    table = struct.unpack('<%dI' % count, f.read(4 * count))
    pos = rec.offset + seg + max(0x80, 8 + 4 * count)
    total = raw_before
    for t in table:
        size, codec = t & 0xFFFFFF, t >> 24
        if codec in (8, 9):
            f.seek(pos)
            total += struct.unpack('<I', f.read(4))[0]
        else:
            total += size
        pos += size
    return total


def top_mip(zone, item, keys):
    sizes = item.mip_sizes()
    for j, key in enumerate(keys):
        for pack, rec in zone.find(key):
            rs = raw_size(pack, rec)
            for m, s in enumerate(sizes):
                if s == rs:
                    w, h = max(1, item.width >> m), max(1, item.height >> m)
                    return m, w, h, pack.read_blob(rec), pack.name, key
            break
    return None


def to_png(path, fmt, w, h, data):
    from PIL import Image
    Image.fromarray(bcdec.decode_mip(fmt, w, h, data)).save(path)


def _cmd_offline(argv):
    name, key = argv[0], int(argv[1], 0)
    pool = open(POOL_DUMP, 'rb').read()
    want = name_hash(name)
    for i in range(len(pool) // ITEM_SIZE):
        if struct.unpack_from('<Q', pool, i * ITEM_SIZE)[0] == want:
            item = ImageItem(pool[i * ITEM_SIZE:(i + 1) * ITEM_SIZE])
            break
    else:
        sys.exit('image not in the pool dump')
    print('%s: %dx%d dxgi %d (%s) total %d bytes mips %s streamed entries %d flags %#x'
          % (name, item.width, item.height, item.dxgi, bcdec.DXGI.get(item.dxgi, ('?',))[0], item.total_bytes,
             item.mip_count(), item.stream_count, item.flags))
    r = top_mip(Zone(), item, [key])
    if r is None:
        sys.exit('key did not resolve to a mip of this image')
    m, w, h, data, pack, key = r
    print('key %016x in %s = mip %d %dx%d, %d raw bytes' % (key, pack, m, w, h, len(data)))
    if len(argv) > 2:
        if argv[2].lower().endswith('.dds'):
            open(argv[2], 'wb').write(bcdec.dds_dx10(item.dxgi, w, h, data))
        else:
            to_png(argv[2], item.dxgi, w, h, data)


def _cmd_live(argv):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    import cw_mem
    g = cw_mem.Game()
    p = g.pool(IMAGE_POOL)
    assert p and p['item_size'] == ITEM_SIZE, 'image pool descriptor moved: %r' % (p,)
    want = name_hash(argv[0])
    free = g.free_slots(p)
    blob = g.read(p['pool'], ITEM_SIZE * p['capacity'])
    for i in range(p['capacity']):
        if p['pool'] + i * ITEM_SIZE in free:
            continue
        if struct.unpack_from('<Q', blob, i * ITEM_SIZE)[0] == want:
            item = ImageItem(blob[i * ITEM_SIZE:(i + 1) * ITEM_SIZE])
            break
    else:
        sys.exit('image not in the live pool')
    raw = g.read(item.entries_ptr, ENTRY_SIZE * item.stream_count) if item.stream_count else b''
    entries = [StreamEntry(raw[k * ENTRY_SIZE:(k + 1) * ENTRY_SIZE]) for k in range(item.stream_count)]
    print('%s slot %d: %dx%d dxgi %d total %d streamed %d flags %#x' % (
        argv[0], i, item.width, item.height, item.dxgi, item.total_bytes, item.stream_count, item.flags))
    for j, (e, s) in enumerate(zip(entries, entries_sizes(entries))):
        print('  entry %d key %016x size %d (cum %d) pack_slot %d gen %d' % (j, e.key, s, e.cum_end, e.pack_slot, e.pack_gen))
    r = top_mip(Zone(), item, [e.key for e in entries])
    if r is None:
        sys.exit('no entry resolved in the xpaks (resident-only image? read +0x28 instead)')
    m, w, h, data, pack, key = r
    print('top mip %d %dx%d from %s key %016x' % (m, w, h, pack, key))
    if len(argv) > 1:
        if argv[1].lower().endswith('.dds'):
            open(argv[1], 'wb').write(bcdec.dds_dx10(item.dxgi, w, h, data))
        else:
            to_png(argv[1], item.dxgi, w, h, data)


if __name__ == '__main__':
    if len(sys.argv) < 3 or sys.argv[1] not in ('offline', 'live'):
        sys.exit(__doc__)
    (_cmd_offline if sys.argv[1] == 'offline' else _cmd_live)(sys.argv[2:])
