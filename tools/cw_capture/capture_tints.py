#!/usr/bin/env python3
import argparse, ctypes, ctypes.wintypes as wt, json, math, os, re, struct, sys, collections

MASK60 = 0x0FFFFFFFFFFFFFFF
SEM_TINTMASK = 0x199A03D3
SEM_COLORMAP = 0xA0AB1041
POOL_RVA = 0x123E2E70
MATERIAL_POOL, MODEL_POOL, IMAGE_POOL = 0x0A, 0x06, 0x10
POOL_SIG = re.compile(rb"\x40\x53\x48\x83\xEC.\x0F\xB6.\x48\x8D\x05....\x48\xC1\xE2\x05", re.S)
MODELS_ROOT = r"E:\Tools\Tools\Greyhound-kxboo\exports\nuketown84\assets\models"
EVIDENCE = r"E:\Tools\Tools\Greyhound-kxboo\exports\nuketown84\terrain_source\black_ops_cw\dev_tools\terrain_sources\terraingfx_4e4b4665632b5be\2026-10-01_214029_195Z_pid33984_167129828\_source\capture\research"


def fnv60(name):
    h = 0xCBF29CE484222325
    for c in name.lower().encode():
        h = ((h ^ c) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h & MASK60


def u64(b, o): return struct.unpack_from("<Q", b, o)[0]
def u32(b, o): return struct.unpack_from("<I", b, o)[0]


class ProcMem:
    PROCESS_VM_READ, PROCESS_QUERY_INFORMATION = 0x0010, 0x0400

    def __init__(self, pid):
        k = ctypes.WinDLL("kernel32", use_last_error=True)
        k.OpenProcess.restype = wt.HANDLE
        k.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
        k.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
        self.k, self.pid = k, pid
        self.h = k.OpenProcess(self.PROCESS_VM_READ | self.PROCESS_QUERY_INFORMATION, False, pid)
        if not self.h:
            raise OSError("OpenProcess failed (%d)" % ctypes.get_last_error())

    def read(self, addr, n):
        if not addr or n <= 0 or n > (256 << 20):
            return None
        buf = ctypes.create_string_buffer(n)
        got = ctypes.c_size_t(0)
        ok = self.k.ReadProcessMemory(self.h, ctypes.c_void_p(addr), buf, n, ctypes.byref(got))
        if not ok or got.value != n:
            return None
        return buf.raw


def find_process(exe_names):
    class PE(ctypes.Structure):
        _fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ProcessID", wt.DWORD), ("th32DefaultHeapID", ctypes.c_size_t),
                    ("th32ModuleID", wt.DWORD), ("cntThreads", wt.DWORD), ("th32ParentProcessID", wt.DWORD), ("pcPriClassBase", wt.LONG),
                    ("dwFlags", wt.DWORD), ("szExeFile", wt.WCHAR * 260)]
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateToolhelp32Snapshot.restype = wt.HANDLE
    for _fn in (k.Process32FirstW, k.Process32NextW, k.Module32FirstW, k.Module32NextW):
        _fn.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    k.CloseHandle.argtypes = [ctypes.c_void_p]
    snap = k.CreateToolhelp32Snapshot(0x2, 0)
    pe = PE(); pe.dwSize = ctypes.sizeof(PE)
    found = []
    ok = k.Process32FirstW(snap, ctypes.byref(pe))
    while ok:
        if pe.szExeFile.lower() in exe_names:
            found.append(pe.th32ProcessID)
        ok = k.Process32NextW(snap, ctypes.byref(pe))
    k.CloseHandle(snap)
    return found


def module_base(pid):
    class ME(ctypes.Structure):
        _fields_ = [("dwSize", wt.DWORD), ("th32ModuleID", wt.DWORD), ("th32ProcessID", wt.DWORD), ("GlblcntUsage", wt.DWORD),
                    ("ProccntUsage", wt.DWORD), ("modBaseAddr", ctypes.c_void_p), ("modBaseSize", wt.DWORD), ("hModule", wt.HMODULE),
                    ("szModule", wt.WCHAR * 256), ("szExePath", wt.WCHAR * 260)]
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateToolhelp32Snapshot.restype = wt.HANDLE
    for _fn in (k.Process32FirstW, k.Process32NextW, k.Module32FirstW, k.Module32NextW):
        _fn.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    k.CloseHandle.argtypes = [ctypes.c_void_p]
    snap = k.CreateToolhelp32Snapshot(0x8 | 0x10, pid)
    me = ME(); me.dwSize = ctypes.sizeof(ME)
    ok = k.Module32FirstW(snap, ctypes.byref(me))
    base, size = (me.modBaseAddr or 0), me.modBaseSize
    k.CloseHandle(snap)
    return base, size


class EvidenceMem:

    def __init__(self):
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import evidence_lib as ev
        self.ev = ev
        self.spans = []
        self.materials = []
        for m in ev.E["materials"]:
            a = int(m["address"], 16)
            hdr = ev.blob("materials/%s.header.bin" % m["address"])
            if not hdr or len(hdr) < 0x158:
                continue
            self._add(a, hdr)
            self.materials.append((a, hdr))
            self._add(u64(hdr, 0x30), ev.blob("materials/%s.images.bin" % m["address"]))
            pre = ev.blob("materials/%s.instance_prefix.bin" % m["address"])
            self._add(u64(hdr, 0x40), pre)
            if pre:
                self._add(u64(pre, 0), ev.blob("materials/%s.instance_parameters.bin" % m["address"]))
                self._add(u64(pre, 8), ev.blob("materials/%s.instance_references.bin" % m["address"]))
            ts = u64(hdr, 0x28)
            tb = ev.blob("techsets/0x%X.bin" % ts)
            self._add(ts, tb)
            for i in range(18 if tb else 0):
                tp = u64(tb, 24 + 8 * i)
                if not tp:
                    continue
                t = ev.blob("techniques/0x%X.bin" % tp)
                self._add(tp, t)
                if not t:
                    continue
                sp = u64(t, 0x28)
                s = ev.blob("techniques/0x%X.stages.bin" % tp)
                self._add(sp, s)
                if not s:
                    continue
                dp = u64(s, 24)
                d = ev.blob("shaders/0x%X.descriptor.bin" % dp)
                self._add(dp, d)
                f = os.path.join(ev.CAP, "shaders", "0x%X.dxil.bin" % dp)
                if d and os.path.exists(f):
                    self._add(u64(d, 8), open(f, "rb").read())
        self.by_addr = {a: b for a, b in self.spans}

    def _add(self, addr, b):
        if addr and b:
            self.spans.append((addr, b))

    def read(self, addr, n):
        b = self.by_addr.get(addr)
        if b is not None and len(b) >= n:
            return b[:n]
        return None


def plausible_tint(words, o):
    if o < 3 or (o + 1) * 4 > len(words) * 4:
        return None
    fl = struct.unpack_from("<3f", struct.pack("<%dI" % len(words), *words), (o - 3) * 4)
    if all(math.isfinite(f) and -0.001 <= f <= 64.0 for f in fl):
        return fl
    return None


def decode_material(mem, hdr, addr, shader_sink=None, shader_seen=None):
    out = {"material_address": "0x%X" % addr, "name_hash": "0x%X" % (u64(hdr, 0) & MASK60)}
    ts_ptr, tab_ptr, inst_ptr, n_img = u64(hdr, 0x28), u64(hdr, 0x30), u64(hdr, 0x40), hdr[0x148]
    ts = mem.read(ts_ptr, 168)
    out["techset_hash"] = ("0x%X" % u64(ts, 0)) if ts else None
    imgs = mem.read(tab_ptr, n_img * 0x18) if n_img else b""
    images = []
    for i in range(0, len(imgs or b""), 0x18):
        images.append({"ptr": u64(imgs, i), "semantic": u32(imgs, i + 8)})
    out["image_semantics"] = ["0x%08X" % im["semantic"] for im in images]
    pre = mem.read(inst_ptr, 0x30) if inst_ptr else None
    if not pre:
        out["error"] = "instance_unreadable"
        return out
    data_ptr, refs_ptr, wc, rc = u64(pre, 0), u64(pre, 8), u32(pre, 16), u32(pre, 20)
    out.update(word_count=wc, reference_count=rc)
    if not (0 < wc <= 4096 and rc <= 1024):
        out["error"] = "instance_extents_invalid"
        return out
    payload = mem.read(data_ptr, wc * 4)
    refs = mem.read(refs_ptr, rc * 16) if rc else b""
    if payload is None or refs is None:
        out["error"] = "payload_or_refs_unreadable"
        return out
    words = list(struct.unpack("<%dI" % wc, payload))
    out["words"] = ["%08x" % w for w in words]
    ref_list = [(u64(refs, i), u32(refs, i + 8)) for i in range(0, len(refs), 16)]
    out["references"] = [{"ptr": "0x%X" % p, "word": w} for p, w in ref_list]
    sem_ptr = {im["semantic"]: im["ptr"] for im in images}
    tint = None
    tm_ptr = sem_ptr.get(SEM_TINTMASK)
    cm_ptr = sem_ptr.get(SEM_COLORMAP)
    if tm_ptr:
        for p, w in ref_list:
            if p == tm_ptr:
                t = plausible_tint(words, w)
                if t:
                    tint = [round(x, 6) for x in t]
                    out["tintMask_word"] = w
                    break
    if cm_ptr:
        for p, w in ref_list:
            if p == cm_ptr:
                out["colorMap_word"] = w
                break
    out["colorTint"] = tint
    out["colorTint_method"] = "tintMask-rule" if tint else ("no_tintMask_bound" if not tm_ptr else "rule_failed")
    if ts and shader_sink is not None:
        th = u64(ts, 0)
        if th not in shader_seen:
            shader_seen.add(th)
            for p in (13, 14):
                tp = u64(ts, 24 + 8 * p)
                t = mem.read(tp, 0x30) if tp else None
                s = mem.read(u64(t, 0x28), 32) if t else None
                d = mem.read(u64(s, 24), 0x18) if s else None
                if not d:
                    continue
                size = u64(d, 16)
                if 0 < size <= (4 << 20):
                    code = mem.read(u64(d, 8), size)
                    if code:
                        shader_sink("%016x_p%d.dxil" % (th, p), code)
    return out


def locate_pool_dir(mem, base, size):
    cand = base + POOL_RVA
    def ok(a):
        d = mem.read(a, 32 * 0x11)
        if not d:
            return False
        return u32(d, MATERIAL_POOL * 32 + 8) == 0x158 and u32(d, MODEL_POOL * 32 + 8) == 0xE8 and u32(d, IMAGE_POOL * 32 + 8) == 0xD0
    if ok(cand):
        return cand
    off = 0
    while off < size:
        n = min(16 << 20, size - off)
        chunk = mem.read(base + off, n + 32)
        if chunk:
            for m in POOL_SIG.finditer(chunk):
                rel = struct.unpack_from("<i", chunk, m.start() + 12)[0]
                a = base + off + m.start() + 16 + rel
                if ok(a):
                    return a
        off += n
    return None


def target_hashes(root):
    t = {}
    for model in os.listdir(root):
        d = os.path.join(root, model, "_mat_info")
        if not os.path.isdir(d):
            continue
        for fn in os.listdir(d):
            if fn.endswith("_images_failed.txt") or not fn.endswith(".txt"):
                continue
            with open(os.path.join(d, fn), errors="replace") as f:
                first = f.readline().strip()
            name = first.split(": ", 1)[1] if ": " in first else fn[:-4]
            h = int(name[10:], 16) if name.startswith("xmaterial_") else fnv60(name)
            t[h] = name
    return t


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int)
    ap.add_argument("--exe", default="blackopscoldwar.exe")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "capture_out"))
    ap.add_argument("--models-root", default=MODELS_ROOT)
    ap.add_argument("--all", action="store_true", help="dump every loaded material, not only the Nuketown model set")
    ap.add_argument("--selftest-evidence", action="store_true")
    a = ap.parse_args()
    os.makedirs(os.path.join(a.out, "shaders"), exist_ok=True)

    def sink(name, data):
        with open(os.path.join(a.out, "shaders", name), "wb") as f:
            f.write(data)

    targets = {} if a.all else target_hashes(a.models_root)
    names = target_hashes(a.models_root) if os.path.isdir(a.models_root) else {}
    rows, seen_ts = [], set()
    if a.selftest_evidence:
        mem = EvidenceMem()
        for addr, hdr in mem.materials:
            rows.append(decode_material(mem, hdr, addr, sink, seen_ts))
    else:
        pid = a.pid or (find_process({a.exe}) or [None])[0]
        if not pid:
            sys.exit("game process not found; start Cold War, load Nuketown, then rerun")
        mem = ProcMem(pid)
        base, size = module_base(pid)
        pools = locate_pool_dir(mem, base, size)
        if not pools:
            sys.exit("DBAssetPools not located")
        desc = mem.read(pools + MATERIAL_POOL * 32, 32)
        ptr, asz, cap, _, loaded = struct.unpack_from("<QIIII", desc, 0)
        print("material pool %#x asset=%#x capacity=%d loaded=%d" % (ptr, asz, cap, loaded))
        if asz != 0x158:
            sys.exit("unexpected material asset size")
        for first in range(0, cap, 8192):
            cnt = min(8192, cap - first)
            blk = mem.read(ptr + first * asz, cnt * asz)
            if blk is None:
                print("unreadable slots %d..%d" % (first, first + cnt))
                continue
            for i in range(cnt):
                hdr = blk[i * asz:(i + 1) * asz]
                raw = u64(hdr, 0)
                slot = ptr + (first + i) * asz
                if not raw or (ptr <= raw < ptr + cap * asz):
                    continue
                h = raw & MASK60
                if not a.all and h not in targets:
                    continue
                row = decode_material(mem, hdr, slot, sink, seen_ts)
                row["name"] = names.get(h) or targets.get(h) or ("xmaterial_%x" % h)
                rows.append(row)
    with open(os.path.join(a.out, "materials.jsonl"), "w") as f:
        for r in rows:
            f.write(json.dumps(r) + "\n")
    tints = {r["name"]: r["colorTint"] for r in rows if r.get("colorTint") and r.get("name")}
    with open(os.path.join(a.out, "nuketown_tints.json"), "w") as f:
        json.dump(tints, f, indent=1, sort_keys=True)
    c = collections.Counter(r.get("colorTint_method", r.get("error", "?")) for r in rows)
    rep = {"materials": len(rows), "methods": c, "techsets_with_shaders": len(seen_ts)}
    with open(os.path.join(a.out, "report.json"), "w") as f:
        json.dump(rep, f, indent=1, default=dict)
    print(rep)


if __name__ == "__main__":
    main()
