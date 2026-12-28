#!/usr/bin/env python3
import json
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ff_dxbc
import ffread

RE_HANDLE = re.compile(r'%(\d+) = call %dx\.types\.Handle @dx\.op\.createHandle\(i32 57, i8 (\d), i32 (\d+), i32 (-?\d+|%\d+), i1 \w+\)')
RE_CBL = re.compile(r'call %dx\.types\.CBufRet\.\w+ @dx\.op\.cbufferLoadLegacy\.\w+\(i32 59, %dx\.types\.Handle %(\d+), i32 (\d+)\)')
RE_BIND = re.compile(r';\s*(\S+)\s+(sampler|texture|cbuffer|UAV)\s+\S+\s+\S+\s+([A-Z]+)(\d+)\s')


def summarise(txt):
    cls_map = {'T': 0, 'U': 1, 'CB': 2, 'S': 3}
    names = {}
    i = txt.find('; Resource Bindings:')
    j = txt.find('; ViewId state:', i)
    for ln in txt[i:j].splitlines():
        m = RE_BIND.match(ln)
        if m:
            names[(cls_map.get(m.group(3), 9), int(m.group(4)))] = m.group(1)
    handles = {}
    for m in RE_HANDLE.finditer(txt):
        handles[int(m.group(1))] = (int(m.group(2)), int(m.group(3)))
    regs = {}
    for m in RE_CBL.finditer(txt):
        h = handles.get(int(m.group(1)))
        if not h or h[0] != 2:
            continue
        nm = names.get((2, h[1]), 'cb%d' % h[1])
        regs.setdefault(nm, set()).add(int(m.group(2)))
    return dict(
        names=sorted(set(names.values())),
        regs={k: sorted(v) for k, v in regs.items()},
        samples=len(re.findall(r'dx\.op\.sample', txt)),
        loads=len(re.findall(r'dx\.op\.textureLoad', txt)),
        lines=txt.count('\n'))


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument('zone')
    ap.add_argument('out')
    ap.add_argument('--stage', default='PS')
    ap.add_argument('--limit', type=int, default=0)
    a = ap.parse_args()
    done = set()
    if os.path.exists(a.out):
        for ln in open(a.out):
            done.add(json.loads(ln)['off'])
    st = ffread.Stream(os.path.join(ffread.ZONE, a.zone))
    n = 0
    tmp = os.path.join(tempfile.gettempdir(), 'dxscan_tmp.dxil')
    with open(a.out, 'a') as out:
        for off, blob in ff_dxbc.containers(st):
            if off in done or (a.stage != 'ANY' and ff_dxbc.stage_of(blob) != a.stage):
                continue
            open(tmp, 'wb').write(blob)
            txt = subprocess.run([ff_dxbc.DXC, '-dumpbin', tmp], capture_output=True).stdout.decode('latin1')
            row = summarise(txt)
            p = ff_dxbc.parts(blob)
            row.update(off=off, stage=ff_dxbc.stage_of(blob), size=len(blob), hash=blob[p['HASH'] + 12:p['HASH'] + 28].hex() if 'HASH' in p else '')
            out.write(json.dumps(row) + '\n')
            out.flush()
            n += 1
            if a.limit and n >= a.limit:
                break
    print('scanned', n)


if __name__ == '__main__':
    main()
