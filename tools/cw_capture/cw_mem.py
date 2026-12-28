import ctypes
import ctypes.wintypes as wt
import struct

PROCESS_VM_READ = 0x0010
PROCESS_QUERY_INFORMATION = 0x0400
TH32CS_SNAPPROCESS = 0x2
TH32CS_SNAPMODULE = 0x8
TH32CS_SNAPMODULE32 = 0x10
MEM_COMMIT = 0x1000
PAGE_NOACCESS = 0x01
PAGE_GUARD = 0x100

EXE = 'BlackOpsColdWar.exe'
POOL_TABLE_RVA = 0x123E2E70
GFX_MAP_POOL = 0x1B
GFX_MAP_SIZE = 7976

k32 = ctypes.WinDLL('kernel32', use_last_error=True)


class PROCESSENTRY32W(ctypes.Structure):
    _fields_ = [('dwSize', wt.DWORD), ('cntUsage', wt.DWORD), ('th32ProcessID', wt.DWORD),
                ('th32DefaultHeapID', ctypes.c_void_p), ('th32ModuleID', wt.DWORD), ('cntThreads', wt.DWORD),
                ('th32ParentProcessID', wt.DWORD), ('pcPriClassBase', ctypes.c_long), ('dwFlags', wt.DWORD),
                ('szExeFile', ctypes.c_wchar * 260)]


class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [('dwSize', wt.DWORD), ('th32ModuleID', wt.DWORD), ('th32ProcessID', wt.DWORD),
                ('GlblcntUsage', wt.DWORD), ('ProccntUsage', wt.DWORD), ('modBaseAddr', ctypes.c_void_p),
                ('modBaseSize', wt.DWORD), ('hModule', wt.HMODULE), ('szModule', ctypes.c_wchar * 256),
                ('szExePath', ctypes.c_wchar * 260)]


class MEMORY_BASIC_INFORMATION(ctypes.Structure):
    _fields_ = [('BaseAddress', ctypes.c_void_p), ('AllocationBase', ctypes.c_void_p), ('AllocationProtect', wt.DWORD),
                ('PartitionId', wt.WORD), ('RegionSize', ctypes.c_size_t), ('State', wt.DWORD),
                ('Protect', wt.DWORD), ('Type', wt.DWORD)]


k32.CreateToolhelp32Snapshot.restype = wt.HANDLE
for _fn in (k32.Process32FirstW, k32.Process32NextW, k32.Module32FirstW, k32.Module32NextW):
    _fn.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
k32.CloseHandle.argtypes = [ctypes.c_void_p]
k32.OpenProcess.restype = wt.HANDLE
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.VirtualQueryEx.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.POINTER(MEMORY_BASIC_INFORMATION), ctypes.c_size_t]
k32.VirtualQueryEx.restype = ctypes.c_size_t


def is_game_exe(exe, name=EXE):
    exe, stem = exe.lower(), name.lower()[:-4]
    return exe.endswith('.exe') and exe.startswith(stem) and 'crashhandler' not in exe


def find_pid(name=EXE):
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    entry = PROCESSENTRY32W()
    entry.dwSize = ctypes.sizeof(entry)
    try:
        ok = k32.Process32FirstW(snap, ctypes.byref(entry))
        while ok:
            if is_game_exe(entry.szExeFile, name):
                return entry.th32ProcessID, entry.szExeFile
            ok = k32.Process32NextW(snap, ctypes.byref(entry))
    finally:
        k32.CloseHandle(snap)
    return None, None


class Game:
    def __init__(self, name=EXE):
        self.pid, self.exe = find_pid(name)
        if not self.pid:
            raise SystemExit(f'{name} is not running')
        self.handle = k32.OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, False, self.pid)
        if not self.handle:
            raise SystemExit(f'OpenProcess failed: {ctypes.get_last_error()}')
        self.base, self.size = self._module(self.exe)

    def _module(self, name):
        snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, self.pid)
        entry = MODULEENTRY32W()
        entry.dwSize = ctypes.sizeof(entry)
        try:
            ok = k32.Module32FirstW(snap, ctypes.byref(entry))
            while ok:
                if entry.szModule.lower() == name.lower():
                    return entry.modBaseAddr, entry.modBaseSize
                ok = k32.Module32NextW(snap, ctypes.byref(entry))
        finally:
            k32.CloseHandle(snap)
        raise SystemExit(f'module {name} not found')

    def read(self, address, size):
        buf = ctypes.create_string_buffer(size)
        got = ctypes.c_size_t()
        if not k32.ReadProcessMemory(self.handle, ctypes.c_void_p(address), buf, size, ctypes.byref(got)) or got.value != size:
            return None
        return buf.raw

    def region(self, address):
        info = MEMORY_BASIC_INFORMATION()
        if not k32.VirtualQueryEx(self.handle, ctypes.c_void_p(address), ctypes.byref(info), ctypes.sizeof(info)):
            return None
        if info.State != MEM_COMMIT or info.Protect & (PAGE_NOACCESS | PAGE_GUARD):
            return None
        return info.BaseAddress, info.RegionSize, info.Protect

    def readable(self, address, size=1):
        r = self.region(address) if address else None
        return bool(r) and address + size <= r[0] + r[1]

    def u32(self, a):
        b = self.read(a, 4)
        return struct.unpack('<I', b)[0] if b else None

    def u64(self, a):
        b = self.read(a, 8)
        return struct.unpack('<Q', b)[0] if b else None

    def cstr(self, a, limit=256):
        b = self.read(a, limit)
        if not b:
            return None
        end = b.find(b'\0')
        return b[:end if end >= 0 else limit].decode('latin1')

    def pool(self, index, table_rva=POOL_TABLE_RVA):
        d = self.read(self.base + table_rva + index * 0x20, 32)
        if not d:
            return None
        pool, item_size, capacity, _zero, loaded, free_head = struct.unpack('<QIIIIQ', d)
        return dict(pool=pool, item_size=item_size, capacity=capacity, loaded=loaded, free_head=free_head)

    def free_slots(self, p):
        free, node, guard = set(), p['free_head'], 0
        while node and guard < p['capacity'] + 1:
            free.add(node)
            node = self.u64(node)
            guard += 1
        return free

    def live_slots(self, p):
        free = self.free_slots(p)
        for i in range(p['capacity']):
            slot = p['pool'] + i * p['item_size']
            if slot not in free:
                yield i, slot

    def gfx_map(self):
        p = self.pool(GFX_MAP_POOL)
        if not p or p['item_size'] != GFX_MAP_SIZE:
            raise SystemExit(f'gfx_map pool descriptor not where expected (got {p}); the build changed - re-derive POOL_TABLE_RVA')
        slots = list(self.live_slots(p))
        if not slots:
            raise SystemExit('no gfx_map loaded - load into the map first')
        return slots[0][1]
