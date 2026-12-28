#!/usr/bin/env python3
import argparse, ctypes, ctypes.wintypes as wt, json, os, re, struct, sys

MASK60 = 0x0FFFFFFFFFFFFFFF
POOL_RVA = 0x123E2E70
MATERIAL_POOL, MODEL_POOL, IMAGE_POOL = 0x0A, 0x06, 0x10
POOL_SIG = re.compile(rb"\x40\x53\x48\x83\xEC.\x0F\xB6.\x48\x8D\x05....\x48\xC1\xE2\x05", re.S)
PASSES = (3, 5, 6, 7, 13, 14)

u64 = lambda b, o: struct.unpack_from("<Q", b, o)[0]
u32 = lambda b, o: struct.unpack_from("<I", b, o)[0]
u16 = lambda b, o: struct.unpack_from("<H", b, o)[0]


class Proc:
    def __init__(self, pid):
        k = ctypes.WinDLL("kernel32", use_last_error=True)
        k.OpenProcess.restype = wt.HANDLE
        k.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
        k.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
        self.k = k
        self.h = k.OpenProcess(0x0010 | 0x0400, False, pid)
        if not self.h:
            raise OSError("OpenProcess failed %d" % ctypes.get_last_error())

    def read(self, a, n):
        if not a or n <= 0 or n > (64 << 20):
            return None
        buf = ctypes.create_string_buffer(n)
        got = ctypes.c_size_t(0)
        ok = self.k.ReadProcessMemory(self.h, ctypes.c_void_p(a), buf, n, ctypes.byref(got))
        return buf.raw if ok and got.value == n else None


def find_pid(name="blackopscoldwar.exe"):
    class PE(ctypes.Structure):
        _fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("pid", wt.DWORD), ("heap", ctypes.c_size_t), ("mod", wt.DWORD),
                    ("thr", wt.DWORD), ("ppid", wt.DWORD), ("pri", wt.LONG), ("fl", wt.DWORD), ("exe", wt.WCHAR * 260)]
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateToolhelp32Snapshot.restype = wt.HANDLE
    for _fn in (k.Process32FirstW, k.Process32NextW, k.Module32FirstW, k.Module32NextW):
        _fn.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    k.CloseHandle.argtypes = [ctypes.c_void_p]
    snap = k.CreateToolhelp32Snapshot(2, 0)
    pe = PE(); pe.dwSize = ctypes.sizeof(PE)
    ok = k.Process32FirstW(snap, ctypes.byref(pe))
    while ok:
        if pe.exe.lower() == name:
            k.CloseHandle(snap)
            return pe.pid
        ok = k.Process32NextW(snap, ctypes.byref(pe))
    k.CloseHandle(snap)
    return None


def module_base(pid):
    class ME(ctypes.Structure):
        _fields_ = [("dwSize", wt.DWORD), ("id", wt.DWORD), ("pid", wt.DWORD), ("g", wt.DWORD), ("p", wt.DWORD), ("base", ctypes.c_void_p),
                    ("size", wt.DWORD), ("h", wt.HMODULE), ("name", wt.WCHAR * 256), ("path", wt.WCHAR * 260)]
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateToolhelp32Snapshot.restype = wt.HANDLE
    for _fn in (k.Process32FirstW, k.Process32NextW, k.Module32FirstW, k.Module32NextW):
        _fn.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    k.CloseHandle.argtypes = [ctypes.c_void_p]
    snap = k.CreateToolhelp32Snapshot(0x18, pid)
    me = ME(); me.dwSize = ctypes.sizeof(ME)
    k.Module32FirstW(snap, ctypes.byref(me))
    base, size = me.base or 0, me.size
    k.CloseHandle(snap)
    return base, size


def pool_dir(m, base, size):
    def ok(a):
        d = m.read(a, 32 * 0x11)
        return bool(d) and u32(d, MATERIAL_POOL * 32 + 8) == 0x158 and u32(d, MODEL_POOL * 32 + 8) == 0xE8 and u32(d, IMAGE_POOL * 32 + 8) == 0xD0
    if ok(base + POOL_RVA):
        return base + POOL_RVA
    off = 0
    while off < size:
        n = min(16 << 20, size - off)
        ch = m.read(base + off, n + 32)
        for mm in (POOL_SIG.finditer(ch) if ch else []):
            a = base + off + mm.start() + 16 + struct.unpack_from("<i", ch, mm.start() + 12)[0]
            if ok(a):
                return a
        off += n
    return None


def dump_dxil(m, desc_ptr, out_dir, tag, seen):
    if tag in seen:
        return
    d = m.read(desc_ptr, 0x18)
    if not d:
        return
    size, code = u64(d, 16), u64(d, 8)
    if 0 < size <= (4 << 20):
        b = m.read(code, size)
        if b:
            with open(os.path.join(out_dir, "shaders", tag + ".dxil"), "wb") as f:
                f.write(b)
            seen.add(tag)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int)
    ap.add_argument("--table", required=True, help="shading_table.json from build_shading_table.py")
    ap.add_argument("--out", default="live_out")
    ap.add_argument("--vs-sample", type=int, default=0, help="Vertex shader techset limit; 0 captures all")
    a = ap.parse_args()
    if a.vs_sample < 0:
        ap.error("--vs-sample must be nonnegative")
    os.makedirs(os.path.join(a.out, "shaders"), exist_ok=True)
    table = json.load(open(a.table))
    want = {int(k, 16) for k, v in table.items() if v["status"] == "instance_unreadable"}
    print("targets:", len(want))
    pid = a.pid or find_pid()
    if not pid:
        sys.exit("game not running")
    m = Proc(pid)
    base, size = module_base(pid)
    pools = pool_dir(m, base, size)
    if not pools:
        sys.exit("DBAssetPools not found")
    ptr, asz, cap = struct.unpack_from("<QII", m.read(pools + MATERIAL_POOL * 32, 16), 0)
    seen, vs_techsets, rows = set(), set(), []
    for first in range(0, cap, 8192):
        cnt = min(8192, cap - first)
        blk = m.read(ptr + first * asz, cnt * asz)
        if blk is None:
            continue
        for i in range(cnt):
            hdr = blk[i * asz:(i + 1) * asz]
            raw = u64(hdr, 0)
            if not raw or (ptr <= raw < ptr + cap * asz) or (raw & MASK60) not in want:
                continue
            slot = ptr + (first + i) * asz
            r = {"material_address": hex(slot), "name_hash": hex(raw & MASK60), "header_hex": hdr.hex()}
            ts_ptr, tab, const_ptr, nimg = u64(hdr, 0x28), u64(hdr, 0x30), u64(hdr, 0x38), hdr[0x148]
            imgs = m.read(tab, nimg * 0x18) if nimg else b""
            r["image_table"] = [{"ptr": hex(u64(imgs, j)), "semantic": "0x%08X" % u32(imgs, j + 8)} for j in range(0, len(imgs or b""), 0x18)]
            clen = u16(hdr, 0x9C)
            blob = m.read(const_ptr, clen) if const_ptr and 0 < clen <= 0x1000 else None
            r["const_len"], r["const_hex"] = clen, blob.hex() if blob else None
            passes = []
            for o in range(0xC0, 0x118, 8):
                p = u64(hdr, o)
                rec = m.read(p, 0x20) if p else None
                if rec:
                    tgt = u64(rec, 16)
                    body = m.read(tgt, 0x100) if tgt else None
                    passes.append({"hdr_off": hex(o), "rec": rec.hex(), "target_0x100": body.hex() if body else None})
            r["pass_blocks"] = passes
            ts = m.read(ts_ptr, 168) if ts_ptr else None
            if ts:
                th = u64(ts, 0)
                r["techset_hash"], r["techset_hex"] = hex(th), ts.hex()
                capture_vs = a.vs_sample == 0 or th in vs_techsets or len(vs_techsets) < a.vs_sample
                if capture_vs:
                    vs_techsets.add(th)
                techs = {}
                for p in PASSES:
                    tp = u64(ts, 24 + 8 * p)
                    t = m.read(tp, 0x30) if tp else None
                    if not t:
                        continue
                    techs[p] = t.hex()
                    stg = m.read(u64(t, 0x28), 32)
                    if stg:
                        for s_idx in ((2, 3) if capture_vs else (3,)):
                            if u64(stg, s_idx * 8):
                                dump_dxil(m, u64(stg, s_idx * 8), a.out, "%016x_p%d_s%d" % (th, p, s_idx), seen)
                r["techniques"] = techs
            rows.append(r)
    with open(os.path.join(a.out, "unreadable.jsonl"), "w") as f:
        for r in rows:
            f.write(json.dumps(r) + "\n")
    print("materials read:", len(rows), "of", len(want), "| shaders:", len(os.listdir(os.path.join(a.out, "shaders"))))


if __name__ == "__main__":
    main()
