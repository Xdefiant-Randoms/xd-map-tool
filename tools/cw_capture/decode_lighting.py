import sys, os, json, struct, math

OUT = sys.argv[1] if len(sys.argv) > 1 else r'E:\Tools\Tools\Greyhound-kxboo\exports\nuketown84\lighting'
IMAGES_LIST = r'E:\Tools\Tools\Greyhound-kxboo\exports\nuketown84\images_list.json'
M64 = (1 << 64) - 1
def name_hash(s):
    h = 0xcbf29ce484222325
    for c in s.lower().encode():
        h = ((h ^ c) * 0x100000001b3) & M64
    return h & 0x7fffffffffffffff

meta = json.load(open(os.path.join(OUT, 'meta.json')))
span = open(os.path.join(OUT, 'lighting_span.bin'), 'rb').read()
span_lo = int(meta['span_base'], 16)
ld = open(os.path.join(OUT, 'lighting_asset.bin'), 'rb').read()
pool = open(os.path.join(OUT, 'image_pool_0x10.bin'), 'rb').read()
pm = json.load(open(os.path.join(OUT, 'image_pool_0x10.json')))
pbase = int(pm['pool'], 16); free = set(pm['free'])
def S(addr, n):
    o = addr - span_lo
    return span[o:o + n]
def f32(b, o): return struct.unpack_from('<f', b, o)[0]
def u32(b, o): return struct.unpack_from('<I', b, o)[0]

hash_slot = {}
for i in range(pm['capacity']):
    if pbase + i * 208 in free:
        continue
    hash_slot[struct.unpack_from('<Q', pool, i * 208)[0]] = i
names = [x['name'] for x in json.load(open(IMAGES_LIST))['assets']]
slot_name = {}
for n in names:
    if n.startswith('volume') or 'skybox' in n:
        s = hash_slot.get(name_hash(n))
        if s is not None:
            slot_name[s] = n
slot_dump = open(os.path.join(OUT, 'image_slots.bin'), 'wb')
slot_index = []
def image_info(slot):
    b = pool[slot * 208:(slot + 1) * 208]
    slot_dump.write(b); slot_index.append(slot)
    w, h, d, m = struct.unpack_from('<4H', b, 0xA0)
    size, fmt = struct.unpack_from('<II', b, 0x98)
    return dict(slot=slot, addr=hex(pbase + slot * 208), name=slot_name.get(slot), hash=hex(struct.unpack_from('<Q', b, 0)[0]),
                width=w, height=h, depth=d, bytes=size, dxgi_format=fmt, pixel_ptr_p28=hex(struct.unpack_from('<Q', b, 0x28)[0]),
                slot_offset_in_image_slots_bin=(len(slot_index) - 1) * 208)
def slot_of_ptr(q):
    if pbase <= q < pbase + pm['capacity'] * 208:
        return (q - pbase) // 208

sv_ptr = struct.unpack_from('<Q', ld, 0x40)[0]
sv_cnt = u32(ld, 0x38)
STATE0, STRIDE = 0x4C, 0x824
volumes = []
for v in range(sv_cnt):
    vb = S(sv_ptr + v * 0x26A0, 0x26A0)
    vol = dict(index=v, addr=hex(sv_ptr + v * 0x26A0), header_dwords_0_4=[u32(vb, o) for o in range(0, 0x10, 4)],
               blend_a=f32(vb, 0x10), blend_b=f32(vb, 0x14),
               global_probe_origin=[f32(vb, 0x24), f32(vb, 0x28), f32(vb, 0x2C)], states=[])
    for k in range(4):
        B = STATE0 + k * STRIDE
        nm = vb[B + 0x28:B + 0x28 + 0x40].split(b'\0')[0].decode('latin1')
        vol['states'].append(dict(
            index=k, sky_name=nm, angle0=f32(vb, B), angle1=f32(vb, B + 4),
            sun_rgb=[f32(vb, B + 0x10), f32(vb, B + 0x14), f32(vb, B + 0x18)], sun_intensity=f32(vb, B + 0x1C),
            sky_tint_rgb=[f32(vb, B + 0x7AC), f32(vb, B + 0x7B0), f32(vb, B + 0x7B4)],
            atmosphere=dict(planet_radius_m=f32(vb, B + 0x548), top_radius_m=f32(vb, B + 0x544), inch_per_m=f32(vb, B + 0x538)),
            raw_hex=vb[B:B + STRIDE].hex()))
    sky = []
    for k, (oa, ob, oc) in enumerate(((0x24E0, 0x24F8, 0x2500), (0x2508, 0x2520, 0x2528), (0x2530, 0x2548, 0x2550), (0x2558, 0x2570, 0x2578))):
        qa, qb, qc = (struct.unpack_from('<Q', vb, o)[0] for o in (oa, ob, oc))
        ent = dict(state=k, material_ptr=hex(qa), image_ptr=hex(qb), other_ptr=hex(qc))
        s = slot_of_ptr(qb) if qb else None
        if s is not None:
            ent['image'] = image_info(s)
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
probes, images = [], {}
for i in range(cnt):
    r = S(probes_ptr + i * 376, 376)
    ax = [[f32(r, 0x68 + 12 * a + 4 * c) for c in range(3)] for a in range(3)]
    emin = [f32(r, 0x8C + 4 * c) for c in range(3)]
    emax = [f32(r, 0x98 + 4 * c) for c in range(3)]
    probes.append(dict(
        index=i, guid=u32(r, 0x148), origin=[f32(r, 0x5C + 4 * c) for c in range(3)], axes=ax,
        extent_neg=emin, extent_pos=emax, box_size=[emin[c] + emax[c] for c in range(3)],
        box_center=[f32(r, 0xA4 + 4 * c) for c in range(3)], bound_radius=f32(r, 0xB0),
        grid_cells_nx_ny_nz=[u32(r, 0xBC), u32(r, 0xC0), u32(r, 0xC4)], grid_max_nxny=u32(r, 0xB8),
        bounds_first=struct.unpack_from('<H', r, 0x58)[0], bounds_count=struct.unpack_from('<H', r, 0x5A)[0],
        ambient_scale=f32(r, 0x00), ambient_tint_rgb=[f32(r, 0x04), f32(r, 0x08), f32(r, 0x0C)],
        uvw_scale_mip0_1_2=[[f32(r, 0x10 + 12 * m + 4 * c) for c in range(3)] for m in range(3)],
        uvw_bias_mip0_1_2=[[f32(r, 0x34 + 12 * m + 4 * c) for c in range(3)] for m in range(3)],
        gi_images=['volume0_state0_gi_xyz_texture_mip%d_b371190c_%x' % (m, i) for m in range(3)],
        reflection_image='volume0_state0_reflection_probes_b371190c_%d' % i,
        reflection_image_slot_from_pointer=slot_of_ptr(img_ptrs[i])))
    for kind in ('gi_xyz_texture_mip0', 'gi_xyz_texture_mip1', 'gi_xyz_texture_mip2', 'reflection_probes'):
        n = 'volume0_state0_%s_b371190c_%s' % (kind, ('%d' if kind == 'reflection_probes' else '%x') % i)
        s = hash_slot.get(name_hash(n))
        if s is not None:
            slot_name[s] = n
            images[n] = image_info(s)
nb = max(p['bounds_first'] + p['bounds_count'] for p in probes)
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
    s = slot_of_ptr(struct.unpack_from('<Q', ld, off)[0])
    if s is not None:
        lighting_images.append(dict(lighting_off=off, **image_info(s)))
json.dump(dict(gi_and_reflection=images, sky=sky_images, lighting_asset_images=lighting_images),
          open(os.path.join(OUT, 'images.json'), 'w'), indent=1)
slot_dump.close()

def travel_dir(yaw, pitch):
    y, p = math.radians(yaw), math.radians(pitch)
    return [math.cos(p) * math.cos(y), math.cos(p) * math.sin(y), -math.sin(p)]
s0 = volumes[0]['states'][0]
td = travel_dir(s0['angle0'], s0['angle1'])
json.dump(dict(
    map='mp_nuketown6', volume=0, state=0, sky_name=s0['sky_name'],
    sun_angles_deg_yaw_pitch=[s0['angle0'], s0['angle1']], sun_travel_dir_inferred=td, dir_to_sun_inferred=[-x for x in td],
    sun_rgb=s0['sun_rgb'], sun_intensity=s0['sun_intensity'], sky_tint_rgb=s0['sky_tint_rgb'],
    sky_image='i_mtl_skybox_mp_nuketow6_override', probe_count=len(probes), global_probe_origin=volumes[0]['global_probe_origin']),
    open(os.path.join(OUT, 'lighting_summary.json'), 'w'), indent=1)
print('probes', len(probes), 'bounds', len(bounds), 'images', len(images), 'sky', list(sky_images))
