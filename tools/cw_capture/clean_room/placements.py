#!/usr/bin/env python3
"Cold War (Steam build 0x6A038464) map placements - clean-room decoder."
import argparse
import json
import math
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)

NAME_MASK = 0x0FFFFFFFFFFFFFFF
DISTRICT_POOL, DISTRICT_SLOT = 0xAB, 96
CLIP_MAP_POOL, DYNMODEL_POOL = 0x18, 0xD1
RECORD = 64
NO_SPLINE = 0xFFFFFFFF

X_QUAT, X_POS, X_SCALE, X_MIN, X_MAX, X_REF, X_RADIUS = 0, 16, 28, 32, 44, 56, 60
R_XMODEL, R_ID, R_SPLINE = 0x10, 0x18, 0x28


def fnv1a64(text):
    h = 0xCBF29CE484222325
    for c in text.lower().encode():
        h = ((h ^ c) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h & NAME_MASK


def load_names(path):
    names = {}
    if path:
        for line in open(path, encoding='utf-8', errors='replace'):
            line = line.strip()
            if line:
                names[fnv1a64(line)] = line
    return names


def model_name(model_hash, names):
    n = names.get(model_hash) if model_hash is not None else None
    return (n, True) if n else ('xmodel_%x' % (model_hash or 0), False)


def decode_records(refs: bytes, xfs: bytes, global_start: int = 0, district: int = 0):
    count = len(xfs) // RECORD
    nrefs = len(refs) // RECORD
    for slot in range(count):
        o = slot * RECORD
        word, radius = struct.unpack_from('<If', xfs, o + X_REF)
        ref_index = word & 0x7FFFFFFF
        out = dict(district=district, slot=slot, record=global_start + slot,
                   quat_xyzw=struct.unpack_from('<4f', xfs, o + X_QUAT),
                   position=struct.unpack_from('<3f', xfs, o + X_POS),
                   scale=struct.unpack_from('<f', xfs, o + X_SCALE)[0],
                   bounds_min=struct.unpack_from('<3f', xfs, o + X_MIN),
                   bounds_max=struct.unpack_from('<3f', xfs, o + X_MAX),
                   radius=radius, ref_index=ref_index, runtime_flag=word >> 31)
        if ref_index < nrefs:
            base = ref_index * RECORD
            out['xmodel_ptr'] = struct.unpack_from('<Q', refs, base + R_XMODEL)[0]
            out['instance_id'] = struct.unpack_from('<I', refs, base + R_ID)[0]
            sp = struct.unpack_from('<I', refs, base + R_SPLINE)[0]
            out['spline_index'] = None if sp == NO_SPLINE else sp
        else:
            out['xmodel_ptr'], out['instance_id'], out['spline_index'] = 0, None, None
        yield out


def quat_to_euler_zyx_deg(x, y, z, w):
    sinp = 2 * (w * y - z * x)
    pitch = math.copysign(90.0, sinp) if abs(sinp) >= 1 else math.degrees(math.asin(sinp))
    roll = math.degrees(math.atan2(2 * (w * x + y * z), 1 - 2 * (x * x + y * y)))
    yaw = math.degrees(math.atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z)))
    return roll, pitch, yaw


def xyz(v):
    return {'X': v[0], 'Y': v[1], 'Z': v[2]}


def json_record(p, names, source='live'):
    h = p.get('xmodel_hash')
    name, resolved = model_name(h, names)
    x, y, z, w = p['quat_xyzw']
    roll, pitch, yaw = quat_to_euler_zyx_deg(x, y, z, w)
    return {
        'Name': name, 'SourceName': name, 'NameResolved': resolved, 'ModelHash': '0x%x' % (h or 0),
        'District': p['district'], 'RecordSlot': p['record'], 'GlobalInstanceId': p['instance_id'],
        'ReferenceIndex': p['ref_index'], 'ReferenceFlagsRaw': p['runtime_flag'] << 31,
        'PlacementSource': source,
        'Position': xyz(p['position']),
        'RotationQuaternion': {'W': w, 'X': x, 'Y': y, 'Z': z},
        'RotationDegrees': {'X': roll, 'Y': pitch, 'Z': yaw},
        'ModelScale': xyz((p['scale'],) * 3),
        'BoundsMin': xyz(p['bounds_min']), 'BoundsMax': xyz(p['bounds_max']), 'BoundingRadius': p['radius'],
        'RequiresSplineDeformation': p['spline_index'] is not None,
        'SplineInstanceIndex': p['spline_index'],
        'StreamingCell': None, 'StreamingCellAnchor': False,
    }


def write_models(run_dir, placements, names):
    os.makedirs(os.path.join(run_dir, 'models'), exist_ok=True)
    rigid = [json_record(p, names) for p in placements if p['spline_index'] is None]
    spline = [json_record(p, names) for p in placements if p['spline_index'] is not None]
    for fname, rows in (('static.json', rigid), ('spline.json', spline)):
        with open(os.path.join(run_dir, 'models', fname), 'w') as f:
            json.dump(rows, f, indent=2)
    return len(rigid), len(spline)


def decode_dynamic(blob, asset_model):
    out = []
    for i in range(len(blob) // 96):
        r = blob[i * 96:(i + 1) * 96]
        asset = struct.unpack_from('<Q', r, 0)[0]
        model = asset_model(asset) if asset else 0
        if not model:
            continue
        out.append(dict(index=i, asset=asset, xmodel_ptr=model, quat_xyzw=struct.unpack_from('<4f', r, 8),
                        position=struct.unpack_from('<3f', r, 0x18), scale=struct.unpack_from('<f', r, 0x2C)[0]))
    return out


def offline(args):
    from gt_json import iter_records
    diag = args.diagnostics
    typed = os.path.join(diag, 'typed')
    placements = []
    start = 0
    d = 0
    while os.path.exists(os.path.join(typed, 'district_%02d_transforms.bin' % d)):
        refs = open(os.path.join(typed, 'district_%02d_references.bin' % d), 'rb').read()
        xfs = open(os.path.join(typed, 'district_%02d_transforms.bin' % d), 'rb').read()
        recs = list(decode_records(refs, xfs, start, d))
        print('district %d: %d records (refs %d), start %d, flagged %d, spline %d, max ref %d'
              % (d, len(recs), len(refs) // 64, start, sum(r['runtime_flag'] for r in recs),
                 sum(r['spline_index'] is not None for r in recs), max(r['ref_index'] for r in recs)))
        placements += recs
        start += len(recs)
        d += 1
    print('total decoded:', len(placements))
    if args.export:
        for p in placements:
            p['xmodel_hash'] = None
        print('exported (rigid, spline):', write_models(args.export, placements, {}))
    if not args.ground_truth:
        return
    gt = args.ground_truth
    by_record = {p['record']: p for p in placements}
    seen, bad_pos, bad_quat, bad_scale, bad_bounds, bad_ref, bad_id, bad_dist = 0, 0, 0, 0, 0, 0, 0, 0
    model_of_ptr = {}
    conflicts = 0
    rigid_records = set()
    for r in iter_records(os.path.join(gt, 'models', 'static.json')):
        p = by_record.get(r['RecordSlot'])
        if not p:
            continue
        rigid_records.add(p['record'])
        seen += 1
        bad_dist += p['district'] != r['District']
        bad_pos += max(abs(a - b) for a, b in zip(p['position'], r['Position'])) > 1e-4
        qw = r['RotationQuaternion']
        bad_quat += max(abs(a - b) for a, b in zip(p['quat_xyzw'], (qw[1], qw[2], qw[3], qw[0]))) > 1e-6
        bad_scale += abs(p['scale'] - r['ModelScale'][0]) > 1e-6
        bad_bounds += max(abs(a - b) for a, b in zip(p['bounds_min'] + p['bounds_max'], r['BoundsMin'] + r['BoundsMax'])) > 1e-3
        bad_ref += p['ref_index'] != r['ReferenceIndex']
        bad_id += p['instance_id'] != r['GlobalInstanceId']
        if p['spline_index'] is not None or r['RequiresSplineDeformation']:
            bad_ref += 1
        prev = model_of_ptr.setdefault(p['xmodel_ptr'], r['Name'])
        if prev != r['Name']:
            conflicts += 1
    print('static.json: matched %d records; district mismatches %d, position %d, quaternion %d, scale %d, bounds %d, ref-index %d, instance-id %d'
          % (seen, bad_dist, bad_pos, bad_quat, bad_scale, bad_bounds, bad_ref, bad_id))
    print('  distinct XModel pointers %d; pointer->name conflicts %d' % (len(model_of_ptr), conflicts))
    sp_seen = sp_bad = sp_idx_bad = 0
    sp_records = set()
    for r in iter_records(os.path.join(gt, 'models', 'spline.json')):
        p = by_record.get(r['RecordSlot'])
        if not p:
            continue
        sp_records.add(p['record'])
        sp_seen += 1
        sp_idx_bad += p['spline_index'] != r['SplineInstanceIndex']
        sp_bad += max(abs(a - b) for a, b in zip(p['bounds_min'] + p['bounds_max'], r['BoundsMin'] + r['BoundsMax'])) > 1e-3
    mine_spline = {p['record'] for p in placements if p['spline_index'] is not None}
    print('spline.json: matched %d (bounds mismatches %d, spline-index mismatches %d); my spline records %d, missing from gt %d, extra in gt %d'
          % (sp_seen, sp_bad, sp_idx_bad, len(mine_spline), len(mine_spline - sp_records), len(sp_records - mine_spline)))
    print('records in neither file: %d' % len([p for p in placements if p['record'] not in rigid_records and p['record'] not in sp_records]))
    dyn_offline(args, gt)


def dyn_offline(args, gt):
    base = os.path.join(args.diagnostics, 'non_static')
    f = os.path.join(base, 'dynamic_models', 'dynamic_entities_0.bin')
    if not os.path.exists(f):
        return
    ev = json.load(open(os.path.join(base, 'dynamic_models', 'evidence.json')))
    rec_base = int(ev['reads'][2]['address'], 16)
    blob = open(f, 'rb').read()
    dm = os.path.join(base, 'dynmodel')
    pool = open(os.path.join(dm, 'pool_headers.bin'), 'rb').read()
    pool_base = int(json.load(open(os.path.join(dm, 'evidence.json')))['reads'][1]['address'], 16)

    def asset_model(ptr):
        off = ptr - pool_base
        if 0 <= off < len(pool):
            return struct.unpack_from('<Q', pool, off + 0xC8)[0]
        return 0
    got = decode_dynamic(blob, asset_model)
    want = {int(x['RecordAddress'], 16): x for x in json.load(open(os.path.join(gt, 'models', 'dynamic.json')))}
    bad = 0
    for g in got:
        x = want.get(rec_base + g['index'] * 96)
        if not x:
            bad += 1
            continue
        P, Q = x['Position'], x['RotationQuaternion']
        bad += max(abs(g['position'][0] - P['X']), abs(g['position'][1] - P['Y']), abs(g['position'][2] - P['Z'])) > 1e-4
        bad += max(abs(a - b) for a, b in zip(g['quat_xyzw'], (Q['X'], Q['Y'], Q['Z'], Q['W']))) > 1e-6
        bad += abs(g['scale'] - x['ModelScale']['X']) > 1e-6
    print('dynamic.json: decoded %d (ground truth %d), mismatches %d' % (len(got), len(want), bad))


def live(args):
    from cw_mem import Game
    game = Game()
    names = load_names(args.names)
    pool = game.pool(DISTRICT_POOL)
    if not pool or pool['item_size'] != DISTRICT_SLOT:
        raise SystemExit('district pool descriptor not where expected: %s' % pool)
    slots = list(game.live_slots(pool))
    if not slots:
        raise SystemExit('no district asset loaded (load into the map first)')
    run = os.path.join(args.out, 'black_ops_cw', 'placements', 'run_01')
    raw = os.path.join(run, 'diagnostics', 'typed')
    os.makedirs(raw, exist_ok=True)
    slot = slots[0][1]
    head = game.read(slot, 96)
    gfx_map = struct.unpack_from('<Q', head, 8)[0]
    n_districts = struct.unpack_from('<I', head, 0x40)[0]
    table = struct.unpack_from('<Q', head, 0x48)[0]
    print('district asset @0x%X -> gfx_map 0x%X, %d districts, table 0x%X' % (slot, gfx_map, n_districts, table))
    rows, start = [], 0
    hashes = {}
    for d in range(n_districts):
        rec = game.read(table + d * 136, 136)
        desc = game.read(struct.unpack_from('<Q', rec, 0x68)[0], 56)
        payload = struct.unpack_from('<Q', desc, 0x20)[0]
        size = struct.unpack_from('<I', desc, 0x30)[0]
        pay = game.read(payload, 0x120)
        gstart, count = struct.unpack_from('<II', pay, 0x108)
        refs_p, xfs_p = struct.unpack_from('<QQ', pay, 0x110)
        refs = game.read(refs_p, count * RECORD)
        xfs = game.read(xfs_p, count * RECORD)
        ok = refs is not None and xfs is not None and gstart == start and refs_p + count * RECORD == xfs_p
        print('  district %d: payload 0x%X (%d B) start %d count %d refs 0x%X xforms 0x%X %s'
              % (d, payload, size, gstart, count, refs_p, xfs_p, 'OK' if ok else 'LAYOUT MISMATCH'))
        if not ok:
            raise SystemExit('district layout does not match the documented one')
        recs = list(decode_records(refs, xfs, gstart, d))
        for r in recs:
            p = r['xmodel_ptr']
            if p not in hashes:
                v = game.u64(p) if p else None
                hashes[p] = None if v is None else v & NAME_MASK
            r['xmodel_hash'] = hashes[p]
        rows += recs
        start += count
        open(os.path.join(raw, 'district_%02d_references.bin' % d), 'wb').write(refs)
        open(os.path.join(raw, 'district_%02d_transforms.bin' % d), 'wb').write(xfs)
    rigid, spline = write_models(run, rows, names)
    unresolved = sum(1 for h in set(hashes.values()) if h not in names)
    print('wrote static.json (%d rigid) and spline.json (%d); %d models, %d without a name (xmodel_<hash>)' % (rigid, spline, len(hashes), unresolved))

    cp = game.pool(CLIP_MAP_POOL)
    cslots = list(game.live_slots(cp)) if cp else []
    if cslots:
        cm = cslots[0][1]
        cnt, ptr = struct.unpack('<H', game.read(cm + 0x58, 2))[0], struct.unpack('<Q', game.read(cm + 0x60, 8))[0]
        blob = game.read(ptr, cnt * 96) if cnt and ptr else b''
        cache = {}

        def asset_model(a):
            if a not in cache:
                cache[a] = game.u64(a + 0xC8) or 0
            return cache[a]
        dyn = decode_dynamic(blob or b'', asset_model)
        rows_d = []
        for g in dyn:
            h = (game.u64(g['xmodel_ptr']) or 0) & NAME_MASK
            name, resolved = model_name(h, names)
            x, y, z, w = g['quat_xyzw']
            roll, pitch, yaw = quat_to_euler_zyx_deg(x, y, z, w)
            rows_d.append({'Name': name, 'NameResolved': resolved, 'ModelHash': '0x%x' % h, 'DynamicEntityIndex': g['index'],
                           'Position': xyz(g['position']), 'RotationQuaternion': {'W': w, 'X': x, 'Y': y, 'Z': z},
                           'RotationDegrees': {'X': roll, 'Y': pitch, 'Z': yaw}, 'ModelScale': xyz((g['scale'],) * 3),
                           'PlacementSource': 'clip_map_dynamic_entity'})
        with open(os.path.join(run, 'models', 'dynamic.json'), 'w') as f:
            json.dump(rows_d, f, indent=2)
        print('dynamic models: %d of %d records carry a model' % (len(rows_d), cnt))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    a = sp.add_parser('offline')
    a.add_argument('diagnostics')
    a.add_argument('--ground-truth')
    a.add_argument('--export')
    b = sp.add_parser('live')
    b.add_argument('--out', required=True)
    b.add_argument('--names')
    args = ap.parse_args()
    offline(args) if args.cmd == 'offline' else live(args)


if __name__ == '__main__':
    main()
