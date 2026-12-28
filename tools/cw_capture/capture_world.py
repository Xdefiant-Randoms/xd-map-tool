#!/usr/bin/env python3
import argparse, ctypes, ctypes.wintypes as wt, json, os, struct, sys, time

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
PROCESS_VM_READ = 0x0010
PROCESS_QUERY_INFORMATION = 0x0400
TH32CS_SNAPPROCESS = 0x2
TH32CS_SNAPMODULE = 0x8
TH32CS_SNAPMODULE32 = 0x10
INVALID = ctypes.c_void_p(-1).value


class PROCESSENTRY32W(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ProcessID", wt.DWORD),
                ("th32DefaultHeapID", ctypes.c_size_t), ("th32ModuleID", wt.DWORD),
                ("cntThreads", wt.DWORD), ("th32ParentProcessID", wt.DWORD),
                ("pcPriClassBase", wt.LONG), ("dwFlags", wt.DWORD), ("szExeFile", wt.WCHAR * 260)]


class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("th32ModuleID", wt.DWORD), ("th32ProcessID", wt.DWORD),
                ("GlblcntUsage", wt.DWORD), ("ProccntUsage", wt.DWORD),
                ("modBaseAddr", ctypes.c_void_p), ("modBaseSize", wt.DWORD),
                ("hModule", wt.HANDLE), ("szModule", wt.WCHAR * 256), ("szExePath", wt.WCHAR * 260)]


k32.CreateToolhelp32Snapshot.restype = wt.HANDLE
for _fn in (k32.Process32FirstW, k32.Process32NextW, k32.Module32FirstW, k32.Module32NextW):
    _fn.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
k32.CloseHandle.argtypes = [ctypes.c_void_p]
k32.OpenProcess.restype = wt.HANDLE
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t,
                                  ctypes.POINTER(ctypes.c_size_t)]
k32.ReadProcessMemory.restype = wt.BOOL


def find_pid(exe="BlackOpsColdWar.exe"):
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    pe = PROCESSENTRY32W(); pe.dwSize = ctypes.sizeof(pe)
    pid = None
    ok = k32.Process32FirstW(snap, ctypes.byref(pe))
    while ok:
        if pe.szExeFile.lower() == exe.lower():
            pid = pe.th32ProcessID; break
        ok = k32.Process32NextW(snap, ctypes.byref(pe))
    k32.CloseHandle(snap)
    return pid


def find_module(pid, name="BlackOpsColdWar.exe"):
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid)
    me = MODULEENTRY32W(); me.dwSize = ctypes.sizeof(me)
    res = None
    ok = k32.Module32FirstW(snap, ctypes.byref(me))
    while ok:
        if me.szModule.lower() == name.lower():
            res = (me.modBaseAddr, me.modBaseSize); break
        ok = k32.Module32NextW(snap, ctypes.byref(me))
    k32.CloseHandle(snap)
    return res


class Mem:
    def __init__(self, pid):
        self.h = k32.OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, False, pid)
        if not self.h:
            raise OSError("OpenProcess failed, err=%d" % ctypes.get_last_error())
        self.bytes_read = 0

    def read(self, addr, size, chunk=1 << 20):
        out = bytearray()
        off = 0
        while off < size:
            n = min(chunk, size - off)
            buf = (ctypes.c_char * n)()
            got = ctypes.c_size_t(0)
            ok = k32.ReadProcessMemory(self.h, ctypes.c_void_p(addr + off), buf, n, ctypes.byref(got))
            if not ok or got.value != n:
                raise OSError("RPM failed @0x%X +0x%X (got %d/%d) err=%d"
                              % (addr + off, n, got.value, n, ctypes.get_last_error()))
            out += buf.raw
            off += n
            self.bytes_read += n
        return bytes(out)

    def try_read(self, addr, size):
        try:
            return self.read(addr, size)
        except OSError:
            return None

    def u32(self, a): return struct.unpack("<I", self.read(a, 4))[0]
    def u64(self, a): return struct.unpack("<Q", self.read(a, 8))[0]


def is_ptr(p):
    return 0x10000 < p < 0x7FFFFFFFFFFF


POOL_TABLE_RVA = 0x123E2E70
GFX_MAP_POOL = 0x1B
POOL_DESC_STRIDE = 0x20
GFX_MAP_ASSET_SIZE = 0x1F28
EXPECTED_MODULE_SIZE = 533062144

H_NAME_HASH = 0x00
H_NAME_PTR = 0x08
H_SURFACE_COUNT = 0x10
H_SUN_VOLUME_COUNT = 0xB0
H_DRAW = 0xD0
D_VERTEX_COUNT = 0x10
D_POS_PTR = 0x18
D_POS_GPU = 0x20
D_NONPOS_PTR = 0x38
D_NONPOS_GPU = 0x40
D_INDEX_COUNT = 0x58
D_INDEX_PTR = 0x60
D_INDEX_GPU = 0x68
H_MODEL_COUNT = 0x178
H_MODEL_PTR = 0x180
H_WORLD_MINS = 0x188
H_DPVS = 0x1B0
H_STATIC_SURF_COUNT = 0x1BC
H_SURF_RANGES = 0x1C0
H_SORTED_SURF_IDX = 0x388
H_SURFACES_PTR = 0x3B0
SURF_STRIDE = 96
SURF_MATERIAL_OFF = 0x48
H_SURF_SORTKEYS = 0x420
H_XMODEL_TABLE_COUNT = 0x400
H_XMODEL_TABLE_PTR = 0x408
H_LUT_MATERIALS = 0x518
H_DECAL_COUNT = 0x578
H_DECAL_PTR = 0x580
DECAL_STRIDE = 216
MATERIAL_READ = 344
IMG_ENTRY = 24
NAME_MASK = 0x0FFFFFFFFFFFFFFF


def pools_and_header(m, base):
    desc = m.read(base + POOL_TABLE_RVA + GFX_MAP_POOL * POOL_DESC_STRIDE, 0x20)
    pool_ptr, asset_size, pool_size, _pad, loaded, free_head = struct.unpack("<QIIIIQ", desc)
    info = dict(pool_ptr=pool_ptr, asset_size=asset_size, pool_size=pool_size, loaded=loaded, free_head=free_head)
    if asset_size != GFX_MAP_ASSET_SIZE:
        raise SystemExit("gfx_map asset size %d != 7976: different build, offsets invalid" % asset_size)
    free, a = set(), free_head
    for _ in range(pool_size + 1):
        if not (pool_ptr <= a < pool_ptr + pool_size * asset_size): break
        free.add((a - pool_ptr) // asset_size)
        a = m.u64(a)
    used = [s for s in range(pool_size) if s not in free]
    info["free_slots"] = sorted(free); info["used_slots"] = used
    if not used:
        raise SystemExit("no loaded gfx_map slot; load a map first")
    slot = used[0]
    addr = pool_ptr + slot * asset_size
    return info, slot, addr, m.read(addr, asset_size)


def u32(b, o): return struct.unpack_from("<I", b, o)[0]
def u64(b, o): return struct.unpack_from("<Q", b, o)[0]


def parse_materials(m, ptrs):
    out = {}
    for p in sorted(ptrs):
        if not is_ptr(p): continue
        b = m.try_read(p, MATERIAL_READ)
        if not b: out["0x%X" % p] = {"error": "unreadable"}; continue
        name_hash = u64(b, 0) & NAME_MASK
        techset_ptr, imgtab_ptr = u64(b, 0x28), u64(b, 0x30)
        img_count = b[MATERIAL_READ - 16]
        techset = m.try_read(techset_ptr, 8) if is_ptr(techset_ptr) else None
        images = []
        if is_ptr(imgtab_ptr) and 0 < img_count < 64:
            tab = m.try_read(imgtab_ptr, img_count * IMG_ENTRY) or b""
            for i in range(len(tab) // IMG_ENTRY):
                ip, sem = struct.unpack_from("<QI", tab, i * IMG_ENTRY)
                ih = m.try_read(ip, 8) if is_ptr(ip) else None
                images.append({"semantic": "0x%08X" % sem,
                               "image_hash": "0x%X" % ((struct.unpack("<Q", ih)[0] & NAME_MASK) if ih else 0)})
        out["0x%X" % p] = {"name_hash": "0x%X" % name_hash,
                           "techset_hash": "0x%X" % (struct.unpack("<Q", techset)[0] if techset else 0),
                           "images": images,
                           "raw344_hex": b.hex()}
    return out


def capture(args):
    pid = args.pid or find_pid()
    if not pid: raise SystemExit("BlackOpsColdWar.exe is not running")
    mod = find_module(pid)
    if not mod: raise SystemExit("main module not found")
    base, size = mod
    if size != EXPECTED_MODULE_SIZE:
        print("WARNING: module size %d != %d (different build?)" % (size, EXPECTED_MODULE_SIZE))
    m = Mem(pid)
    os.makedirs(args.out, exist_ok=True)
    info, slot, haddr, hdr = pools_and_header(m, base)
    print("gfx_map slot %d @0x%X  map hash 0x%X" % (slot, haddr, u64(hdr, 0) & NAME_MASK))

    d = H_DRAW
    vc, ic = u32(hdr, d + D_VERTEX_COUNT), u32(hdr, d + D_INDEX_COUNT)
    pos_p, non_p, idx_p = u64(hdr, d + D_POS_PTR), u64(hdr, d + D_NONPOS_PTR), u64(hdr, d + D_INDEX_PTR)
    gpu = {k: u32(hdr, d + o + 8) for k, o in (("pos", D_POS_GPU), ("nonpos", D_NONPOS_GPU), ("idx", D_INDEX_GPU))}
    checks = {
        "pos_gpu_size_is_12_vc": gpu["pos"] == 12 * vc,
        "nonpos_gpu_size_is_20_vc": gpu["nonpos"] == 20 * vc,
        "idx_gpu_size_is_2_ic": gpu["idx"] == 2 * ic,
        "nonpos_follows_pos_align16": non_p == ((pos_p + 12 * vc + 15) & ~15),
        "idx_follows_nonpos_exact": idx_p == non_p + 20 * vc,
        "ptrs_look_valid": all(map(is_ptr, (pos_p, non_p, idx_p))),
    }
    print("checks:", checks)
    if not all(checks.values()) and not args.force:
        raise SystemExit("layout checks failed; header dumped only (use --force to try reads anyway)")

    surf_cnt_padded = u32(hdr, H_SURFACE_COUNT)
    static_surf = u32(hdr, H_STATIC_SURF_COUNT)
    surf_p = u64(hdr, H_SURFACES_PTR)
    model_n, model_p = u32(hdr, H_MODEL_COUNT), u64(hdr, H_MODEL_PTR)
    decal_n, decal_p = u32(hdr, H_DECAL_COUNT), u64(hdr, H_DECAL_PTR)
    sorted_p, sortkey_p = u64(hdr, H_SORTED_SURF_IDX), u64(hdr, H_SURF_SORTKEYS)
    xm_n, xm_p = u32(hdr, H_XMODEL_TABLE_COUNT), u64(hdr, H_XMODEL_TABLE_PTR)

    def dump(name, addr, n):
        if not (is_ptr(addr) and n): return False
        b = m.try_read(addr, n)
        if b is None: print("  !! %s unreadable" % name); return False
        with open(os.path.join(args.out, name), "wb") as f: f.write(b)
        print("  %-22s %10d bytes @0x%X" % (name, n, addr)); return b

    open(os.path.join(args.out, "header.bin"), "wb").write(hdr)
    pos = dump("draw_pos.bin", pos_p, 12 * vc)
    non = dump("draw_nonpos.bin", non_p, 20 * vc)
    idx = dump("draw_idx.bin", idx_p, 2 * ic)
    surfs = dump("surfaces.bin", surf_p, SURF_STRIDE * surf_cnt_padded)
    dump("models.bin", model_p, 80 * model_n)
    dump("sorted_surf_idx.bin", sorted_p, 2 * static_surf)
    dump("surf_sortkeys.bin", sortkey_p, 8 * static_surf)
    decals = dump("decals.bin", decal_p, DECAL_STRIDE * decal_n)
    dump("xmodel_table.bin", xm_p, 8 * xm_n)

    mats = set()
    if surfs:
        for i in range(static_surf):
            mats.add(u64(surfs, i * SURF_STRIDE + SURF_MATERIAL_OFF))
    if decals:
        for i in range(decal_n):
            for off in (184, 192):
                mats.add(u64(decals, i * DECAL_STRIDE + off))
    mats.discard(0)
    materials = parse_materials(m, mats)
    json.dump(materials, open(os.path.join(args.out, "materials.json"), "w"), indent=1)

    hdr2 = m.read(haddr, GFX_MAP_ASSET_SIZE)
    stable = hdr2 == hdr
    for nm, a, n in (("pos", pos_p, 12 * vc), ("idx", idx_p, 2 * ic)):
        e1 = m.try_read(a + n - 4096, 4096)
        stable &= bool(e1)
    manifest = dict(pid=pid, module_base="0x%X" % base, module_size=size, pool=info, slot=slot,
                    header_addr="0x%X" % haddr, map_hash="0x%X" % (u64(hdr, 0) & NAME_MASK),
                    vertex_count=vc, index_count=ic, surface_count_padded=surf_cnt_padded,
                    static_surface_count=static_surf, model_count=model_n, decal_count=decal_n,
                    xmodel_table_count=xm_n, checks=checks, header_stable=stable,
                    ptrs=dict(pos="0x%X" % pos_p, nonpos="0x%X" % non_p, idx="0x%X" % idx_p,
                              surfaces="0x%X" % surf_p, models="0x%X" % model_p, decals="0x%X" % decal_p),
                    bytes_read=m.bytes_read, utc=time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()))
    json.dump(manifest, open(os.path.join(args.out, "manifest.json"), "w"), indent=1)
    print("done, %.1f MB read, header_stable=%s" % (m.bytes_read / 1e6, stable))


def f16(h):
    s = -1.0 if h & 0x8000 else 1.0
    e, f = (h >> 10) & 31, h & 1023
    if e == 0: return s * f * 2.0 ** -24
    if e == 31: return float("nan") if f else s * float("inf")
    return s * (1 + f / 1024.0) * 2.0 ** (e - 15)


def unpack_1010102(v):
    return tuple(((v >> sh) & 0x3FF) - 512 for sh in (0, 10, 20))


def discover_layout(surfs, n, vc, ic):
    recs = [surfs[i * SURF_STRIDE:(i + 1) * SURF_STRIDE] for i in range(n)]
    U = lambda r, o: struct.unpack_from("<I", r, o)[0]
    H = lambda r, o: struct.unpack_from("<H", r, o)[0]
    res = {}
    cand0 = [o for o in range(0, 0x48, 4) if all(U(r, o) % 12 == 0 and U(r, o) // 12 < vc for r in recs)]
    cand1 = [o for o in range(0, 0x48, 4) if all(U(r, o) % 20 == 0 and U(r, o) // 20 < vc for r in recs)]
    pairs = [(a, b) for a in cand0 for b in cand1 if a != b and all(U(r, a) // 12 == U(r, b) // 20 for r in recs)
             and any(U(r, a) for r in recs)]
    res["vd0_candidates"], res["vd1_candidates"], res["vd0_vd1_pairs"] = cand0, cand1, pairs
    best = []
    for o in range(0, 0x48, 2):
        t = sum(H(r, o) for r in recs)
        if t * 3 == ic: best.append(o)
    res["tricount_u16_offsets_sum_matches_index_count"] = best
    bases = []
    for tc in best:
        for o in range(0, 0x48, 4):
            order = sorted(recs, key=lambda r: U(r, o))
            ok, acc = True, 0
            for r in order:
                if U(r, o) != acc: ok = False; break
                acc += 3 * H(r, tc)
            if ok: bases.append((tc, o))
    res["baseindex_candidates(tri_off,base_off)"] = bases
    return res


def analyze(args):
    D = args.dir
    man = json.load(open(os.path.join(D, "manifest.json")))
    vc, ic, n = man["vertex_count"], man["index_count"], man["static_surface_count"]
    surfs = open(os.path.join(D, "surfaces.bin"), "rb").read()
    lay = discover_layout(surfs, n, vc, ic)
    print(json.dumps(lay, indent=1))
    json.dump(lay, open(os.path.join(D, "surface_layout_discovery.json"), "w"), indent=1)
    if not lay["baseindex_candidates(tri_off,base_off)"] or not lay["vd0_candidates"]:
        print("layout not resolved automatically; inspect surfaces.bin by hand (96 B records, material @+0x48)")
        return
    tri_off, base_off = lay["baseindex_candidates(tri_off,base_off)"][0]
    vd0_off = (lay["vd0_vd1_pairs"][0][0] if lay["vd0_vd1_pairs"] else lay["vd0_candidates"][0])
    names = json.load(open(args.names)) if args.names else {}
    mats = json.load(open(os.path.join(D, "materials.json")))
    pos = open(os.path.join(D, "draw_pos.bin"), "rb").read()
    non = open(os.path.join(D, "draw_nonpos.bin"), "rb").read()
    idx = open(os.path.join(D, "draw_idx.bin"), "rb").read()
    sample = range(0, vc, max(1, vc // 2000))
    okf = sum(1 for i in sample if all(abs(x) < 1e4 for x in struct.unpack_from("<2f", non, i * 20 + 4)))
    uv_mode = args.uv or ("float" if okf >= 0.99 * len(sample) else "half")
    print("uv mode:", uv_mode)
    obj = os.path.join(D, "world_surfaces.obj")
    with open(obj, "w") as f:
        f.write("# CW world surfaces, %d verts, %d tris\n" % (vc, ic // 3))
        for i in range(vc):
            x, y, z = struct.unpack_from("<3f", pos, i * 12); f.write("v %.4f %.4f %.4f\n" % (x, y, z))
        for i in range(vc):
            if uv_mode == "float": u, v = struct.unpack_from("<2f", non, i * 20 + 4)
            else: u, v = (f16(h) for h in struct.unpack_from("<2H", non, i * 20 + 4))
            f.write("vt %.5f %.5f\n" % (u, 1.0 - v))
        for i in range(vc):
            nx, ny, nz = (c / 511.0 for c in unpack_1010102(struct.unpack_from("<I", non, i * 20 + 12)[0]))
            f.write("vn %.4f %.4f %.4f\n" % (nx, ny, nz))
        for s in range(n):
            r = surfs[s * SURF_STRIDE:(s + 1) * SURF_STRIDE]
            mp = struct.unpack_from("<Q", r, SURF_MATERIAL_OFF)[0]
            mh = mats.get("0x%X" % mp, {}).get("name_hash", "0x0")
            nm = names.get(mh, names.get(mh.lower(), "xmaterial_" + mh[2:].lower()))
            f.write("o surf_%d\nusemtl %s\n" % (s, nm))
            tris = struct.unpack_from("<H", r, tri_off)[0]
            base = struct.unpack_from("<I", r, base_off)[0]
            bv = struct.unpack_from("<I", r, vd0_off)[0] // 12
            ind = struct.unpack_from("<%dH" % (3 * tris), idx, 2 * base)
            for t in range(tris):
                a, b, c = (bv + ind[3 * t + k] + 1 for k in range(3))
                f.write("f %d/%d/%d %d/%d/%d %d/%d/%d\n" % (a, a, a, b, b, b, c, c, c))
    print("wrote", obj)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    sp = ap.add_subparsers(dest="cmd", required=True)
    c = sp.add_parser("capture"); c.add_argument("--out", required=True); c.add_argument("--pid", type=int)
    c.add_argument("--force", action="store_true")
    a = sp.add_parser("analyze"); a.add_argument("dir"); a.add_argument("--names"); a.add_argument("--uv", choices=["float", "half"])
    args = ap.parse_args()
    capture(args) if args.cmd == "capture" else analyze(args)
