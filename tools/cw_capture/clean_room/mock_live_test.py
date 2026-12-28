#!/usr/bin/env python3
import glob
import json
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)

import cw_mem

EXPORT = 'E:/Tools/Tools/Greyhound-kxboo/exports/nuketown84'
RUN = EXPORT + '/black_ops_cw/placements/run_01'
SPL = EXPORT + '/splines/black_ops_cw/xrawfiles/cw_pool_01B_167112765'
TERR = glob.glob(EXPORT + '/terrain_source/black_ops_cw/dev_tools/terrain_sources/terraingfx_4e4b4665632b5be/*/_source/capture')[0]
BASE = 0x7FF710230000


class MockGame(cw_mem.Game):
    segments = []

    def __init__(self):
        self.pid, self.exe = 1, 'BlackOpsColdWar.exe'
        self.base, self.size = BASE, 533062144
        self.handle = None

    def read(self, address, size):
        for a, b in MockGame.segments:
            if a <= address and address + size <= a + len(b):
                return b[address - a:address - a + size]
        return None


def add(address, blob):
    MockGame.segments.append((address, bytes(blob)))


def add_evidence(folder, skip_prefixes=()):
    ev = json.load(open(os.path.join(folder, 'evidence.json')))
    small_path = os.path.join(folder, 'small_records.bin')
    small = open(small_path, 'rb').read() if os.path.exists(small_path) else b''
    n = 0
    for r in ev['reads']:
        f = r.get('file')
        if not f or not r['read_bytes'] or f.startswith(skip_prefixes):
            continue
        blob = None
        if f in ev.get('storage', {}):
            s = ev['storage'][f]
            blob = small[s['offset']:s['offset'] + s['bytes']]
        elif os.path.exists(os.path.join(folder, f)):
            blob = open(os.path.join(folder, f), 'rb').read()
        if blob:
            add(int(r['address'], 16), blob[:r['read_bytes']])
            n += 1
    return n


def compare_json(a, b, keys):
    bad = 0
    for x, y in zip(a, b):
        for k in keys:
            if isinstance(y[k], dict):
                bad += max(abs(x[k][c] - y[k][c]) for c in y[k]) > 1e-4
            elif isinstance(y[k], float):
                bad += abs(x[k] - y[k]) > 1e-4
            else:
                bad += x[k] != y[k]
    return bad


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    cw_mem.Game = MockGame
    import placements, entities, splines, terrain

    class A:
        pass

    n = add_evidence(RUN + '/diagnostics')
    n += add_evidence(RUN + '/diagnostics/non_static/dynamic_models')
    add(BASE + 0x123E2E70 + 0xAB * 32, open(RUN + '/diagnostics/district_pool.bin', 'rb').read())
    add(BASE + 0x123E2E70 + 0x18 * 32, open(RUN + '/diagnostics/non_static/dynamic_models/pool_descriptor.bin', 'rb').read())
    add(BASE + 0x123E2E70 + 0xD1 * 32, open(RUN + '/diagnostics/non_static/dynmodel/pool_descriptor.bin', 'rb').read())
    n += add_evidence(RUN + '/diagnostics/non_static/dynmodel', skip_prefixes=('models/', 'physics/'))
    dm = json.load(open(RUN + '/diagnostics/non_static/dynmodel/evidence.json'))
    sm = open(RUN + '/diagnostics/non_static/dynmodel/small_records.bin', 'rb').read()
    for k, v in dm['storage'].items():
        if k.startswith('models/'):
            add(int(os.path.basename(k)[:-4]), sm[v['offset']:v['offset'] + 8])
    a = A(); a.out = out; a.names = None
    placements.live(a)
    mine = out + '/black_ops_cw/placements/run_01/models/'
    from gt_json import iter_records
    bad = 0
    cnt = 0
    gt = {r['RecordSlot']: r for r in iter_records(RUN + '/models/static.json')}
    for r in iter_records(mine + 'static.json'):
        g = gt.get(r['RecordSlot'])
        cnt += 1
        if not g or max(abs(p - q) for p, q in zip(r['Position'], g['Position'])) > 1e-4 or max(abs(p - q) for p, q in zip(r['RotationQuaternion'], g['RotationQuaternion'])) > 1e-6:
            bad += 1
    print('MOCK static.json: %d rows, %d mismatches vs ground truth' % (cnt, bad))
    dyn = json.load(open(mine + 'dynamic.json'))
    print('MOCK dynamic.json rows:', len(dyn), '(ground truth 171)')

    MockGame.segments = [s for s in MockGame.segments if s[0] < 0x7FF000000000 or True]
    add_evidence(RUN + '/diagnostics/non_static/entitylist')
    add(BASE + 0x123E2E70 + 0x8E * 32, open(RUN + '/diagnostics/non_static/entitylist/pool_descriptor.bin', 'rb').read())
    a = A(); a.out = out; a.names = None
    entities.live(a)
    mine_ns = json.load(open(mine + 'non_static.json'))
    gt_ns = json.load(open(RUN + '/models/non_static.json'))
    by = {x['EntityIndex']: x for x in mine_ns}
    bad = 0
    for g in gt_ns:
        m = by.get(int(g['SourceEntityId'].split(':')[-1]))
        if not m or int(m['ModelHash'], 16) != int(g['ModelHash'], 16) or max(abs(m['Position'][c] - g['Position'][c]) for c in 'XYZ') > 1e-4:
            bad += 1
    print('MOCK non_static.json: %d rows (gt %d), %d mismatches' % (len(mine_ns), len(gt_ns), bad))
    classes = glob.glob(out + '/black_ops_cw/placements/run_01/entities/entitylist/class_*.json')
    print('MOCK entity class files:', len(classes))

    MockGame.segments = []
    add_evidence(SPL)
    add(BASE + 0x123E2E70 + 0x1B * 32, open(SPL + '/descriptor_start.bin', 'rb').read())
    a = A(); a.out = out + '/splines_out'
    splines.live(a)
    mine_sp = json.load(open(out + '/splines_out/splined_models.json'))
    gt_sp = json.load(open(SPL + '/splined_models.json'))
    print('MOCK splines mismatches:', splines.compare(mine_sp, gt_sp))

    MockGame.segments = []
    tdoc = json.load(open(TERR + '/terraingfx.json'))
    add(BASE + 0x123E2E70, open(TERR + '/research/pool_descriptors_start.bin', 'rb').read())
    add(int(tdoc['asset_pointer'], 16), open(TERR + '/header.terraingfx.bin', 'rb').read() + bytes(296))
    add(0x2301C2A8310, open(TERR + '/mapping_root_0010.bin', 'rb').read())
    add(0x2301C6FBEA8, open(TERR + '/array_0038_u64.bin', 'rb').read())
    add(0x2301C6FC128, open(TERR + '/array_0048_u32.bin', 'rb').read())
    for b in tdoc['image_bindings']:
        if 'dds_file' not in b or 'header_file' not in b:
            continue
        hf = os.path.join(TERR, b['header_file'].replace('\\', '/'))
        df = os.path.join(TERR, b['dds_file'].replace('\\', '/'))
        if not (os.path.exists(hf) and os.path.exists(df)):
            continue
        head = bytearray(open(hf, 'rb').read())
        dds = open(df, 'rb').read()
        payload = dds[148:] if dds[84:88] == b'DX10' else dds[128:]
        add(int(b['image_pointer'], 16), head)
        if head[0xB8] == 0:
            add(int(b['loaded_mip_pointer'], 16), payload)
        else:
            mf = os.path.join(TERR, b['mip_table_file'].replace('\\', '/'))
            add(int(b['mip_table_pointer'], 16), open(mf, 'rb').read())
    a = A(); a.out = out; a.packs = 'mp_postship'; a.zone_dir = None
    terrain.live(a)
    produced = glob.glob(out + '/terrain_source/live/*/terrain_images/*.dds')
    same = 0
    for p in produced:
        g = os.path.join(TERR, 'terrain_images', os.path.basename(p))
        if os.path.exists(g) and open(g, 'rb').read() == open(p, 'rb').read():
            same += 1
        else:
            print('  differs or missing in ground truth:', os.path.basename(p))
    print('MOCK terrain: %d DDS written, %d byte-identical to the earlier tool\'s files' % (len(produced), same))


if __name__ == '__main__':
    main()
