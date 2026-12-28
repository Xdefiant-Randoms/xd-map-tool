"""Read-only lighting capture for Black Ops Cold War, Nuketown '84 (mp_nuketown6).

Access: OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION) + ReadProcessMemory only, through cw_mem.Game.
No writes, no threads, no hooks. Total read ~ 4.3 MB (lighting span) + 24.7 MB (image pool) + small.

Usage:  python capture_lighting.py OUT_DIR [--gfxmap]   (the map tool's Capture page: <capture>/lighting)
  --gfxmap  also dumps every gfx_map pointer target (gap-sized, <= 250 MB); the heavy part, run once.

How things were found (all READ from live memory):
  gfx_map (pool 0x1B, 7976 B)  +0x1D18 -> lighting asset (pool 0xAA, 472 B, name hash 0x74E4B4665632B5BE)
  lighting asset  +0x38 count(2) / +0x40 ptr  -> 2 sun volumes, 0x26A0 B each (4 states of 0x824 B at +0x4C)
                  +0x08/+0x10 27 lights (688 B), +0x60/+0x68 139 GUIDs
  sun volume +0x2340 descriptor (88 B): count(139) +0x08 ptr[139] -> image slot per probe (reflection cubemap),
                  +0x10 -> probes (376 B), +0x18 -> influence bounds (604 B)
  Asset name hash = FNV-1a 64 (basis 0xCBF29CE484222325, prime 0x100000001B3) of the lower-cased name, & 0x7FFF...F.
  Image slot (pool 0x10, 208 B): +0x00 hash, +0x28 pixel ptr (usually unreadable GPU VA), +0x98 u32 bytes, +0x9C u32 DXGI fmt,
                  +0xA0 u16 width,height,depth.
Outputs (OUT_DIR):
  gfx_map_header.bin lighting_asset.bin lighting_span.bin (+ span_base in meta.json) sun_volumes_live.bin
  sun_volumes.json  probes.json  images.json  resident/<name>.bin  lighting_summary.json  meta.json
"""
import sys, os, json, struct, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cw_mem

args = [a for a in sys.argv[1:] if not a.startswith('--')]
if not args:
    sys.exit(__doc__)
OUT = os.path.abspath(args[0])
DO_GFXMAP = '--gfxmap' in sys.argv
IMAGES_LIST = os.path.join(os.path.dirname(OUT), 'world', 'images_list.json')
os.makedirs(os.path.join(OUT, 'resident'), exist_ok=True)

M64 = (1 << 64) - 1
def name_hash(s):
    h = 0xcbf29ce484222325
    for c in s.lower().encode():
        h = ((h ^ c) * 0x100000001b3) & M64
    return h & 0x7fffffffffffffff

g = cw_mem.Game()
pools = {}
for i in range(0x100):
    p = g.pool(i)
    if p and p['pool'] and p['item_size'] and p['capacity']:
        pools[i] = p
def pool_slot(a):
    for i, p in pools.items():
        if p['pool'] <= a < p['pool'] + p['item_size'] * p['capacity']:
            return i, (a - p['pool']) // p['item_size']

gm = g.gfx_map()
hdr = g.read(gm, cw_mem.GFX_MAP_SIZE)
open(os.path.join(OUT, 'gfx_map_header.bin'), 'wb').write(hdr)
lslot = struct.unpack_from('<Q', hdr, 0x1D18)[0]
ld = g.read(lslot, 472)
open(os.path.join(OUT, 'lighting_asset.bin'), 'wb').write(ld)
heap = [struct.unpack_from('<Q', ld, o)[0] for o in range(0, 472, 8)]
heap = [q for q in heap if 0x10000 < q < 0x7fffffffffff and not pool_slot(q)]
lo, hi = min(heap), max(heap)
r = g.region(lo)
span_lo = lo & ~0xFFF
span_hi = min(hi + 1024 * 1024, r[0] + r[1], span_lo + 16 * 1024 * 1024)
span = g.read(span_lo, span_hi - span_lo)
open(os.path.join(OUT, 'lighting_span.bin'), 'wb').write(span)
def S(addr, n):
    o = addr - span_lo
    return span[o:o + n]
sv_ptr = struct.unpack_from('<Q', ld, 0x40)[0]
sv_cnt = struct.unpack_from('<I', ld, 0x38)[0]
open(os.path.join(OUT, 'sun_volumes_live.bin'), 'wb').write(S(sv_ptr, sv_cnt * 0x26A0))

ip = pools[0x10]
free = g.free_slots(ip)
pool_bytes = g.read(ip['pool'], ip['item_size'] * ip['capacity'])
hash_slot = {}
for i in range(ip['capacity']):
    if ip['pool'] + i * ip['item_size'] in free:
        continue
    hash_slot[struct.unpack_from('<Q', pool_bytes, i * 208)[0]] = i
names = []
try:
    names = [x['name'] for x in json.load(open(IMAGES_LIST))['assets']]
except Exception:
    pass
cand = [n for n in names if n.startswith('volume') or 'skybox' in n]
slot_name = {}
for n in cand:
    s = hash_slot.get(name_hash(n))
    if s is not None:
        slot_name[s] = n

def image_info(slot, want_resident=True):
    addr = ip['pool'] + slot * 208
    b = g.read(addr, 208)
    w, h, d, m = struct.unpack_from('<4H', b, 0xA0)
    size, fmt = struct.unpack_from('<II', b, 0x98)
    p28 = struct.unpack_from('<Q', b, 0x28)[0]
    info = dict(slot=slot, addr=hex(addr), name=slot_name.get(slot), hash=hex(struct.unpack_from('<Q', b, 0)[0]),
                width=w, height=h, depth=d, bytes=size, dxgi_format=fmt, p28=hex(p28),
                resident=bool(size and size < (1 << 22) and g.readable(p28, size)))
    if want_resident and info['resident'] and info['name']:
        data = g.read(p28, size)
        if data:
            open(os.path.join(OUT, 'resident', info['name'] + '.bin'), 'wb').write(data)
    return info

STATE0, STRIDE = 0x4C, 0x824
def f32(b, o): return struct.unpack_from('<f', b, o)[0]
def u32(b, o): return struct.unpack_from('<I', b, o)[0]
volumes = []
for v in range(sv_cnt):
    vb = S(sv_ptr + v * 0x26A0, 0x26A0)
    vol = dict(index=v, addr=hex(sv_ptr + v * 0x26A0),
               header_dwords_0_4=[u32(vb, o) for o in range(0, 0x10, 4)],
               blend_a=f32(vb, 0x10), blend_b=f32(vb, 0x14),
               global_probe_origin=[f32(vb, 0x24), f32(vb, 0x28), f32(vb, 0x2C)], states=[])
    for k in range(4):
        B = STATE0 + k * STRIDE
        nm = vb[B + 0x28:B + 0x28 + 0x40].split(b'\0')[0].decode('latin1')
        st = dict(index=k, sky_name=nm, angle0=f32(vb, B), angle1=f32(vb, B + 4),
                  sun_rgb=[f32(vb, B + 0x10), f32(vb, B + 0x14), f32(vb, B + 0x18)], sun_intensity=f32(vb, B + 0x1C),
                  sky_tint_rgb=[f32(vb, B + 0x7AC), f32(vb, B + 0x7B0), f32(vb, B + 0x7B4)],
                  atmosphere=dict(planet_radius_m=f32(vb, B + 0x548), top_radius_m=f32(vb, B + 0x544), inch_per_m=f32(vb, B + 0x538)),
                  raw_hex=vb[B:B + STRIDE].hex())
        vol['states'].append(st)
    sky = []
    for k, (oa, ob, oc) in enumerate(((0x24E0, 0x24F8, 0x2500), (0x2508, 0x2520, 0x2528), (0x2530, 0x2548, 0x2550), (0x2558, 0x2570, 0x2578))):
        qa, qb, qc = (struct.unpack_from('<Q', vb, o)[0] for o in (oa, ob, oc))
        ent = dict(state=k, material_ptr=hex(qa), image_ptr=hex(qb), other_ptr=hex(qc))
        ps = pool_slot(qb) if qb else None
        if ps and ps[0] == 0x10:
            ent['image'] = image_info(ps[1], want_resident=False)
        sky.append(ent)
    vol['sky_triples'] = sky
    volumes.append(vol)
json.dump(volumes, open(os.path.join(OUT, 'sun_volumes.json'), 'w'), indent=1)

vb0 = S(sv_ptr, 0x26A0)
cnt = u32(vb0, 0x2340)
img_arr = struct.unpack_from('<Q', vb0, 0x2348)[0]
probes_ptr = struct.unpack_from('<Q', vb0, 0x2350)[0]
bounds_ptr = struct.unpack_from('<Q', vb0, 0x2358)[0]
img_ptrs = struct.unpack_from('<%dQ' % cnt, S(img_arr, cnt * 8))
probes = []
images = {}
for i in range(cnt):
    r_ = S(probes_ptr + i * 376, 376)
    ax = [[f32(r_, 0x68 + 12 * a + 4 * c) for c in range(3)] for a in range(3)]
    emin = [f32(r_, 0x8C + 4 * c) for c in range(3)]
    emax = [f32(r_, 0x98 + 4 * c) for c in range(3)]
    origin = [f32(r_, 0x5C + 4 * c) for c in range(3)]
    ps = pool_slot(img_ptrs[i])
    rec = dict(index=i, guid=u32(r_, 0x148), origin=origin, axes=ax, extent_neg=emin, extent_pos=emax,
               box_size=[emin[c] + emax[c] for c in range(3)], box_center=[f32(r_, 0xA4 + 4 * c) for c in range(3)],
               bound_radius=f32(r_, 0xB0), grid_cells_nx_ny_nz=[u32(r_, 0xBC), u32(r_, 0xC0), u32(r_, 0xC4)],
               grid_max_nxny=u32(r_, 0xB8),
               bounds_first=struct.unpack_from('<H', r_, 0x58)[0], bounds_count=struct.unpack_from('<H', r_, 0x5A)[0],
               ambient_scale=f32(r_, 0x00), ambient_tint_rgb=[f32(r_, 0x04), f32(r_, 0x08), f32(r_, 0x0C)],
               uvw_scale_mip0_1_2=[[f32(r_, 0x10 + 12 * m + 4 * c) for c in range(3)] for m in range(3)],
               uvw_bias_mip0_1_2=[[f32(r_, 0x34 + 12 * m + 4 * c) for c in range(3)] for m in range(3)],
               reflection_image_slot=ps[1] if ps else None)
    for kind in ('gi_xyz_texture_mip0', 'gi_xyz_texture_mip1', 'gi_xyz_texture_mip2', 'reflection_probes'):
        n = 'volume0_state0_%s_b371190c_%s' % (kind, ('%d' if kind == 'reflection_probes' else '%x') % i)
        s = hash_slot.get(name_hash(n))
        if s is not None:
            slot_name[s] = n
            images[n] = image_info(s)
    rec['gi_images'] = ['volume0_state0_gi_xyz_texture_mip%d_b371190c_%x' % (m, i) for m in range(3)]
    rec['reflection_image'] = 'volume0_state0_reflection_probes_b371190c_%d' % i
    probes.append(rec)
nb = max((p['bounds_first'] + p['bounds_count'] for p in probes), default=0)
bounds = []
for j in range(nb):
    b = S(bounds_ptr + j * 604, 604)
    bounds.append(dict(index=j, origin=[f32(b, c * 4) for c in range(3)],
                       axes=[[f32(b, 0x0C + 12 * a + 4 * c) for c in range(3)] for a in range(3)],
                       inner_min=[f32(b, 0x30 + 4 * c) for c in range(3)], inner_max=[f32(b, 0x3C + 4 * c) for c in range(3)],
                       blend_min=[f32(b, 0x48 + 4 * c) for c in range(3)], blend_max=[f32(b, 0x54 + 4 * c) for c in range(3)],
                       plane_count=u32(b, 0x60), role=b[0x258]))
json.dump(dict(volume=0, state=0, probes=probes, bounds=bounds), open(os.path.join(OUT, 'probes.json'), 'w'), indent=1)

sky_images = {}
for n in ('i_mtl_skybox_mp_nuketow6_override', 'i_mtl_skybox_mp_nuketow6_xmas_override', 'i_skybox_default_day', 'skybox_default_black'):
    s = hash_slot.get(name_hash(n))
    if s is not None:
        slot_name[s] = n
        sky_images[n] = image_info(s)
lighting_images = []
for off in (0x70, 0x78, 0x80, 0x88):
    q = struct.unpack_from('<Q', ld, off)[0]
    ps = pool_slot(q)
    if ps and ps[0] == 0x10:
        lighting_images.append(dict(lighting_off=off, **image_info(ps[1], want_resident=False)))
json.dump(dict(gi_and_reflection=images, sky=sky_images, lighting_asset_images=lighting_images),
          open(os.path.join(OUT, 'images.json'), 'w'), indent=1)

def travel_dir(yaw, pitch):
    y, p = math.radians(yaw), math.radians(pitch)
    return [math.cos(p) * math.cos(y), math.cos(p) * math.sin(y), -math.sin(p)]
s0 = volumes[0]['states'][0]
summary = dict(
    map='mp_nuketown6', volume=0, state=0, sky_name=s0['sky_name'],
    sun_angles_deg_yaw_pitch=[s0['angle0'], s0['angle1']],
    sun_travel_dir_inferred=travel_dir(s0['angle0'], s0['angle1']),
    dir_to_sun_inferred=[-x for x in travel_dir(s0['angle0'], s0['angle1'])],
    sun_rgb=s0['sun_rgb'], sun_intensity=s0['sun_intensity'], sky_tint_rgb=s0['sky_tint_rgb'],
    sky_image='i_mtl_skybox_mp_nuketow6_override',
    probe_count=len(probes), global_probe_origin=volumes[0]['global_probe_origin'])
json.dump(summary, open(os.path.join(OUT, 'lighting_summary.json'), 'w'), indent=1)
meta = dict(pid=g.pid, exe=g.exe, base=hex(g.base), gfx_map=hex(gm), lighting_slot=hex(lslot), span_base=hex(span_lo),
            span_size=len(span), sun_volume_array=hex(sv_ptr), image_pool=dict(base=hex(ip['pool']), loaded=ip['loaded']),
            resident_gi_images=sorted(n for n, v in images.items() if v['resident']))
json.dump(meta, open(os.path.join(OUT, 'meta.json'), 'w'), indent=1)
print('probes', len(probes), 'bounds', len(bounds), 'gi/refl images', len(images), 'resident', len(meta['resident_gi_images']))
print(json.dumps(summary, indent=1))
