#!/usr/bin/env python3
"Cold War terrain source (TerrainGfx asset, pool 0xB1) -> the folder import/cw/terrain_capture reads."
import argparse
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)

TERRAIN_POOL, TERRAIN_SIZE = 0xB1, 296
ROOT = 472
DXGI_R16, DXGI_R32_UINT, DXGI_BC3, DXGI_BC3_SRGB = 56, 42, 77, 78


def dds_header(width, height, dxgi):
    def base(flags, pitch, pf, caps=0x1000):
        h = b'DDS ' + struct.pack('<7I', 124, flags, height, width, pitch, 1, 1) + b'\0' * 44
        return h + struct.pack('<8I', 32, *pf) + struct.pack('<5I', caps, 0, 0, 0, 0)
    if dxgi == DXGI_R16:
        return base(0x2100F, width * 2, (0x20000, 0, 16, 0xFFFF, 0, 0, 0))
    if dxgi in (DXGI_BC3, DXGI_BC3_SRGB):
        blocks = max(1, (width + 3) // 4) * max(1, (height + 3) // 4)
        return base(0xA1007, blocks * 16, (4, 0x35545844, 0, 0, 0, 0, 0))
    if dxgi == DXGI_R32_UINT:
        return base(0x2100F, width * 4, (4, 0x30315844, 0, 0, 0, 0, 0)) + struct.pack('<5I', DXGI_R32_UINT, 3, 0, 1, 0)
    raise ValueError('unsupported format %d' % dxgi)


def payload_size(width, height, dxgi):
    if dxgi == DXGI_R16:
        return width * height * 2
    if dxgi == DXGI_R32_UINT:
        return width * height * 4
    if dxgi in (DXGI_BC3, DXGI_BC3_SRGB):
        return max(1, (width + 3) // 4) * max(1, (height + 3) // 4) * 16
    raise ValueError(dxgi)


def parse_roots(header, roots):
    count = struct.unpack_from('<I', header, 8)[0]
    out = []
    for m in range(count):
        r = roots[m * ROOT:(m + 1) * ROOT]
        out.append(dict(
            shift=struct.unpack_from('<f', r, 0x58)[0],
            origin=struct.unpack_from('<2f', r, 0xE8), cell=struct.unpack_from('<f', r, 0xF0)[0],
            bias=struct.unpack_from('<f', r, 0xF4)[0], range=struct.unpack_from('<f', r, 0xF8)[0],
            cells=struct.unpack_from('<2H', r, 0x100),
            images={k: struct.unpack_from('<Q', r, o)[0] for k, o in (('atlas', 0x168), ('holes', 0x170), ('colour', 0x1C0))}))
    return out


def offline(args):
    folder = args.folder
    header = open(os.path.join(folder, 'header.terraingfx.bin'), 'rb').read()
    roots = parse_roots(header, open(os.path.join(folder, 'mapping_root_0010.bin'), 'rb').read())
    for i, r in enumerate(roots):
        print('mapping %d: origin %s cell %g bias %g range %g shift %g cells %s' % (i, r['origin'], r['cell'], r['bias'], r['range'], r['shift'], r['cells']))
    ptrs = struct.unpack('<80Q', open(os.path.join(folder, 'array_0038_u64.bin'), 'rb').read())
    ids = struct.unpack('<80I', open(os.path.join(folder, 'array_0048_u32.bin'), 'rb').read())
    bind = dict(zip(ptrs, ids))
    import glob
    byid = {}
    for f in glob.glob(os.path.join(folder, 'terrain_images', 'binding_*.dds')):
        byid[int(os.path.basename(f)[8:11])] = f
    for i, r in enumerate(roots):
        row = {k: bind.get(v) for k, v in r['images'].items()}
        print('mapping %d image bindings %s' % (i, row))
        for k, b in row.items():
            f = byid.get(b)
            if not f:
                print('  no dds for', k, b)
                continue
            head = open(f, 'rb').read(148)
            h, w = struct.unpack_from('<II', head, 12)
            if head[84:88] == b'DX10':
                fmt = struct.unpack_from('<I', head, 128)[0]
            elif head[84:88] == b'DXT5':
                fmt = DXGI_BC3
            else:
                fmt = DXGI_R16
            mine = dds_header(w, h, fmt)
            same = head[:len(mine)] == mine
            size_ok = os.path.getsize(f) == len(mine) + payload_size(w, h, fmt)
            print('  %-6s binding %3d %4dx%-4d dxgi %2d  header identical %s  size ok %s' % (k, b, w, h, fmt, same, size_ok))
    if args.static:
        from gt_json import iter_records
        r0 = roots[0]
        atlas = byid[bind[r0['images']['atlas']]]
        f = open(atlas, 'rb')
        side = struct.unpack_from('<I', open(atlas, 'rb').read(20), 12)[0]
        spacing = r0['cell'] * r0['cells'][0] / (side + 1.0)
        diffs = []
        for rec in iter_records(args.static):
            n = rec['Name']
            if 'foliage' not in n:
                continue
            x, y, z = rec['Position']
            if abs(x) <= 6000 and abs(y) <= 6000:
                continue
            px = min(max((x - r0['origin'][0]) / spacing, 0.0), side - 1.0)
            py = min(max((y - r0['origin'][1]) / spacing, 0.0), side - 1.0)
            x0, y0 = int(px), int(py)
            x1, y1 = min(x0 + 1, side - 1), min(y0 + 1, side - 1)
            fx, fy = px - x0, py - y0

            def h(row, col):
                f.seek(128 + (row * side + col) * 2)
                return struct.unpack('<H', f.read(2))[0] / 65535.0
            s = (h(y0, x0) * (1 - fx) + h(y0, x1) * fx) * (1 - fy) + (h(y1, x0) * (1 - fx) + h(y1, x1) * fx) * fy
            ground = r0['bias'] + r0['range'] * s - r0['shift']
            diffs.append(abs(z - ground))
        diffs.sort()
        if diffs:
            print('far foliage placements %d: median |z - ground| %.3f in, p95 %.3f in' % (len(diffs), diffs[len(diffs) // 2], diffs[len(diffs) * 95 // 100]))


STREAM_ENTRY = 32


def read_image(game, ptr):
    head = game.read(ptr, 208)
    img = dict(header=head,
               hash=struct.unpack_from('<Q', head, 0)[0] & 0x0FFFFFFFFFFFFFFF,
               data=struct.unpack_from('<Q', head, 0x28)[0],
               entries=struct.unpack_from('<Q', head, 0x30)[0],
               size=struct.unpack_from('<I', head, 0x98)[0], fmt=struct.unpack_from('<I', head, 0x9C)[0],
               w=struct.unpack_from('<H', head, 0xA0)[0], h=struct.unpack_from('<H', head, 0xA2)[0],
               stream_count=head[0xB8], keys=[])
    if img['stream_count']:
        raw = game.read(img['entries'], STREAM_ENTRY * img['stream_count']) or b''
        img['keys'] = [struct.unpack_from('<Q', raw, i * STREAM_ENTRY)[0] for i in range(len(raw) // STREAM_ENTRY)]
    return img


def streamed_top_level(img, packs, zone_dir):
    import image_stream
    import xpak
    zone = xpak.Zone(zone_dir=zone_dir, names=packs) if (packs or zone_dir != xpak.ZONE_DIR) else xpak.Zone()
    item = image_stream.ImageItem(img['header'])
    best = None
    for key in (k for k in img['keys'] if k):
        hit = image_stream.top_mip(zone, item, [key])
        if hit is not None and (best is None or hit[0] < best[0]):
            best = hit
    if best is None:
        return None
    level, w, h, data, pack, key = best
    print('    stream key %016x in %s = level %d %dx%d, %d bytes' % (key, pack, level, w, h, len(data)))
    return w, h, data


def live(args):
    from cw_mem import Game
    game = Game()
    pool = game.pool(TERRAIN_POOL)
    if not pool or pool['item_size'] != TERRAIN_SIZE:
        raise SystemExit('terrain pool descriptor not where expected: %s' % pool)
    slots = list(game.live_slots(pool))
    if not slots:
        raise SystemExit('no terrain asset loaded (a map without super terrain?)')
    slot = slots[0][1]
    header = game.read(slot, TERRAIN_SIZE)
    n_roots = struct.unpack_from('<I', header, 8)[0]
    roots_ptr = struct.unpack_from('<Q', header, 0x10)[0]
    n_img = struct.unpack_from('<I', header, 0x30)[0]
    img_ptr = struct.unpack_from('<Q', header, 0x38)[0]
    ids_ptr = struct.unpack_from('<Q', header, 0x48)[0]
    roots = game.read(roots_ptr, n_roots * ROOT)
    img_ptrs = struct.unpack('<%dQ' % n_img, game.read(img_ptr, n_img * 8))
    ids = struct.unpack('<%dI' % n_img, game.read(ids_ptr, n_img * 4))
    bind = dict(zip(img_ptrs, ids))
    out = os.path.join(args.out, 'terrain_source', 'live', 'terraingfx_%x' % (struct.unpack_from('<Q', header, 0)[0] & 0x0FFFFFFFFFFFFFFF))
    os.makedirs(os.path.join(out, 'terrain_images'), exist_ok=True)
    open(os.path.join(out, 'header.terraingfx.bin'), 'wb').write(header)
    open(os.path.join(out, 'mapping_root_0010.bin'), 'wb').write(roots)
    packs = [n for n in (args.packs or '').split(',') if n]
    zone_dir = args.zone_dir
    if zone_dir is None:
        import xpak
        zone_dir = xpak.ZONE_DIR
    written, pending = set(), []
    for m, r in enumerate(parse_roots(header, roots)):
        for kind in ('atlas', 'holes', 'colour'):
            ptr = r['images'][kind]
            if ptr in written:
                continue
            written.add(ptr)
            img = read_image(game, ptr)
            fmt, w, h = img['fmt'], img['w'], img['h']
            need = payload_size(w, h, fmt)
            if img['stream_count'] == 0:
                payload = game.read(img['data'], need)
                src = 'resident'
            else:
                got = None
                try:
                    got = streamed_top_level(img, packs, zone_dir)
                except Exception as e:
                    print('    stream decode failed: %s' % e)
                payload, src = (None, 'streamed')
                if got is not None:
                    w, h, payload = got
                    need = payload_size(w, h, fmt)
            if payload is None or len(payload) != need:
                print('  ! mapping %d %s (%s) not captured; stream keys %s' % (m, kind, src, ['%016x' % k for k in img['keys']]))
                pending.append(dict(mapping=m, kind=kind, binding=bind.get(ptr), hash='%x' % img['hash'], dxgi=fmt, width=w, height=h,
                                    stream_keys=['%016x' % k for k in img['keys']]))
                continue
            name = 'binding_%03d_ximage_%x.dds' % (bind.get(ptr, 0), img['hash'])
            open(os.path.join(out, 'terrain_images', name), 'wb').write(dds_header(w, h, fmt) + payload)
            print('mapping %d %-6s -> %s (%dx%d dxgi %d, %s)' % (m, kind, name, w, h, fmt, src))
    if pending:
        import json
        json.dump(pending, open(os.path.join(out, 'terrain_streams_pending.json'), 'w'), indent=1)
    print('wrote', out, '(%d image(s) pending)' % len(pending))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    a = sp.add_parser('offline')
    a.add_argument('folder')
    a.add_argument('--static')
    b = sp.add_parser('live')
    b.add_argument('--out', required=True)
    b.add_argument('--packs', help='comma separated xpak names to search (default: every pack in the zone dir); mp_postship for Nuketown')
    b.add_argument('--zone-dir')
    args = ap.parse_args()
    offline(args) if args.cmd == 'offline' else live(args)


if __name__ == '__main__':
    main()
