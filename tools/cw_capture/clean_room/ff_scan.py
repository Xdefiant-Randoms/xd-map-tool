import os
import re
import struct
import sys

import ffread


def main():
    name, vc, ic = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
    pat = re.compile(re.escape(struct.pack("<I", vc)) + b".{4}" + re.escape(struct.pack("<I", ic)), re.S)
    path = os.path.join(ffread.ZONE, name)
    carry = b""
    base = 0
    hits = []
    with open(path, "rb") as f:
        _recs, start = ffread.read_header(f)
        for pos, cs, rs, comp in ffread.chunks(f, start):
            raw = ffread.oodle_decompress(comp, rs)
            buf = carry + raw
            for m in pat.finditer(buf):
                off = base - len(carry) + m.start() - 4
                hits.append(off)
            carry = buf[-16:]
            base += rs
    print(name, "hits (stream offset of struct start):", [hex(h) for h in hits])
    return hits


if __name__ == "__main__":
    main()
