#!/usr/bin/env python3
import json
import os
import re
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ffread

DXC = r"C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\dxc.exe"
STAGES = ['PS', 'VS', 'GS', 'HS', 'DS', 'CS']
ASCII = re.compile(rb'[ -~]{5,}')


def parts(blob):
    n = struct.unpack_from('<I', blob, 28)[0]
    out = {}
    for i in range(min(n, 32)):
        po = struct.unpack_from('<I', blob, 32 + 4 * i)[0]
        out[blob[po:po + 4].decode('latin1')] = po
    return out


def containers(st):
    for ci, (raw0, rs, _pos, _cs) in enumerate(st.index):
        c = st.chunk(ci)
        for m in re.finditer(b'DXBC', c):
            off = raw0 + m.start()
            hdr = st.read(off, 32)
            ver, total = struct.unpack_from('<II', hdr, 20)
            if ver != 1 or not (64 < total < (1 << 21)):
                continue
            blob = st.read(off, total)
            if len(blob) == total and total >= 36:
                yield off, blob


def stage_of(blob):
    p = parts(blob)
    if 'DXIL' not in p:
        return '?'
    po = p['DXIL']
    ver = struct.unpack_from('<I', blob, po + 8)[0]
    t = ver >> 16
    return STAGES[t] if t < len(STAGES) else str(t)


def catalog(args):
    st = ffread.Stream(os.path.join(ffread.ZONE, args.zone))
    needle = args.grep.lower().encode() if args.grep else None
    rows = []
    for off, blob in containers(st):
        p = parts(blob)
        h = blob[p["HASH"] + 12:p["HASH"] + 28].hex() if 'HASH' in p else ''
        row = dict(off=off, size=len(blob), hash=h, stage=stage_of(blob))
        if needle:
            hit = sorted({m.group().decode()[:80] for m in ASCII.finditer(blob) if needle in m.group().lower()})
            if not hit:
                continue
            row['strings'] = hit[:12]
        rows.append(row)
    json.dump(rows, open(args.out, 'w'), indent=1)
    print(len(rows), 'containers ->', args.out)


def extract(args):
    st = ffread.Stream(os.path.join(ffread.ZONE, args.zone))
    off = int(args.offset, 0)
    total = struct.unpack_from('<I', st.read(off, 32), 24)[0]
    blob = st.read(off, total)
    p = parts(blob)
    h = blob[p["HASH"] + 12:p["HASH"] + 28].hex()
    os.makedirs(args.out, exist_ok=True)
    fn = os.path.join(args.out, '%s_%s_%x.dxil' % (stage_of(blob), h[:12], off))
    open(fn, 'wb').write(blob)
    txt = fn[:-5] + '.txt'
    open(txt, 'wb').write(subprocess.run([DXC, '-dumpbin', fn], capture_output=True).stdout)
    print(fn, len(blob), 'bytes ->', txt)


def main():
    import argparse
    ap = argparse.ArgumentParser()
    sp = ap.add_subparsers(dest='cmd', required=True)
    a = sp.add_parser('catalog')
    a.add_argument('zone')
    a.add_argument('out')
    a.add_argument('--grep')
    b = sp.add_parser('extract')
    b.add_argument('zone')
    b.add_argument('offset')
    b.add_argument('out')
    args = ap.parse_args()
    catalog(args) if args.cmd == 'catalog' else extract(args)


if __name__ == '__main__':
    main()
