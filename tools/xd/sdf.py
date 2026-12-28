"Read-only reader for the XDefiant Season 3 SDF archive (hunter/sdf/pc/data)."
import argparse
import ctypes as C
import mmap
import os
import sys

TOC_DIR = r"../xd-client/build/weapon-rules-current/archive-tables"
DATA_DIR = r"D:/xdef/XDefiant/XDefiant_season3/XDefiant_season3/hunter/sdf/pc/data"
OODLE_CANDIDATES = [
    os.environ.get("XD_OODLE", ""),
    r"G:/SteamLibrary/steamapps/common/Call of Duty Black Ops Cold War/oo2core_8_win64.dll",
    r"F:/Call Of Duty/MW2/Call of Duty Modern Warfare II/_retail_/oo2core_8_win64.dll",
    r"G:/SteamLibrary/steamapps/common/Destiny 2/bin/x64/oo2core_9_win64.dll",
]
PAGE = 0x10000


def part_file(part):
    if part >= 2000:
        raise ValueError("localized archive part %d not supported" % part)
    return "sdf-%s-%04d.sdfdata" % ("A" if part < 1000 else "B", part)


def open_toc(toc_dir=TOC_DIR):
    f = open(os.path.join(toc_dir, "toc_00.bin"), "rb")
    return mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)


def iter_index(toc_dir=TOC_DIR):
    name = off = None
    with open(os.path.join(toc_dir, "index.json"), "r", encoding="utf-8") as f:
        for line in f:
            s = line.strip()
            if s.startswith('"name": '):
                name = s[8:].rstrip(",").strip('"').replace('\\"', '"').replace("\\\\", "\\")
            elif s.startswith('"offset": '):
                off = int(s[10:].rstrip(","))
            elif s.startswith('"tag": '):
                yield name, off, int(s[7:].rstrip(","))


def find(substr, toc_dir=TOC_DIR, limit=0):
    substr = substr.lower()
    n = 0
    for name, off, tag in iter_index(toc_dir):
        if substr in name:
            yield name, off, tag
            n += 1
            if limit and n >= limit:
                return


def record(toc, off):
    p = off

    def rd(n):
        nonlocal p
        v = int.from_bytes(toc[p:p + n], "little")
        p += n
        return v

    tag = rd(1) - 65
    n_chunks, alias = tag & 7, bool(tag & 8)
    identity = rd(4)
    desc = rd(1)
    inline = rd(desc & 3) if desc & 3 else None
    chunks = []
    for _ in range(n_chunks):
        fl = rd(1)
        w = (fl & 3) + 1
        size = rd(w)
        ctype = ((fl >> 5) & 1) | (((fl >> 7) & 1) << 1)
        has_comp = ctype != 0
        comp = rd(w) if has_comp else size
        pos = rd((fl >> 2) & 7)
        part = rd(2)
        pages = []
        if has_comp and (size + PAGE - 1) // PAGE > 1:
            pages = [rd(2) for _ in range((size + PAGE - 1) // PAGE)]
        chunks.append(dict(size=size, comp=comp, pos=pos, part=part, flags=fl, ctype=ctype,
                           scrambled=bool(fl & 0x40), compressed=has_comp, pages=pages))
    return dict(identity=identity, desc=desc, inline=inline, alias=alias, chunks=chunks,
                total=sum(c["size"] for c in chunks))


_oodle = None


def oodle():
    global _oodle
    if _oodle is None:
        for p in OODLE_CANDIDATES:
            if p and os.path.exists(p):
                _oodle = C.CDLL(p).OodleLZ_Decompress
                _oodle.restype = C.c_int
                _oodle.argtypes = [C.c_char_p, C.c_int, C.c_void_p, C.c_int, C.c_int, C.c_int, C.c_int,
                                   C.c_void_p, C.c_size_t, C.c_void_p, C.c_void_p, C.c_void_p,
                                   C.c_size_t, C.c_int]
                break
        else:
            raise RuntimeError("no oo2core DLL found; set XD_OODLE")
    return _oodle


def read_chunk(ch, data_dir=DATA_DIR):
    out = bytearray()
    if ch["scrambled"] or ch["ctype"] in (1, 2):
        raise NotImplementedError("chunk flags 0x%02X (scrambled, zlib or type-2 codec) not supported" % ch["flags"])
    with open(os.path.join(data_dir, part_file(ch["part"])), "rb") as f:
        f.seek(ch["pos"])
        if not ch["compressed"]:
            out = f.read(ch["size"])
        else:
            remaining = ch["size"]
            sizes = ch["pages"] or [ch["comp"]]
            for ps in sizes:
                raw = min(PAGE, remaining)
                ps = ps or PAGE
                src = f.read(ps)
                if len(src) != ps:
                    raise ValueError("truncated page")
                if ps == raw:
                    out += src
                else:
                    dst = C.create_string_buffer(raw + 64)
                    n = oodle()(src, ps, dst, raw, 1, 0, 0, None, 0, None, None, None, 0, 3)
                    if n != raw:
                        raise ValueError("oodle returned %d, expected %d" % (n, raw))
                    out += dst.raw[:raw]
                remaining -= raw
    if len(out) != ch["size"]:
        raise ValueError("chunk size mismatch %d != %d" % (len(out), ch["size"]))
    return bytes(out)


def read_asset(name, toc=None, toc_dir=TOC_DIR, data_dir=DATA_DIR):
    toc = toc or open_toc(toc_dir)
    low = name.lower().replace("\\", "/")
    for n, off, tag in iter_index(toc_dir):
        if n == low:
            rec = record(toc, off)
            return rec, b"".join(read_chunk(c, data_dir) for c in rec["chunks"])
    raise KeyError(name)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("find"); a.add_argument("substr"); a.add_argument("--limit", type=int, default=30)
    b = sub.add_parser("info"); b.add_argument("name")
    c = sub.add_parser("cat"); c.add_argument("name"); c.add_argument("-o", required=True)
    args = ap.parse_args()
    if args.cmd == "find":
        for n, off, tag in find(args.substr, limit=args.limit):
            print(off, tag, n)
    elif args.cmd == "info":
        toc = open_toc()
        for n, off, tag in find(args.name):
            if n == args.name.lower():
                print(n, off, record(toc, off))
    else:
        rec, data = read_asset(args.name)
        with open(args.o, "wb") as f:
            f.write(data)
        print("%s: %d bytes, chunks=%d identity=%08X" % (args.name, len(data), len(rec["chunks"]), rec["identity"]))


if __name__ == "__main__":
    sys.exit(main())
