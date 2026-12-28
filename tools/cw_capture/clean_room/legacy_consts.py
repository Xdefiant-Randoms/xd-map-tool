#!/usr/bin/env python3
"Per-material constants of Cold War (T9) legacy (non-bindless) materials. Own code; spec: docs/cw_clean_room/legacy_constants.md."
import argparse
import json
import math
import os
import re
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..'))

DXC = r'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\dxc.exe'
SHADERS = r'E:\Tools\Tools\Greyhound-kxboo\exports\nuketown84_v3\tints\live_unreadable\shaders'
UNREADABLE = r'E:\Tools\Tools\Greyhound-kxboo\exports\nuketown84_v3\tints\live_unreadable\unreadable.jsonl'
CACHE_DIR = os.path.join(tempfile.gettempdir(), 'cw_legacy_consts')
MASK60 = 0x0FFFFFFFFFFFFFFF
MATERIAL_POOL = 0x0A
PASS_SLOT0 = 0xA8
PASS_ORDER = (6, 7, 3, 5, 4)

GLASS = ('0x1a72888b0c351c8 0x20449a970f68f1f 0x2044aa970f690d2 0x2044ba970f69285 0x2cad7e78659719e 0x2e72ef1ea6e1ec9 '
         '0x3115dc7351ad6ca 0x3737c62bb1ed446 0x43ce62a04dbaa98 0x5236671ec461e0e 0x5f9b2619fb2f5ad 0x6797e6cf5dc27db '
         '0x713165a331a5d42 0x71ec04e28fd94c2 0x8c248ef878c13d2 0x8db5091578f0975 0x977d8d8716037de 0x9d67d7462d88891 '
         '0x9e13607e428ad98 0x9e13707e428af4b 0x9e13907e428b2b1 0x9e13c07e428b7ca 0xa0db09ca9b8613d 0xa4d510b423c5d77 '
         '0xadc053708217558 0xc148782f87bbab0 0xc927eca7b5e6a4b 0xcc7e95e9d983057 0xd1e1dfd11648d5d 0xd6f0602d1792163 '
         '0xd79e4367379e029 0xe3ef9e3805c6dda 0xe440457d9794cbd 0xe5aea3ba6b1e049 0xe88cf693f1c9b2a 0xeb014bb7aa6a9f2').split()

SEED_NAMES = ('colorSampler normalSampler specColorSampler aoSampler revealSampler mixSampler flickerSampler pointSampler linearSampler bilinearClamp '
              'bilinearWrap bilinearSampler floodSampler flowSampler detailSampler emissiveSampler tintMaskSampler').split()

u64 = lambda b, o: struct.unpack_from('<Q', b, o)[0]
u32 = lambda b, o: struct.unpack_from('<I', b, o)[0]
u16 = lambda b, o: struct.unpack_from('<H', b, o)[0]


def name_hash(name):
    h = 0
    for c in name.lower().encode():
        h = ((h * 33) & 0xFFFFFFFF) ^ c
    return h


_layouts = {}
_dirty = [0]


def _cache_path():
    os.makedirs(CACHE_DIR, exist_ok=True)
    return os.path.join(CACHE_DIR, 'layouts_v2.json')


def _load_cache():
    p = _cache_path()
    if os.path.exists(p):
        _layouts.update(json.load(open(p)))


def _save_cache():
    json.dump(_layouts, open(_cache_path(), 'w'))
    _dirty[0] = 0


def flush():
    if _dirty[0]:
        _save_cache()


def _used_offsets(txt, cb_id):
    handles = {int(m.group(1)) for m in re.finditer(r'%(\d+) = call %dx\.types\.Handle @dx\.op\.createHandle\(i32 57, i8 2, i32 ' + str(cb_id) + ',', txt)}
    loads = {}
    for m in re.finditer(r'%(\d+) = call %dx\.types\.CBufRet\.\w+ @dx\.op\.cbufferLoadLegacy\.\w+\(i32 59, %dx\.types\.Handle %(\d+), i32 (\d+)\)', txt):
        if int(m.group(2)) in handles:
            loads[int(m.group(1))] = int(m.group(3))
    used = set()
    for m in re.finditer(r'extractvalue %dx\.types\.CBufRet\.\w+ %(\d+), (\d)', txt):
        reg = loads.get(int(m.group(1)))
        if reg is not None:
            used.add(reg * 16 + 4 * int(m.group(2)))
    return used


def layout(techset, p, shaders=SHADERS):
    if not _layouts:
        _load_cache()
    ts = techset[2:] if techset.startswith('0x') else techset
    ts = ts.rjust(16, '0')
    key = '%s_p%d' % (ts, p)
    if key in _layouts:
        return _layouts[key]
    fn = os.path.join(shaders, '%s_p%d_s3.dxil' % (ts, p))
    if not os.path.exists(fn):
        return None
    txt = subprocess.run([DXC, '-dumpbin', fn], capture_output=True).stdout.decode('latin1').replace('\r\n', '\n')
    res = dict(members=[], size=None, bindless='BindlessCBuffer' in txt)
    m = re.search(r'; cbuffer \$Globals\n;\s*\{\n(.*?)\n; \}', txt, re.S)
    if m:
        body = m.group(1)
        cb = re.search(r';\s+\$Globals\s+cbuffer\s+\S+\s+\S+\s+CB(\d+)\s', txt)
        used = _used_offsets(txt, int(cb.group(1))) if cb else set()
        for t, n, arr, o in re.findall(r';\s+([A-Za-z0-9_ ]+?)\s+(\w+)(\[\d+\])?;\s+; Offset:\s+(\d+)', body):
            o = int(o)
            res['members'].append([n + (arr or ''), t.strip(), o, any(u in used for u in range(o, o + 16))])
        ms = re.search(r'\} \$Globals;\s+; Offset:\s+\d+ Size:\s+(\d+)', body)
        res['size'] = int(ms.group(1)) if ms else None
    _layouts[key] = res
    _dirty[0] += 1
    if _dirty[0] >= 100:
        _save_cache()
    return res


def _f(seg, o):
    return struct.unpack_from('<f', seg, o)[0]


def _g(x):
    return float('%.9g' % x) if math.isfinite(x) else x


def decode_member(seg, name, typ, off):
    t = typ.replace('row_major', '').replace('column_major', '').strip()
    arr = re.search(r'\[(\d+)\]$', name)
    if arr:
        return [decode_member(seg, name[:arr.start()], typ, off + 16 * i) for i in range(int(arr.group(1)))]
    m = re.fullmatch(r'(float|uint|int|bool)(\d)?(?:x(\d))?', t)
    if not m or off + 4 > len(seg):
        return None
    base, n, rows = m.group(1), int(m.group(2) or 1), int(m.group(3) or 1)
    cnt = min(n * rows, (len(seg) - off) // 4)
    raw = [u32(seg, off + 4 * i) for i in range(cnt)]
    if base == 'bool':
        vals = [x != 0 for x in raw]
    elif base == 'uint':
        vals = raw
    elif base == 'int':
        vals = [struct.unpack('<i', struct.pack('<I', x))[0] for x in raw]
    else:
        vals = [_g(_f(seg, off + 4 * i)) for i in range(cnt)]
    return vals[0] if len(vals) == 1 else vals


def decode_record(rec, shaders=SHADERS):
    out = {}
    if not rec.get('p88') or not rec.get('techset_hash'):
        return out
    region = bytes.fromhex(rec['p88'])
    for slot, off, size in rec['nodes']:
        p = (slot - PASS_SLOT0) // 8
        L = layout(rec['techset_hash'], p, shaders)
        if not L or not L['members'] or off + size > len(region):
            continue
        seg = region[off:off + size]
        mem, used = {}, []
        for n, t, o, u in L['members']:
            mem[n] = decode_member(seg, n, t, o)
            if u:
                used.append(n)
        out[p] = dict(page=[off, size], members=mem, used=used)
    return out


def merge_passes(passes):
    merged, conflicts, seen_used = {}, [], {}
    for p in PASS_ORDER:
        pd = passes.get(p)
        if not pd:
            continue
        for n, v in pd['members'].items():
            u = n in pd['used']
            if n not in merged or (u and not seen_used[n]):
                merged[n], seen_used[n] = v, u
            elif u and seen_used[n] and merged[n] != v:
                conflicts.append((n, p))
    return merged, conflicts


def glass_opacity(members, scriptvector0x=0.0):
    if 'tintAmount' not in members:
        return None
    return min(1.0, max(0.0, 0.08 + 0.92 * members['tintAmount'] + scriptvector0x))


def summary(members):
    out = {k: members[k] for k in ('colorTint', 'colorTint1', 'tintAmount', 'alphaScalar', 'hdrScale', 'emissiveTint1', 'specColorTint',
                                   'perceptualRoughnessRange', 'baseNormalHeight') if k in members}
    g = glass_opacity(members)
    if g is not None:
        out['glass_opacity_normal_incidence'] = round(g, 4)
    return out


def load_records(path):
    recs = {}
    for pth in ([path] if isinstance(path, str) else path):
        for ln in open(pth):
            r = json.loads(ln)
            recs.setdefault(r['name_hash'], r)
    return recs


def decode_all(path, shaders=SHADERS, detail=False):
    out = {}
    for nh, r in load_records(path).items():
        passes = decode_record(r, shaders)
        if not passes:
            continue
        merged, conflicts = merge_passes(passes)
        out[nh] = dict(techset=r['techset_hash'], passes=passes, members=merged, conflicts=conflicts) if detail else merged
    flush()
    return out


def coverage(path, unreadable=UNREADABLE, shaders=SHADERS):
    recs = load_records(path)
    want = {}
    if os.path.exists(unreadable):
        for ln in open(unreadable):
            r = json.loads(ln)
            want.setdefault(r['name_hash'], r)
    dec = decode_all(path, shaders, detail=True)
    st = dict(unreadable_names=len(want), in_dump=len([n for n in want if n in recs]), dump_records=len(recs),
              no_constant_region=sum(1 for r in recs.values() if not r.get('p88')),
              decoded=len(dec), decoded_unreadable=len([n for n in want if n in dec]),
              with_colorTint=len([n for n, d in dec.items() if 'colorTint' in d['members']]),
              used_member_conflicts=len([n for n, d in dec.items() if d['conflicts']]))
    st['no_shader_members'] = st['dump_records'] - st['no_constant_region'] - st['decoded']
    return st, want, dec


GLASS_FMT = '%-19s %-9s %-34s %-7s %-7s %s'


def glass_table(dec, recs):
    rows = []
    for nh in GLASS:
        if nh not in recs:
            rows.append((nh, '-', '-', '-', '-', 'unresolved: not loaded and no FF record of a learned shape (live-dump with Nuketown loaded)'))
        elif nh not in dec:
            rows.append((nh, (recs[nh].get('techset_hash') or '?')[-8:], '-', '-', '-', 'no tint: $Globals has no colorTint / no constant region'))
        else:
            m = dec[nh]['members']
            ct, ta, op = m.get('colorTint'), m.get('tintAmount'), glass_opacity(m)
            src = 'ff' if str(recs[nh].get('source', '')).startswith('ff') else 'live'
            rows.append((nh, dec[nh]['techset'][-8:], ('(%.4g, %.4g, %.4g)' % tuple(ct[:3])) if ct else '-',
                         ('%.3f' % ta) if ta is not None else '-', ('%.3f' % op) if op is not None else '-',
                         '[%s] baseNormalHeight=%s roughRange=%s' % (src, m.get('baseNormalHeight'), m.get('perceptualRoughnessRange'))))
    return rows


def identifier_names(shaders=SHADERS):
    p = os.path.join(CACHE_DIR, 'idhash.json')
    seed = {name_hash(s): s for s in SEED_NAMES}
    if os.path.exists(p):
        return {**{int(k, 16): v for k, v in json.load(open(p)).items()}, **seed}
    os.makedirs(CACHE_DIR, exist_ok=True)
    ids = set()
    for fn in os.listdir(shaders):
        if fn.endswith('.dxil'):
            ids.update(m.group().decode() for m in re.finditer(rb'[A-Za-z_][A-Za-z0-9_$.]{2,48}', open(os.path.join(shaders, fn), 'rb').read()))
    hm = {}
    for s in ids:
        hm.setdefault(name_hash(s), s)
    json.dump({hex(k): v for k, v in hm.items()}, open(p, 'w'))
    return {**hm, **seed}


def sampler_table(blob):
    out = []
    for o in range(0, min(len(blob), 0x100) - 7, 8):
        k, v = u32(blob, o), u32(blob, o + 4)
        if k == 0 and v == 0:
            break
        out.append((k, v))
    return out


def _dump_dxil(g, ts, shaders_dir, seen):
    for p in (3, 5, 6, 7):
        fn = os.path.join(shaders_dir, '%016x_p%d_s3.dxil' % (u64(ts, 0), p))
        if os.path.exists(fn) or fn in seen:
            continue
        seen.add(fn)
        tp = u64(ts, 24 + 8 * p)
        t = g.read(tp, 0x30) if tp else None
        stg = g.read(u64(t, 0x28), 32) if t else None
        desc = g.read(u64(stg, 3 * 8), 0x18) if stg and u64(stg, 3 * 8) else None
        if not desc:
            continue
        size, code = u64(desc, 16), u64(desc, 8)
        if 0 < size <= (4 << 20):
            b = g.read(code, size)
            if b:
                os.makedirs(shaders_dir, exist_ok=True)
                open(fn, 'wb').write(b)


def live_dump(out_path, unreadable=None, all_legacy=False, shaders_dir=None, merge=True):
    import cw_mem
    want = None
    if unreadable and os.path.exists(unreadable) and not all_legacy:
        want = {int(json.loads(ln)['name_hash'], 16) for ln in open(unreadable)}
    g = cw_mem.Game()
    p = g.pool(MATERIAL_POOL)
    cap, asz, base = p['capacity'], p['item_size'], p['pool']
    recs = load_records(out_path) if (merge and os.path.exists(out_path)) else {}
    seen, n = set(), 0
    for first in range(0, cap, 2048):
        cnt = min(2048, cap - first)
        blk = g.read(base + first * asz, cnt * asz)
        if blk is None:
            continue
        for i in range(cnt):
            hdr = blk[i * asz:(i + 1) * asz]
            raw = u64(hdr, 0)
            nh = raw & MASK60
            if not raw or base <= raw < base + cap * asz:
                continue
            if want is not None and nh not in want:
                continue
            if want is None and u64(hdr, 0x40):
                continue
            ts_ptr, tab, p88 = u64(hdr, 0x28), u64(hdr, 0x30), u64(hdr, 0x88)
            clen, nimg = u16(hdr, 0x9C), hdr[0x148]
            imgs = g.read(tab, nimg * 0x18) if nimg and tab else b''
            ts = g.read(ts_ptr, 168) if ts_ptr else None
            if ts and shaders_dir:
                _dump_dxil(g, ts, shaders_dir, seen)
            nodes = []
            for o in range(PASS_SLOT0, 0x118, 8):
                pp = u64(hdr, o)
                r = g.read(pp, 0x20) if pp else None
                nd = g.read(u64(r, 16), 0x28) if r and u64(r, 16) else None
                if nd:
                    nodes.append([o, u32(nd, 0), u32(nd, 4)])
            region = g.read(p88, clen) if (p88 and 0 < clen <= 0x1000) else None
            recs[hex(nh)] = dict(
                material_address=hex(base + (first + i) * asz), name_hash=hex(nh), header_hex=hdr.hex(), const_len=clen,
                image_table=[dict(ptr=hex(u64(imgs, j)), semantic='0x%08X' % u32(imgs, j + 8), flag=u32(imgs, j + 20)) for j in range(0, len(imgs), 0x18)],
                techset_hash=hex(u64(ts, 0)) if ts else None, nodes=nodes, p88=region.hex() if region else None)
            n += 1
    with open(out_path, 'w') as f:
        for r in recs.values():
            f.write(json.dumps(r) + '\n')
    return n, len(recs)


FF_ZONES = ('core_common.ff', 'mp_common.ff', 'mp_nuketown6.ff')


def _ff_candidates(zone, keys7):
    import numpy as np
    import ffread
    karr = np.array(sorted(keys7), dtype=np.uint64)
    out, carry, base = [], b'', 0
    with open(os.path.join(ffread.ZONE, zone), 'rb') as f:
        _r, start = ffread.read_header(f)
        for _pos, _cs, rs, comp in ffread.chunks(f, start):
            buf = carry + ffread.oodle_decompress(comp, rs)
            a = np.frombuffer(buf, dtype=np.uint8)
            n = len(a) - 6
            if n > 0:
                k = np.zeros(n, dtype=np.uint64)
                for i in range(7):
                    k |= a[i:i + n].astype(np.uint64) << np.uint64(8 * i)
                idx = np.searchsorted(karr, k)
                idx[idx >= len(karr)] = 0
                for h in np.nonzero(karr[idx] == k)[0]:
                    out.append((base - len(carry) + int(h), int(k[h]), buf[h + 7] if h + 7 < len(buf) else -1))
            carry = buf[-8:]
            base += rs
    return out


def _sane(dec, region, nodes, techset, shaders):
    if not dec:
        return False
    for slot, off, size in nodes:
        Lp = layout(techset, (slot - PASS_SLOT0) // 8, shaders)
        for n, t, o, _u in (Lp or {'members': []})['members']:
            if t == 'bool' and u32(region, off + o) not in (0, 1, 0x3F800000):
                return False
    for pd in dec.values():
        for v in pd['members'].values():
            for x in (v if isinstance(v, list) else [v]):
                if isinstance(x, float) and not (math.isfinite(x) and abs(x) < 1e9):
                    return False
    return True


def _page_score(ff_region, live_region, nodes, techset, shaders):
    hit = tot = 0
    for slot, off, size in nodes:
        Lp = layout(techset, (slot - PASS_SLOT0) // 8, shaders)
        if not Lp or not Lp['size']:
            continue
        for o in range(off, off + Lp['size'], 4):
            a = ff_region[o:o + 4]
            if len(a) == 4 and a != b'\0\0\0\0':
                tot += 1
                hit += a == live_region[o:o + 4]
    return (hit / tot) if tot >= 2 else None


def ff_recover(out_path, live_path, unreadable=UNREADABLE, zones=FF_ZONES, shaders=SHADERS):
    import ffread
    old = {}
    for ln in open(unreadable):
        r = json.loads(ln)
        old.setdefault(r['name_hash'], r)
    live = load_records(live_path)
    keys7 = {}
    for nh in old:
        keys7.setdefault(int(nh, 16) & 0xFFFFFFFFFFFFFF, []).append(nh)
    items = []
    for zone in zones:
        st = ffread.Stream(os.path.join(ffread.ZONE, zone))
        for off, k, b7 in sorted(_ff_candidates(zone, keys7)):
            for nh in keys7[k]:
                o = old[nh]
                h = bytes.fromhex(o['header_hex'])
                if (b7 & 0xF) != ((int(nh, 16) >> 56) & 0xF) or (b7 >> 4) != (h[7] >> 4):
                    continue
                d = st.read(off, 0x2800)
                if d[0x18:0x1c] != h[0x10:0x14]:
                    continue
                nodes = [[int(pb['hdr_off'], 16)] + list(struct.unpack_from('<II', bytes.fromhex(pb['target_0x100']), 0)) for pb in o['pass_blocks'] if pb['target_0x100']]
                pos = 0x100
                for _slot, of, sz in nodes:
                    j = d.find(struct.pack('<II', of, sz), pos)
                    if j < 0:
                        pos = None
                        break
                    pos = j + 8
                if pos is None or not nodes:
                    continue
                items.append(((o['techset_hash'], tuple(map(tuple, nodes)), o['const_len']), nh, zone, off, d, pos, nodes))
    votes = {}
    for cls, nh, zone, off, d, pos, nodes in items:
        lr = live.get(nh)
        if not lr or not lr.get('p88'):
            continue
        live_region = bytes.fromhex(lr['p88'])
        best = None
        for dl in range(0, 0x1000, 4):
            reg = d[pos + dl:pos + dl + cls[2]]
            if len(reg) < cls[2]:
                break
            sc = _page_score(reg, live_region, nodes, cls[0], shaders)
            if sc is not None and sc >= 0.9 and (best is None or sc > best[0]):
                best = (sc, dl)
        if best:
            votes.setdefault(cls, {}).setdefault(best[1], 0)
            votes[cls][best[1]] += 1
    delta = {c: max(v.items(), key=lambda kv: kv[1])[0] for c, v in votes.items()}
    n = 0
    seen = set(live)
    with open(out_path, 'w') as f:
        for cls, nh, zone, off, d, pos, nodes in items:
            if nh in seen or cls not in delta:
                continue
            dl = delta[cls]
            reg = d[pos + dl:pos + dl + cls[2]]
            if not any(any(reg[o:o + (layout(cls[0], (s - PASS_SLOT0) // 8, shaders) or {'size': 0})['size'] or 0]) for s, o, _sz in nodes):
                continue
            rec = dict(name_hash=nh, techset_hash=cls[0], const_len=cls[2], nodes=nodes, p88=reg.hex(), source='ff:%s@%#x+%d' % (zone, off, dl))
            if not _sane(decode_record(rec, shaders), reg, nodes, cls[0], shaders):
                continue
            seen.add(nh)
            f.write(json.dumps(rec) + '\n')
            n += 1
    flush()
    return n, len(items), len(delta)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    a = sp.add_parser('live-dump')
    a.add_argument('out')
    a.add_argument('--unreadable', default=UNREADABLE)
    a.add_argument('--all-legacy', action='store_true', help='every material with +0x40 == null instead of only the names in unreadable.jsonl')
    a.add_argument('--shaders', help='also save pass PS DXIL missing from this dir (read from the game)')
    a.add_argument('--no-merge', action='store_true')
    f = sp.add_parser('ff-recover')
    f.add_argument('out')
    f.add_argument('--live', required=True, help='live-dump jsonl used to learn the per-shape region distance')
    f.add_argument('--unreadable', default=UNREADABLE)
    f.add_argument('--zones', nargs='+', default=list(FF_ZONES))
    f.add_argument('--shaders', default=SHADERS)
    b = sp.add_parser('decode')
    b.add_argument('p88', nargs='+', help='one or more jsonl (live dump first, ff-recover output after: the first file wins per material)')
    b.add_argument('--out')
    b.add_argument('--unreadable', default=UNREADABLE)
    b.add_argument('--shaders', default=SHADERS)
    b.add_argument('--glass', action='store_true')
    b.add_argument('--detail', action='store_true')
    c = sp.add_parser('blob')
    c.add_argument('unreadable')
    c.add_argument('name_hash')
    args = ap.parse_args()
    if args.cmd == 'live-dump':
        n, tot = live_dump(args.out, args.unreadable, args.all_legacy, args.shaders, not args.no_merge)
        print('refreshed %d records, %d in %s' % (n, tot, args.out))
    elif args.cmd == 'ff-recover':
        n, cand, classes = ff_recover(args.out, args.live, args.unreadable, tuple(args.zones), args.shaders)
        print('recovered %d regions (%d validated FF records, %d shape classes with a learned distance) -> %s' % (n, cand, classes, args.out))
    elif args.cmd == 'decode':
        st, _want, dec = coverage(args.p88, args.unreadable, args.shaders)
        for k, v in st.items():
            print('%-24s %s' % (k, v))
        if args.out:
            json.dump(decode_all(args.p88, args.shaders, args.detail), open(args.out, 'w'), indent=1)
            print('wrote', args.out)
        if args.glass:
            print(GLASS_FMT % ('material', 'techset', 'colorTint (linear, Rec.709 primaries)', 'tintAmt', 'opacity', 'notes'))
            for r in glass_table(dec, load_records(args.p88)):
                print(GLASS_FMT % r)
    else:
        hm = identifier_names()
        for ln in open(args.unreadable):
            r = json.loads(ln)
            if r['name_hash'].lower() == args.name_hash.lower() and r['const_hex']:
                blob = bytes.fromhex(r['const_hex'])
                print('const_len', r['const_len'], 'techset', r['techset_hash'])
                for k, v in sampler_table(blob):
                    print('  sampler %08x -> %-24s state code 0x%x' % (k, hm.get(k, '?'), v))
                break


if __name__ == '__main__':
    main()
