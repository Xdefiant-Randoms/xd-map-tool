#!/usr/bin/env python3
import json
import os
import re
import struct
import sys

ROOT = r'E:\Tools\Tools\Greyhound-kxboo\exports'
if '--export' in sys.argv:
    ROOT = sys.argv[sys.argv.index('--export') + 1]


def fnv60(name):
    h = 0xCBF29CE484222325
    for c in name.lower().encode():
        h = ((h ^ c) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h & 0x0FFFFFFFFFFFFFFF


def main():
    v2 = os.path.join(ROOT, 'nuketown84_v2')
    tdir = os.path.join(v2, 'terrain_source', 'live', 'terraingfx_4e4b4665632b5be')
    bound = {}
    for sub in ('terrain_layers', 'terrain_images'):
        for f in os.listdir(os.path.join(tdir, sub)):
            m = re.match(r'binding_(\d+)_ximage_([0-9a-f]+)\.', f)
            if m:
                bound[int(m.group(2), 16)] = int(m.group(1))
    names = []
    for k, v in json.load(open(os.path.join(ROOT, 'nuketown84', 'images_list.json'))).items():
        if isinstance(v, list):
            names += [x['name'] for x in v if isinstance(x, dict) and 'name' in x]
    by_hash = {fnv60(n): n for n in names}
    pool = open(os.path.join(ROOT, 'nuketown84', 'lighting', 'image_pool_0x10.bin'), 'rb').read()
    base = 0x29BE26BD8C0
    layouts = json.load(open(os.path.join(v2, 'tints', 'techset_report.json')))
    rows = []
    with open(os.path.join(v2, 'tints', 'materials.jsonl')) as f:
        for ln in f:
            r = json.loads(ln)
            refs = r.get('references') or []
            hits = []
            for ref in refs:
                o = int(ref['ptr'], 16) - base
                if 0 <= o < len(pool):
                    h = struct.unpack_from('<Q', pool, o)[0] & 0x0FFFFFFFFFFFFFFF
                    if h in bound and bound[h] not in (207, 239):
                        hits.append((ref['word'], bound[h], by_hash.get(h, '%x' % h)))
            if hits:
                rows.append((r, hits))
    key = lambda h: min(b for _, b, _ in h[1])
    for r, hits in sorted(rows, key=key):
        ts = r['techset_hash'][2:].lower()
        lay = next((v for k, v in layouts.items() if k.lstrip('0') == ts.lstrip('0')), None)
        words = [int(w, 16) for w in r.get('words', [])]
        print('%s  techset %s  bindings %s' % (r['name'], r['techset_hash'], sorted(b for _, b, _ in hits)))
        for w, b, n in sorted(hits):
            member = next((m for m, (t, off) in (lay or {}).get('members', {}).items() if off == 4 * w), '?')
            print('    word %2d  %-22s binding %3d  %s' % (w, member, b, n))
        if lay:
            for m, (t, off) in lay['members'].items():
                w = off // 4
                if t == 'float3' and w + 2 < len(words):
                    print('    %-26s %s' % (m, tuple(round(struct.unpack('<f', struct.pack('<I', words[w + i]))[0], 4) for i in range(3))))
                elif t == 'float2' and w + 1 < len(words):
                    print('    %-26s %s' % (m, tuple(round(struct.unpack('<f', struct.pack('<I', words[w + i]))[0], 4) for i in range(2))))
                elif t == 'float' and w < len(words):
                    print('    %-26s %s' % (m, round(struct.unpack('<f', struct.pack('<I', words[w]))[0], 4)))


if __name__ == '__main__':
    main()
