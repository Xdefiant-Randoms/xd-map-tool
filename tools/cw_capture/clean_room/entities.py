#!/usr/bin/env python3
"Cold War entity list (\"entitylist\" asset, pool 0x8E) -> script-placed model placements."
import argparse
import json
import math
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)

ENTITYLIST_POOL = 0x8E
NAME_MASK = 0x0FFFFFFFFFFFFFFF
T_STRING, T_VECTOR, T_HASH, T_FLOAT, T_INT = 2, 3, 4, 5, 6


def fnv1a64(text):
    h = 0xCBF29CE484222325
    for c in text.lower().encode():
        h = ((h ^ c) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h & NAME_MASK


def angles_to_quat(pitch, yaw, roll):
    cp, sp = math.cos(math.radians(pitch) / 2), math.sin(math.radians(pitch) / 2)
    cy, sy = math.cos(math.radians(yaw) / 2), math.sin(math.radians(yaw) / 2)
    cr, sr = math.cos(math.radians(roll) / 2), math.sin(math.radians(roll) / 2)
    return (sr * cp * cy - cr * sp * sy,
            cr * sp * cy + sr * cp * sy,
            cr * cp * sy - sr * sp * cy,
            cr * cp * cy + sr * sp * sy)


class Memory:

    def read(self, addr, n):
        raise NotImplementedError

    def cstr(self, addr, limit=512):
        b = self.read(addr, limit)
        if b is None:
            return None
        end = b.find(b'\0')
        return b[:end if end >= 0 else limit].decode('latin1')


def parse_entity(mem, rec_bytes, index):
    count = struct.unpack_from('<I', rec_bytes, 0)[0]
    props_ptr = struct.unpack_from('<Q', rec_bytes, 8)[0]
    ent = {'index': index, 'id': struct.unpack_from('<I', rec_bytes, 0x14)[0],
           'origin': struct.unpack_from('<3f', rec_bytes, 0x18), 'angles': struct.unpack_from('<3f', rec_bytes, 0x24), 'props': {}}
    blob = mem.read(props_ptr, count * 32) if count else b''
    if blob is None:
        return ent
    for i in range(count):
        key_ptr, = struct.unpack_from('<Q', blob, i * 32)
        tag = struct.unpack_from('<I', blob, i * 32 + 0x18)[0]
        key = mem.cstr(key_ptr, 128)
        value = blob[i * 32 + 8:i * 32 + 24]
        kind = tag & 0xFFFF
        if kind == T_STRING:
            v = mem.cstr(struct.unpack_from('<Q', value, 0)[0])
        elif kind == T_VECTOR:
            v = struct.unpack_from('<3f', value, 0)
        elif kind == T_HASH:
            v = struct.unpack_from('<Q', value, 0)[0]
        elif kind == T_FLOAT:
            v = struct.unpack_from('<f', value, 0)[0]
        elif kind == T_INT:
            v = struct.unpack_from('<i', value, 0)[0]
        else:
            v = value.hex()
        ent['props'][key] = (kind, v)
    return ent


def model_placements(entities, names=None):
    out = []
    for e in entities:
        m = e['props'].get('model')
        if not m or m[0] != T_HASH:
            continue
        h = m[1] & NAME_MASK
        name = (names or {}).get(h) or 'xmodel_%x' % h
        scale = e['props'].get('modelscale', (T_FLOAT, 1.0))[1]
        pitch, yaw, roll = e['angles']
        out.append({
            'ClassName': e['props'].get('classname', (T_STRING, None))[1],
            'EntityIndex': e['index'], 'ModelHash': '0x%x' % h, 'Name': name, 'NameResolved': bool(names and h in names),
            'Position': dict(zip('XYZ', e['origin'])),
            'SourceAngles': {'X': pitch, 'Y': yaw, 'Z': roll},
            'RotationDegrees': {'X': roll, 'Y': pitch, 'Z': yaw},
            'RotationQuaternion': dict(zip('XYZW', angles_to_quat(pitch, yaw, roll))),
            'ModelScale': {'X': scale, 'Y': scale, 'Z': scale},
            'ScaleSource': 'entity_property' if 'modelscale' in e['props'] else 'default_one',
            'PlacementSource': 'authored_entity_record',
        })
    return out


def class_files(entities, map_hash):
    out = {}
    for e in entities:
        cls = e['props'].get('classname', (T_STRING, None))[1]
        if not cls:
            continue
        props = {}
        for k, (kind, v) in e['props'].items():
            props[k] = list(v) if kind == T_VECTOR else ('0x%X' % v if kind == T_HASH else v)
        out.setdefault(cls, []).append({
            'ClassName': cls, 'EntityId': '0x%X:entitylist:%d' % (map_hash, e['index']), 'index': e['index'],
            'Position': dict(zip('XYZ', e['origin'])), 'SourceAngles': dict(zip('XYZ', e['angles'])), 'Properties': props})
    return out


def write_run(run_dir, entities, map_hash, names=None):
    import os as _os
    _os.makedirs(_os.path.join(run_dir, 'models'), exist_ok=True)
    folder = _os.path.join(run_dir, 'entities', 'entitylist')
    _os.makedirs(folder, exist_ok=True)
    placements = model_placements(entities, names)
    json.dump(placements, open(_os.path.join(run_dir, 'models', 'non_static.json'), 'w'), indent=2)
    classes = class_files(entities, map_hash)
    for cls, rows in classes.items():
        json.dump(rows, open(_os.path.join(folder, 'class_%s.json' % cls), 'w'), indent=2)
    return len(placements), {c: len(r) for c, r in classes.items()}

class SavedMemory(Memory):

    def __init__(self, folder):
        ev = json.load(open(os.path.join(folder, 'evidence.json')))
        self.blob = open(os.path.join(folder, 'small_records.bin'), 'rb').read()
        self.storage = ev['storage']
        self.by_addr = {}
        for read in ev['reads']:
            f = read.get('file')
            if f in self.storage and read['read_bytes']:
                self.by_addr[int(read['address'], 16)] = (self.storage[f]['offset'], self.storage[f]['bytes'])
        self.records = open(os.path.join(folder, 'typed', 'entity_records.bin'), 'rb').read()

    def read(self, addr, n):
        hit = self.by_addr.get(addr)
        if hit is None:
            for base, (off, size) in self.by_addr.items():
                if base <= addr < base + size:
                    return self.blob[off + addr - base: off + min(size, addr - base + n)]
            return None
        off, size = hit
        return self.blob[off:off + min(size, n)]


def offline(args):
    mem = SavedMemory(args.folder)
    count = len(mem.records) // 48
    ents = [parse_entity(mem, mem.records[i * 48:(i + 1) * 48], i) for i in range(count)]
    got = model_placements(ents)
    print('entities decoded:', count, ' with a model hash:', len(got))
    unresolved_props = sum(1 for e in ents for k, v in e['props'].items() if v[1] is None)
    print('properties whose text could not be read from the saved blobs:', unresolved_props)
    if args.compare:
        gt = json.load(open(args.compare))
        by_idx = {int(x['SourceEntityId'].split(':')[-1]): x for x in gt}
        mism = {'hash': 0, 'pos': 0, 'angles': 0, 'scale': 0, 'quat': 0}
        seen = 0
        for p in got:
            x = by_idx.get(p['EntityIndex'])
            if not x:
                print('not in ground truth:', p['EntityIndex'])
                continue
            seen += 1
            mism['hash'] += int(p['ModelHash'], 16) != int(x['ModelHash'], 16)
            mism['pos'] += max(abs(p['Position'][k] - x['Position'][k]) for k in 'XYZ') > 1e-4
            mism['angles'] += max(abs(p['SourceAngles'][k] - x['SourceAngles'][k]) for k in 'XYZ') > 1e-4
            mism['scale'] += abs(p['ModelScale']['X'] - x['ModelScale']['X']) > 1e-6
            a = [p['RotationQuaternion'][k] for k in 'XYZW']
            b = [x['RotationQuaternion'][k] for k in 'XYZW']
            d = abs(sum(u * v for u, v in zip(a, b)))
            mism['quat'] += d < 1 - 1e-7
            if x['NameResolved'] and fnv1a64(x['Name']) != int(x['ModelHash'], 16):
                print('name hash mismatch', x['Name'])
        print('compared', seen, 'of', len(gt), 'ground-truth rows; mismatches', mism)
    if args.compare_classes:
        import glob
        classes = class_files(ents, 0x4E4B4665632B5BE)
        bad = 0
        total = 0
        for f in glob.glob(os.path.join(args.compare_classes, 'class_*.json')):
            cls = os.path.basename(f)[6:-5]
            gt = json.load(open(f))
            mine = {r['index']: r for r in classes.get(cls, [])}
            total += len(gt)
            if len(mine) != len(gt):
                print('class', cls, 'count', len(mine), 'vs', len(gt))
                bad += 1
            for x in gt:
                m = mine.get(x['index'])
                if not m or max(abs(m['Position'][k] - x['Position'][k]) for k in 'XYZ') > 1e-4                         or max(abs(m['SourceAngles'][k] - x['SourceAngles'][k]) for k in 'XYZ') > 1e-4:
                    bad += 1
        print('class files: %d classes in ground truth (excluding triggers), %d rows, %d mismatches' % (len(glob.glob(os.path.join(args.compare_classes, 'class_*.json'))), total, bad))


class LiveMemory(Memory):
    def __init__(self, game):
        self.game = game

    def read(self, addr, n):
        b = self.game.read(addr, n)
        if b is None and n > 64:
            b = self.game.read(addr, 64)
        return b


def live(args):
    from cw_mem import Game
    game = Game()
    pool = game.pool(ENTITYLIST_POOL)
    if not pool or pool['item_size'] != 24:
        raise SystemExit('entitylist pool descriptor not where expected: %s' % pool)
    slots = list(game.live_slots(pool))
    if not slots:
        raise SystemExit('no entitylist asset loaded')
    head = game.read(slots[0][1], 24)
    count = struct.unpack_from('<I', head, 8)[0]
    recs_ptr = struct.unpack_from('<Q', head, 0x10)[0]
    recs = game.read(recs_ptr, count * 48)
    mem = LiveMemory(game)
    ents = [parse_entity(mem, recs[i * 48:(i + 1) * 48], i) for i in range(count)]
    map_hash = struct.unpack_from('<Q', head, 0)[0] & NAME_MASK
    run = os.path.join(args.out, 'black_ops_cw', 'placements', 'run_01')
    os.makedirs(os.path.join(run, 'diagnostics', 'non_static', 'entitylist', 'typed'), exist_ok=True)
    open(os.path.join(run, 'diagnostics', 'non_static', 'entitylist', 'typed', 'entity_records.bin'), 'wb').write(recs)
    names = {}
    if args.names:
        from placements import load_names
        names = load_names(args.names)
    n, classes = write_run(run, ents, map_hash, names)
    print('entities %d, model placements %d, classes %d -> %s' % (count, n, len(classes), run))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    a = sp.add_parser('offline')
    a.add_argument('folder')
    a.add_argument('--compare')
    a.add_argument('--compare-classes')
    b = sp.add_parser('live')
    b.add_argument('--out', required=True)
    b.add_argument('--names')
    args = ap.parse_args()
    offline(args) if args.cmd == 'offline' else live(args)


if __name__ == '__main__':
    main()
