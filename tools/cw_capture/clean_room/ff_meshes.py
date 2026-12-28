import json
import os
import struct
import sys

import numpy as np

import ffread

FF8 = 0xFF


def scan(name):
    s = ffread.Stream(os.path.join(ffread.ZONE, name))
    out = []
    carry = b""
    base = 0
    for i in range(len(s.index)):
        raw = s.chunk(i)
        buf = carry + raw
        a = np.frombuffer(buf, dtype=np.uint8)
        n = len(a) - (64 + 464 + 48 * 8)
        if n > 0:
            m = np.ones(n, dtype=bool)
            for k in range(16):
                m &= a[8 + k:8 + k + n] == FF8
            for k in range(8):
                m &= a[64 + 0x20 + k:64 + 0x20 + k + n] == FF8
            for o in np.nonzero(m)[0]:
                o = int(o)
                hdr = buf[o:o + 64]
                key = struct.unpack_from("<Q", hdr, 0x20)[0]
                nsurf = struct.unpack_from("<H", hdr, 0x3C)[0]
                flags, vc, n2, ic = struct.unpack_from("<4I", buf, o + 64)
                size = struct.unpack_from("<I", buf, o + 64 + 0x28)[0]
                if not (1 <= nsurf <= 64 and 0 < vc < 1 << 20 and ic < 1 << 22 and key and size):
                    continue
                out.append(dict(off=base - len(carry) + o, key=key, nsurf=nsurf, flags=flags, vc=vc, n2=n2, ic=ic, size=size))
        carry = buf[-(64 + 464 + 48 * 8):]
        base += len(raw)
    return s, out


if __name__ == "__main__":
    name = sys.argv[1] if len(sys.argv) > 1 else "mp_nuketown6.ff"
    s, meshes = scan(name)
    print(len(meshes), "mesh headers; flags histogram:",
          {hex(f): sum(1 for m in meshes if m["flags"] == f) for f in sorted({m["flags"] for m in meshes})})
    json.dump(meshes, open("meshes_%s.json" % os.path.splitext(name)[0], "w"))
