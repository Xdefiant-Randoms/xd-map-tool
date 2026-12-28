#!/usr/bin/env python3
"Cold War (T9) map `vehicleassembly` entities -> the XModels the game draws, with transforms."
import argparse
import json
import math
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)

M60 = (1 << 60) - 1
M63 = (1 << 63) - 1

POOL_ENTITYLIST = 0x8E
POOL_VEHICLEASSEMBLY = 0xD4
POOL_XMODEL = 0x06
RVA_STRING_BASE = 0xFB7F1A8
RVA_STRING_BUCKETS = 0xFC88960
RVA_BONE_OVERRIDE_HEAD = 0x1A2924C8
PAINT_TECHSET = 0x56ba34a23889ebc

CANDIDATE_PRESETS = ['yellow', 'black', 'orange', 'blue', 'red', 'white', 'green', 'gray', 'grey', 'silver', 'brown',
                     'nt6', 'default', 'cab_graffiti', 'trailer_graffiti', 'nt6_bus_decals', 'tan', 'beige']


def fnv64(text):
    h = 0xCBF29CE484222325
    for c in text.lower().encode():
        h = ((h ^ c) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def h63(text):
    return fnv64(text) & M63 if text else 0


def h60(text):
    return fnv64(text) & M60


def fnv64_exact(text):
    h = 0xCBF29CE484222325
    for c in text.encode():
        h = ((h ^ c) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def q_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by,
            aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw,
            aw * bw - ax * bx - ay * by - az * bz)


def q_norm(q):
    n = math.sqrt(sum(c * c for c in q)) or 1.0
    return tuple(c / n for c in q)


def q_rot(q, v):
    x, y, z, w = q
    tx = 2 * (y * v[2] - z * v[1])
    ty = 2 * (z * v[0] - x * v[2])
    tz = 2 * (x * v[1] - y * v[0])
    return (v[0] + w * tx + (y * tz - z * ty),
            v[1] + w * ty + (z * tx - x * tz),
            v[2] + w * tz + (x * ty - y * tx))


def angles_to_quat(pitch, yaw, roll):
    cp, sp = math.cos(math.radians(pitch) / 2), math.sin(math.radians(pitch) / 2)
    cy, sy = math.cos(math.radians(yaw) / 2), math.sin(math.radians(yaw) / 2)
    cr, sr = math.cos(math.radians(roll) / 2), math.sin(math.radians(roll) / 2)
    return (sr * cp * cy - cr * sp * sy,
            cr * sp * cy + sr * cp * sy,
            cr * cp * sy - sr * sp * cy,
            cr * cp * cy + sr * sp * sy)


class Xf:
    __slots__ = ('q', 't', 's')

    def __init__(self, q=(0.0, 0.0, 0.0, 1.0), t=(0.0, 0.0, 0.0), s=1.0):
        self.q, self.t, self.s = q, t, s

    def __mul__(self, o):
        r = q_rot(self.q, o.t)
        return Xf(q_norm(q_mul(self.q, o.q)), (self.t[0] + self.s * r[0], self.t[1] + self.s * r[1], self.t[2] + self.s * r[2]),
                  self.s * o.s)

    def inv(self):
        qi = (-self.q[0], -self.q[1], -self.q[2], self.q[3])
        r = q_rot(qi, self.t)
        k = 1.0 / self.s if self.s else 1.0
        return Xf(qi, (-k * r[0], -k * r[1], -k * r[2]), k)


def xf_from_angles(pos, angles):
    return Xf(angles_to_quat(*angles), tuple(pos))


def xf_bone(rec):
    qx, qy, qz, qw, tx, ty, tz, wt = rec
    return Xf(q_norm((qx, qy, qz, qw)), (tx, ty, tz))


class Mem:

    def __init__(self, game):
        self.g = game
        self.base = game.base

    def read(self, a, n):
        if not a or n <= 0 or n > (64 << 20):
            return None
        return self.g.read(a, n)

    def u64(self, a):
        b = self.read(a, 8)
        return struct.unpack('<Q', b)[0] if b else None

    def u32(self, a):
        b = self.read(a, 4)
        return struct.unpack('<I', b)[0] if b else None

    def u16(self, a):
        b = self.read(a, 2)
        return struct.unpack('<H', b)[0] if b else None

    def f3(self, a):
        b = self.read(a, 12)
        return struct.unpack('<3f', b) if b else None

    def cstr(self, a, limit=256):
        return self.g.cstr(a, limit)


class Strings:

    def __init__(self, mem):
        self.m = mem
        self.base = mem.u64(mem.base + RVA_STRING_BASE)
        self._name = {}
        self.learned = {}
        self.reverse = {}

    def name(self, token):
        if token in self.learned:
            return self.learned[token]
        if not token or not self.base:
            return None
        if token in self._name:
            return self._name[token]
        e = self.m.read(self.base + 16 * token, 24)
        out = None
        if e:
            ln = struct.unpack_from('<I', e, 4)[0]
            if 0 < ln < 200:
                s = self.m.read(self.base + 16 * token + 24, ln)
                if s and all(32 <= c < 127 for c in s):
                    out = s.decode('ascii')
        self._name[token] = out
        return out

    def token(self, text):
        if not self.base:
            return None
        h = fnv64_exact(text)
        idx = self.m.u32(self.m.base + RVA_STRING_BUCKETS + 4 * (h & 0xFFFF))
        guard = 0
        while idx and guard < 64:
            e = self.m.read(self.base + 16 * idx, 24)
            if not e:
                return None
            flags = e[2]
            ehash = struct.unpack_from('<Q', e, 16)[0]
            ln = struct.unpack_from('<I', e, 4)[0]
            if not (flags & 0x40) and ehash == h and ln == len(text):
                return idx
            idx = struct.unpack_from('<I', e, 8)[0]
            guard += 1
        return None


def read_va(mem, slot):
    b = mem.read(slot, 216)
    if not b:
        return None
    q = struct.unpack('<27Q', b)
    return dict(slot=slot, name_raw=q[0], name=q[0] & M63, hash_a=q[1], hash_b=q[2], image=q[3], scriptbundle=q[5],
                t30=(q[6], q[7]), t40=(q[8], q[9]), m50=(q[10], q[11]), t60=(q[12], q[13]), m70=(q[14], q[15]),
                t80=(q[16], q[17]), t90=(q[18], q[19]), mats=(q[20], q[21]), slots=(q[23], q[24]), groups=(q[25], q[26]))


def read_preset_records(mem, count, ptr):
    if not count or count > 20000:
        return []
    b = mem.read(ptr, count * 64)
    if not b:
        return []
    out = []
    for i in range(count):
        k0, k1, k2, xm, dd, n28, p30, idx = struct.unpack_from('<8Q', b, 64 * i)
        out.append(dict(i=i, key=k0 & M63, loc=k1 & M63, env=k2 & M63, xmodel=xm, ddef=dd, n28=n28, p30=p30, idx=idx))
    return out


def find_preset(recs, preset, locale, env):
    k0, k1, k2 = h63(preset), h63(locale), h63(env)
    for r in recs:
        if r['key'] == k0 and r['loc'] == k1 and r['env'] == k2:
            return r
    return None


def read_variant_slots(mem, strings, va, rec):
    n, ptr = rec['n28'], rec['p30']
    out = []
    if not n or n > 64 or not ptr:
        return out
    raw = mem.read(ptr, 8 * n)
    if not raw:
        return out
    for i in range(n):
        a, b = struct.unpack_from('<II', raw, 8 * i)
        item = dict(slot=a, group=b, tag=None, tag_token=None, slot_words=None, members=[])
        if a and a < va['slots'][0] and va['slots'][1]:
            sb = mem.read(va['slots'][1] + 28 * a, 28)
            if sb:
                item['slot_words'] = ['%08x' % w for w in struct.unpack('<7I', sb)]
                item['tag_token'] = struct.unpack_from('<I', sb, 24)[0]
                item['tag'] = strings.name(item['tag_token'])
        if b and b < va['groups'][0] and va['groups'][1]:
            gb = mem.read(va['groups'][1] + 16 * b, 16)
            if gb:
                cnt, gp = struct.unpack('<QQ', gb)
                arr = mem.read(gp, 8 * cnt) if gp and 0 < cnt <= 64 else None
                if arr:
                    for mp in struct.unpack('<%dQ' % cnt, arr):
                        xm = XModel(mem, mp)
                        if xm.ok:
                            item['members'].append(xm.hash)
        out.append(item)
    return out


class XModel:
    def __init__(self, mem, ptr):
        self.ptr = ptr
        b = mem.read(ptr, 232)
        self.ok = bool(b)
        if not b:
            return
        q = struct.unpack('<29Q', b)
        self.hash = q[0] & M60
        self.skel = q[1]
        self.coll = q[2]
        self.subptr = q[3]
        self.lod_rec = q[12]
        self.num_lods = struct.unpack_from('<H', b, 0x70)[0]
        self.nsub = struct.unpack_from('<b', b, 0xDE)[0]
        self.raw = b


def read_submodels(mem, xm):
    if not xm.ok or xm.nsub <= 0 or not xm.subptr:
        return []
    b = mem.read(xm.subptr, 40 * xm.nsub)
    if not b:
        return []
    out = []
    for i in range(xm.nsub):
        mp, tag = struct.unpack_from('<QI', b, 40 * i)
        pos = struct.unpack_from('<3f', b, 40 * i + 0x0C)
        ang = struct.unpack_from('<3f', b, 40 * i + 0x18)
        extra = struct.unpack_from('<I', b, 40 * i + 0x24)[0]
        out.append(dict(model=mp, tag=tag, pos=pos, ang=ang, extra=extra))
    return out


class Skeleton:

    def __init__(self, mem, ptr):
        self.ok = False
        b = mem.read(ptr, 88) if ptr else None
        if not b:
            return
        a, bb, c = struct.unpack_from('<3H', b, 0x48)
        n = a + bb
        tp, bp = struct.unpack_from('<Q', b, 0x08)[0], struct.unpack_from('<Q', b, 0x38)[0]
        if not (0 < n <= 768 and tp and bp):
            return
        tk = mem.read(tp, 4 * n)
        bd = mem.read(bp, 32 * n)
        if not (tk and bd):
            return
        self.n = n
        self.tokens = list(struct.unpack('<%dI' % n, tk))
        self.bind = [struct.unpack_from('<8f', bd, 32 * i) for i in range(n)]
        self.parent = [-1] * n
        pp = struct.unpack_from('<Q', b, 0x18)[0]
        if pp and n > c:
            pd = mem.read(pp, 2 * (n - c))
            if pd:
                for k, d in enumerate(struct.unpack('<%dH' % (n - c), pd)):
                    self.parent[c + k] = (c + k) - d if 0 < d <= c + k else -1
        self.ok = True

    def bone_of(self, token):
        if token and self.ok:
            try:
                return self.tokens.index(token)
            except ValueError:
                return None
        return None


def read_lod_materials(mem, xm, lod=None):
    if not xm.ok or not xm.lod_rec or xm.num_lods <= 0:
        return []
    lod = xm.num_lods - 1 if lod is None else lod
    r = mem.read(xm.lod_rec + 32 * lod, 32)
    if not r:
        return []
    cnt = struct.unpack_from('<H', r, 0)[0]
    arr = struct.unpack_from('<Q', r, 8)[0]
    if not cnt or cnt > 512:
        return []
    b = mem.read(arr, 8 * cnt)
    return list(struct.unpack('<%dQ' % cnt, b)) if b else []


class Materials:

    def __init__(self, mem):
        self.m = mem
        self.cache = {}

    def get(self, ptr):
        if ptr in self.cache:
            return self.cache[ptr]
        m = self.m
        out = dict(ptr=ptr, hash=None, techset=None, words=[])
        b = m.read(ptr, 0x48)
        if b:
            out['hash'] = struct.unpack_from('<Q', b, 0)[0] & M60
            ts = struct.unpack_from('<Q', b, 0x28)[0]
            inst = struct.unpack_from('<Q', b, 0x40)[0]
            if ts:
                t = m.u64(ts)
                out['techset'] = (t & M60) if t is not None else None
            if inst:
                ib = m.read(inst, 0x18)
                if ib:
                    data, _refs, wc = struct.unpack_from('<QQI', ib, 0)
                    if data and 0 < wc <= 256:
                        w = m.read(data, 4 * wc)
                        if w:
                            out['words'] = list(struct.unpack('<%dI' % wc, w))
        self.cache[ptr] = out
        return out

    @staticmethod
    def tint(mat):
        w = mat['words']
        if len(w) >= 5:
            return [round(struct.unpack('<f', struct.pack('<I', x))[0], 6) for x in w[2:5]]
        return None


def read_entities(mem):
    import entities as E
    pool = mem.g.pool(POOL_ENTITYLIST)
    if not pool or pool['item_size'] != 24:
        raise SystemExit('entitylist pool descriptor not where expected: %s' % pool)
    slots = list(mem.g.live_slots(pool))
    if not slots:
        raise SystemExit('no entitylist asset loaded (load into the map first)')
    best = None
    for _i, s in slots:
        head = mem.read(s, 24)
        cnt = struct.unpack_from('<I', head, 8)[0]
        if best is None or cnt > best[1]:
            best = (s, cnt, head)
    s, count, head = best
    recs = mem.read(struct.unpack_from('<Q', head, 0x10)[0], count * 48)
    lm = E.LiveMemory(mem.g)
    ents = [E.parse_entity(lm, recs[i * 48:(i + 1) * 48], i) for i in range(count)]
    return struct.unpack_from('<Q', head, 0)[0] & M60, ents


def prop(ent, key, default=None):
    v = ent['props'].get(key)
    return v[1] if v else default


class Assembler:
    def __init__(self, mem, names=None):
        self.m = mem
        self.names = names or {}
        self.strings = Strings(mem)
        self.mats = Materials(mem)
        self.vas = None
        self.skel_cache = {}
        self.memo = {}

    def load_vas(self):
        pool = self.m.g.pool(POOL_VEHICLEASSEMBLY)
        if not pool or pool['item_size'] != 216:
            raise SystemExit('VehicleAssembly pool not where expected: %s' % pool)
        self.vas = {}
        for _i, slot in self.m.g.live_slots(pool):
            va = read_va(self.m, slot)
            if va and va['name']:
                self.vas[va['name']] = va
        return self.vas

    def skeleton(self, xm):
        if xm.ptr not in self.skel_cache:
            self.skel_cache[xm.ptr] = Skeleton(self.m, xm.skel)
        return self.skel_cache[xm.ptr]

    def model_name(self, h):
        return self.names.get(h) or 'xmodel_%x' % h

    def assemble(self, ent):
        m = self.m
        gdt, preset = prop(ent, 'gdtasset'), prop(ent, 'preset')
        locale, env = prop(ent, 'locale_slot_name'), prop(ent, 'env_slot_name')
        role = prop(ent, 'role')
        scale = prop(ent, 'modelscale', 1.0) or 1.0
        res = dict(entity_index=ent['index'], gdtasset=gdt, preset=preset, role=role, locale_slot_name=locale, env_slot_name=env,
                   locale_model_seed=prop(ent, 'locale_model_seed'), origin=list(ent['origin']), angles=list(ent['angles']),
                   scale=scale, parts=[], skin_overrides=[], notes=[])
        if not gdt or not preset:
            res['notes'].append('gdtasset or preset missing: the engine builds no assembly for this entity (sub_14B887CA0)')
            return res
        va = self.vas.get(h63(gdt))
        if not va:
            res['notes'].append('VehicleAssembly asset %s (hash %016x) is not loaded' % (gdt, h63(gdt)))
            return res
        recs = read_preset_records(m, *va['t60'])
        rec = find_preset(recs, preset, locale, env)
        res['assembly'] = dict(va_slot=hex(va['slot']), va_hash='%016x' % va['name'], presets_in_table=len(recs),
                               table='t60 (+0x60, mode 2)')
        if not rec:
            res['notes'].append('no preset record for (%s, %s, %s)' % (preset, locale, env))
            return res
        res['assembly']['record_index'] = rec['i']
        res['assembly']['destructibledef'] = '%016x' % ((m.u64(rec['ddef']) or 0) & M60) if rec['ddef'] else None
        if rec['n28']:
            res['assembly']['record_extra_count'] = rec['n28']
        master = XModel(m, rec['xmodel'])
        if not master.ok:
            res['notes'].append('master XModel unreadable')
            return res
        root = Xf(angles_to_quat(*ent['angles']), tuple(ent['origin']), float(scale))
        overrides = self.entity_overrides(ent)
        self.memo = {}
        self.add_part(res, master, root, None, None, 'master', None, 0)
        self.flatten(res, master, root, 0, overrides, depth=0)
        self.preset_materials(res, va, recs, rec)
        vs = read_variant_slots(m, self.strings, va, rec)
        if vs:
            res['assembly']['variant_slots'] = [dict(v, members=['%x' % h for h in v['members']], member_names=[self.model_name(h) for h in v['members']]) for v in vs]
        res['skin_overrides'] = self.skin_overrides(master, root, overrides)
        res['assembly']['bone_overrides'] = {k: dict(bt=v.get('bt'), br=v.get('br'), token=v.get('token')) for k, v in overrides.items()}
        return res

    def entity_overrides(self, ent):
        out = {}
        for k, (kind, val) in ent['props'].items():
            if k[:3] in ('br.', 'bt.') and isinstance(val, str):
                try:
                    v = tuple(float(x) for x in val.split())
                except ValueError:
                    continue
                if len(v) == 3:
                    out.setdefault(k[3:], {})['br' if k[:2] == 'br' else 'bt'] = v
        for name, ov in out.items():
            ov['token'] = self.strings.reverse.get(name) or self.strings.token(name)
        return out

    def override_for(self, skel, bone, overrides):
        tok = skel.tokens[bone]
        name = self.strings.name(tok)
        if name in overrides:
            return name, overrides[name]
        for nm, ov in overrides.items():
            if ov.get('token') and ov['token'] == tok:
                return nm, ov
        return None, None

    def learn_from_blocks(self, ents, blocks):
        def key(br, bt):
            return tuple(round(x, 3) for x in tuple(br) + tuple(bt))
        for e in ents:
            ov = self.entity_overrides(e)
            if not ov:
                continue
            want = {nm: key(o.get('br') or (0, 0, 0), o.get('bt') or (0, 0, 0)) for nm, o in ov.items()}
            for b in blocks:
                have = {key(x['br'], x['bt']): x['token'] for x in b['entries']}
                if sorted(have) == sorted(want.values()) and len(have) == len(want):
                    for nm, k in want.items():
                        self.strings.learned.setdefault(have[k], nm)
                        self.strings.reverse.setdefault(nm, have[k])
                    break

    def override_xf(self, skel, bone, overrides):
        _name, ov = self.override_for(skel, bone, overrides)
        if not ov:
            return None
        t = Xf((0.0, 0.0, 0.0, 1.0), tuple(ov.get('bt') or (0.0, 0.0, 0.0)))
        r = Xf(angles_to_quat(*(ov.get('br') or (0.0, 0.0, 0.0))))
        return t * r

    def posed(self, skel, bone, overrides, memo):
        if bone in memo:
            return memo[bone]
        bind = xf_bone(skel.bind[bone])
        par = skel.parent[bone]
        if par < 0 or par == bone:
            base = bind
        else:
            base = self.posed(skel, par, overrides, memo) * (xf_bone(skel.bind[par]).inv() * bind)
        ov = self.override_xf(skel, bone, overrides)
        memo[bone] = base * ov if ov else base
        return memo[bone]

    def flatten(self, res, parent_xm, parent_xf, parent_idx, overrides, depth):
        m = self.m
        if depth > 6:
            res['notes'].append('sub-model recursion stopped at depth 6')
            return
        subs = read_submodels(m, parent_xm)
        skel = self.skeleton(parent_xm) if subs else None
        for e in subs:
            child = XModel(m, e['model'])
            if not child.ok:
                res['notes'].append('sub-model %x unreadable' % e['model'])
                continue
            tag = e['tag']
            tag_name = self.strings.name(tag) if tag else None
            local = Xf(angles_to_quat(*e['ang']), tuple(e['pos']))
            frame = parent_xf
            if tag:
                bone = skel.bone_of(tag) if skel and skel.ok else None
                if bone is None:
                    res['notes'].append('tag token %d (%s) not found in the parent skeleton: attached at the model origin' % (tag, tag_name))
                else:
                    pb = self.posed(skel, bone, overrides, self.memo.setdefault(parent_xm.ptr, {}))
                    frame = parent_xf * pb
            world = frame * local
            idx = self.add_part(res, child, world, parent_idx, tag_name or (tag or None), 'sub-model', e, depth + 1)
            self.flatten(res, child, world, idx, overrides, depth + 1)

    def add_part(self, res, xm, xf, parent, tag, source, entry, depth):
        mats = []
        tint = None
        for mp in read_lod_materials(self.m, xm):
            mt = self.mats.get(mp)
            d = dict(hash='%x' % (mt['hash'] or 0), techset='%x' % (mt['techset'] or 0))
            if mt['techset'] == PAINT_TECHSET:
                d['paint_tint'] = self.mats.tint(mt)
            mats.append(d)
        part = dict(model_hash=xm.hash, model_hash_hex='%x' % xm.hash, name=self.model_name(xm.hash), source=source,
                    position=[round(c, 4) for c in xf.t], quaternion=[round(c, 6) for c in xf.q], scale=xf.s,
                    parent=parent, tag=tag, tint=None, materials=mats, num_lods=xm.num_lods, num_submodels=xm.nsub, depth=depth)
        if entry:
            part['entry'] = dict(tag_token=entry['tag'], offset=[round(c, 4) for c in entry['pos']],
                                 angles=[round(c, 4) for c in entry['ang']], extra=entry['extra'])
        res['parts'].append(part)
        return len(res['parts']) - 1

    def preset_materials(self, res, va, recs, rec):
        m = self.m
        sib = [r for r in recs if r['key'] != rec['key'] and r['loc'] == rec['loc'] and r['env'] == rec['env'] and r['xmodel'] != rec['xmodel']]
        mine = XModel(m, rec['xmodel'])
        mine_m = {mp: self.mats.get(mp) for mp in read_lod_materials(m, mine)}
        others = set()
        for r in sib[:48]:
            x = XModel(m, r['xmodel'])
            for mp in read_lod_materials(m, x):
                others.add(self.mats.get(mp)['hash'])
        uniq = [mt for mt in mine_m.values() if mt['hash'] not in others]
        res['assembly']['preset_unique_materials'] = [
            dict(hash='%x' % (mt['hash'] or 0), techset='%x' % (mt['techset'] or 0), paint_tint=self.mats.tint(mt) if mt['techset'] == PAINT_TECHSET else None,
                 words=['%08x' % w for w in mt['words'][:8]]) for mt in uniq]
        tints = [self.mats.tint(mt) for mt in uniq if mt['techset'] == PAINT_TECHSET]
        if tints:
            res['parts'][0]['tint'] = tints[0]
            res['assembly']['paint_tint_linear_rgb'] = tints[0]
        res['assembly']['sibling_presets_compared'] = len(sib[:48])

    def skin_overrides(self, master, root, overrides):
        skel = self.skeleton(master)
        out = []
        if not (skel and skel.ok):
            return out
        memo = self.memo.setdefault(master.ptr, {})
        direct = set()
        for bone in range(skel.n):
            nm, _ov = self.override_for(skel, bone, overrides)
            if nm:
                direct.add(nm)
        for bone, tok in enumerate(skel.tokens):
            name = self.strings.name(tok)
            nm, ov = self.override_for(skel, bone, overrides)
            posed = self.posed(skel, bone, overrides, memo)
            bind = xf_bone(skel.bind[bone])
            delta = posed * bind.inv()
            moved = (1.0 - abs(delta.q[3])) > 1e-9 or max(abs(c) for c in delta.t) > 1e-4
            if moved or nm:
                out.append(dict(bone=bone, tag=nm or name, token=tok, parent=skel.parent[bone], directly_overridden=bool(nm),
                                bind=dict(q=[round(c, 6) for c in bind.q], t=[round(c, 4) for c in bind.t]),
                                posed=dict(q=[round(c, 6) for c in posed.q], t=[round(c, 4) for c in posed.t]),
                                delta=dict(q=[round(c, 6) for c in delta.q], t=[round(c, 4) for c in delta.t]),
                                br=(ov or {}).get('br'), bt=(ov or {}).get('bt')))
        for name in overrides:
            if name not in direct:
                out.append(dict(tag=name, bone=None, note='tag not in the master skeleton (or its name is not resolvable)'))
        return out


def engine_override_blocks(mem, strings):
    out = []
    node = mem.u64(mem.base + RVA_BONE_OVERRIDE_HEAD)
    guard = 0
    while node and guard < 256:
        blk = mem.read(node, 912)
        if not blk:
            break
        nxt = struct.unpack_from('<Q', blk, 896)[0]
        cnt = struct.unpack_from('<I', blk, 904)[0]
        eidx = struct.unpack_from('<H', blk, 908)[0]
        ents = []
        for i in range(min(cnt, 32)):
            tok = struct.unpack_from('<I', blk, 28 * i)[0]
            bt = struct.unpack_from('<3f', blk, 28 * i + 4)
            br = struct.unpack_from('<3f', blk, 28 * i + 16)
            ents.append(dict(token=tok, tag=strings.name(tok), bt=bt, br=br))
        out.append(dict(node=hex(node), entity_number=eidx, entries=ents))
        node = nxt
        guard += 1
    return out


def match_engine_blocks(res_list, blocks):
    for r in res_list:
        ov = r.get('assembly', {}).get('bone_overrides') or {}
        if not ov:
            continue
        for b in blocks:
            have = {e['tag']: e for e in b['entries'] if e['tag']}
            if set(have) == set(ov):
                ok = all(all(abs(a - c) < 1e-3 for a, c in zip(have[t]['br'], ov[t].get('br') or have[t]['br'])) and
                         all(abs(a - c) < 1e-3 for a, c in zip(have[t]['bt'], ov[t].get('bt') or have[t]['bt'])) for t in ov)
                if ok:
                    r['assembly']['engine_block'] = dict(node=b['node'], entity_number=b['entity_number'], matches_map_properties=True)
                    break


def baked_rows(static_json, ents, radius=0.05):
    dec = json.JSONDecoder()
    f = open(static_json, 'r', encoding='utf8')
    buf = f.read(1 << 20)
    pos = 1
    out = {e['index']: [] for e in ents}
    while True:
        while pos < len(buf) and buf[pos] in ', \n':
            pos += 1
        if pos >= len(buf) - 1:
            more = f.read(1 << 20)
            if not more:
                break
            buf = buf[pos:] + more
            pos = 0
            continue
        if buf[pos] == ']':
            break
        try:
            obj, end = dec.raw_decode(buf, pos)
        except json.JSONDecodeError:
            more = f.read(1 << 20)
            if not more:
                break
            buf = buf[pos:] + more
            pos = 0
            continue
        pos = end
        p = obj['Position']
        for e in ents:
            o = e['origin']
            if abs(p['X'] - o[0]) < radius and abs(p['Y'] - o[1]) < radius and abs(p['Z'] - o[2]) < radius:
                out[e['index']].append(dict(model_hash=int(obj['ModelHash'], 16), record_slot=obj['RecordSlot'], instance=obj.get('GlobalInstanceId'),
                                            quaternion_wxyz=obj['RotationQuaternion'], scale=obj['ModelScale']['X']))
    for rows in out.values():
        rows.sort(key=lambda r: (r['instance'] if r['instance'] is not None else 1 << 30))
    return out


def check_baked(res, rows):
    hashes = [r['model_hash'] for r in rows]
    mine = [p['model_hash'] for p in res['parts']]
    res['baked'] = dict(rows=len(rows), baked_hashes=['%x' % h for h in hashes], assembled_hashes=['%x' % h for h in mine],
                        same_hash_sequence=hashes == mine, same_hash_set=sorted(hashes) == sorted(mine))


class RecordingGame:

    def __init__(self, game):
        self.g = game
        self.base, self.size, self.pid, self.exe = game.base, game.size, game.pid, game.exe
        self.log = {}

    def read(self, a, n):
        b = self.g.read(a, n)
        if b is not None:
            self.log[(a, n)] = b
        return b

    def __getattr__(self, name):
        return getattr(self.g, name)

    def pool(self, index, table_rva=None):
        import cw_mem
        kw = {} if table_rva is None else {'table_rva': table_rva}
        d = self.read(self.base + (table_rva or cw_mem.POOL_TABLE_RVA) + index * 0x20, 32)
        if not d:
            return None
        pool, item_size, capacity, _z, loaded, free_head = struct.unpack('<QIIIIQ', d)
        return dict(pool=pool, item_size=item_size, capacity=capacity, loaded=loaded, free_head=free_head)

    def free_slots(self, p):
        free, node, guard = set(), p['free_head'], 0
        while node and guard < p['capacity'] + 1:
            free.add(node)
            b = self.read(node, 8)
            node = struct.unpack('<Q', b)[0] if b else 0
            guard += 1
        return free

    def live_slots(self, p):
        free = self.free_slots(p)
        for i in range(p['capacity']):
            slot = p['pool'] + i * p['item_size']
            if slot not in free:
                yield i, slot

    def cstr(self, a, limit=256):
        b = self.read(a, limit)
        if not b:
            return None
        end = b.find(b'\0')
        return b[:end if end >= 0 else limit].decode('latin1')

    def dump(self, path):
        with open(path, 'wb') as f:
            f.write(b'VREC1\0\0\0' + struct.pack('<QQI', self.base, self.size, len(self.log)))
            for (a, n), b in self.log.items():
                f.write(struct.pack('<QI', a, n) + b)


class ReplayGame:
    def __init__(self, path):
        d = open(path, 'rb').read()
        assert d[:5] == b'VREC1'
        self.base, self.size, cnt = struct.unpack_from('<QQI', d, 8)
        self.pid, self.exe = 0, 'replay'
        self.segs = {}
        p = 28
        for _ in range(cnt):
            a, n = struct.unpack_from('<QI', d, p)
            p += 12
            self.segs[(a, n)] = d[p:p + n]
            p += n
        self.sorted = sorted((a, b) for (a, _n), b in self.segs.items())

    def read(self, a, n):
        b = self.segs.get((a, n))
        if b is not None:
            return b
        for sa, sb in self.sorted:
            if sa <= a and a + n <= sa + len(sb):
                return sb[a - sa:a - sa + n]
        return None

    pool = RecordingGame.pool
    free_slots = RecordingGame.free_slots
    live_slots = RecordingGame.live_slots
    cstr = RecordingGame.cstr


def load_names(path):
    names = {}
    if path:
        for line in open(path, encoding='utf-8', errors='replace'):
            line = line.strip()
            if line:
                names[h60(line)] = line
    return names


def run(game, args, rec=None):
    mem = Mem(game)
    map_hash, ents = read_entities(mem)
    asm = Assembler(mem, load_names(args.names))
    asm.load_vas()
    va_ents = [e for e in ents if prop(e, 'classname') == 'vehicleassembly']
    print('map hash %x, entities %d, vehicleassembly %d, VehicleAssembly assets loaded %d' % (map_hash, len(ents), len(va_ents), len(asm.vas)), file=sys.stderr)
    blocks = []
    try:
        blocks = engine_override_blocks(mem, asm.strings)
        asm.learn_from_blocks(va_ents, blocks)
    except Exception as ex:
        print('engine override blocks skipped: %s' % ex, file=sys.stderr)
    results = [asm.assemble(e) for e in va_ents]
    try:
        match_engine_blocks(results, blocks)
    except Exception as ex:
        print('engine override cross-check skipped: %s' % ex, file=sys.stderr)
    if args.static_json:
        rows = baked_rows(args.static_json, va_ents)
        for r, e in zip(results, va_ents):
            if r.get('role') != 'dest':
                check_baked(r, rows[e['index']])
    out = args.out or os.path.join(os.environ.get('TEMP', '.'), 'cw_vehicles', 'vehicles.json')
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    for r in results:
        r['map_hash'] = '%x' % map_hash
    json.dump(results, open(out, 'w'), indent=1)
    for r in results:
        print('entity %3d %-40s preset=%-18s role=%-6s parts=%d %s' % (r['entity_index'], r['gdtasset'], r['preset'], r['role'], len(r['parts']),
                                                                      '; '.join(r['notes'])[:100]), file=sys.stderr)
    print('wrote', out, file=sys.stderr)
    if rec:
        rec.dump(args.record)
        print('recorded %d reads to %s' % (len(rec.log), args.record), file=sys.stderr)
    return results


def cmd_live(args):
    from cw_mem import Game
    game = Game()
    rec = None
    if args.record:
        rec = RecordingGame(game)
        game = rec
    return run(game, args, rec)


def cmd_replay(args):
    args.record = None
    return run(ReplayGame(args.file), args)


def cmd_assets(args):
    from cw_mem import Game
    game = Game()
    mem = Mem(game)
    asm = Assembler(mem, load_names(args.names))
    asm.load_vas()
    cand = {h63(c): c for c in CANDIDATE_PRESETS}
    for h, va in asm.vas.items():
        recs = read_preset_records(mem, *va['t60'])
        shared = {}
        for r in recs:
            shared.setdefault(r['key'], []).append(r)
        print('VA %016x slot %x  t30=%d t40=%d t60=%d  materials=%d  presets(distinct keys)=%d' % (h, va['slot'], va['t30'][0], va['t40'][0], va['t60'][0], va['mats'][0], len(shared)))
        for k, rl in list(shared.items())[:40]:
            x = XModel(mem, rl[0]['xmodel'])
            print('    preset %016x %-18s variants=%d master=%x subs=%d' % (k, cand.get(k, ''), len(rl), x.hash if x.ok else 0, x.nsub if x.ok else -1))


def cmd_selftest(args):
    import cw_mem
    BASE = 0x7FF700000000

    class Fake(cw_mem.Game):
        segs = []

        def __init__(self):
            self.pid, self.exe, self.base, self.size, self.handle = 1, 'BlackOpsColdWar.exe', BASE, 533062144, None

        def read(self, a, n):
            for sa, sb in Fake.segs:
                if sa <= a and a + n <= sa + len(sb):
                    return sb[a - sa:a - sa + n]
            return None

    heap = [0x10000000]

    def alloc(data, align=16):
        a = (heap[0] + align - 1) & ~(align - 1)
        Fake.segs.append((a, bytes(data)))
        heap[0] = a + len(data) + 16
        return a

    def put(a, data):
        Fake.segs.append((a, bytes(data)))

    pools = {}

    def make_pool(tid, item, cap, live_items):
        mem = bytearray(item * cap)
        for i, it in enumerate(live_items):
            mem[i * item:i * item + len(it)] = it
        base = alloc(mem)
        free = [base + i * item for i in range(len(live_items), cap)]
        for j, a in enumerate(free):
            nxt = free[j + 1] if j + 1 < len(free) else 0
            put(a, struct.pack('<Q', nxt))
        pools[tid] = struct.pack('<QIIIIQ', base, item, cap, 0, len(live_items), free[0] if free else 0)
        return base

    names = ['', 'tag_body', 'tag_wheel_front_left', 'tag_door_left_back_d0']
    tab = bytearray(64 * 16)
    tok = {}
    for k, nme in enumerate(names):
        if not nme:
            continue
        t = k * 4
        tok[nme] = t
        o = 16 * t
        struct.pack_into('<I', tab, o + 4, len(nme))
        struct.pack_into('<Q', tab, o + 16, fnv64_exact(nme))
        tab[o + 24:o + 24 + len(nme)] = nme.encode()
    tbase = alloc(tab)
    put(BASE + RVA_STRING_BASE, struct.pack('<Q', tbase))

    toks = [tok['tag_body'], tok['tag_wheel_front_left'], tok['tag_door_left_back_d0']]
    toks_a = alloc(struct.pack('<3I', *toks))
    s2 = math.sqrt(0.5)
    binds = [(0, 0, 0, 1, 0, 0, 0, 2.0), (0, 0, 0, 1, 60, 30, 12, 2.0), (0, 0, s2, s2, -40, 35, 30, 2.0)]
    bind_a = alloc(b''.join(struct.pack('<8f', *b) for b in binds))
    par_a = alloc(struct.pack('<2H', 1, 1))
    sk = bytearray(88)
    struct.pack_into('<Q', sk, 0x08, toks_a)
    struct.pack_into('<Q', sk, 0x18, par_a)
    struct.pack_into('<Q', sk, 0x38, bind_a)
    struct.pack_into('<3H', sk, 0x48, 0, 3, 1)
    skel_a = alloc(sk)

    def xmodel(h, skel=0, subs=None, nsub=0):
        b = bytearray(232)
        struct.pack_into('<Q', b, 0, h | (3 << 60))
        struct.pack_into('<Q', b, 8, skel)
        if subs:
            struct.pack_into('<Q', b, 0x18, subs)
        struct.pack_into('<H', b, 0x70, 1)
        struct.pack_into('<b', b, 0xDE, nsub)
        return b

    wheel = alloc(xmodel(0x111, 0))
    decal = alloc(xmodel(0x222, 0))
    ents = bytearray()
    ents += struct.pack('<QI', wheel, tok['tag_wheel_front_left']) + struct.pack('<3f', 1, 2, 3) + struct.pack('<3f', 0, 180, 0) + struct.pack('<I', 0)
    ents += struct.pack('<QI', decal, 0) + struct.pack('<3f', 0, 0, 0) + struct.pack('<3f', 0, 0, 0) + struct.pack('<I', 0)
    subs_a = alloc(ents)
    master = alloc(xmodel(0x333, skel_a, subs_a, 2))
    other = alloc(xmodel(0x444, skel_a, 0, 0))
    ddef = alloc(struct.pack('<Q', 0x9999))

    def rec64(preset, xm, loc=None, env=None, n28=0, p30=0):
        return struct.pack('<8Q', h63(preset), h63(loc), h63(env), xm, ddef, n28, p30, 0)

    pairs_a = alloc(struct.pack('<II', 1, 1))
    t60 = alloc(rec64('yellow', master, n28=1, p30=pairs_a) + rec64('black', other))
    slot_tab = alloc(bytes(28) + struct.pack('<6II', 0, 0, 0, 0, 0, 0, tok['tag_body']))
    grp_members = alloc(struct.pack('<2Q', wheel, decal))
    grp_tab = alloc(bytes(16) + struct.pack('<QQ', 2, grp_members))
    va = bytearray(216)
    struct.pack_into('<Q', va, 0, h63('veh_test_assembly') | (1 << 62))
    struct.pack_into('<QQ', va, 0x60, 2, t60)
    struct.pack_into('<QQ', va, 0xB8, 2, slot_tab)
    struct.pack_into('<QQ', va, 0xC8, 2, grp_tab)
    make_pool(POOL_VEHICLEASSEMBLY, 216, 4, [bytes(va)])

    def cstr_a(s):
        return alloc(s.encode() + bytes(600))

    props = [('classname', 2, 'vehicleassembly'), ('gdtasset', 2, 'veh_test_assembly'), ('preset', 2, 'yellow'), ('role', 2, 'dest'),
             ('br.tag_door_left_back_d0', 2, '0.000000 175.000000 0.000000'), ('bt.tag_wheel_front_left', 2, '-6.000000 0.000000 0.000000'),
             ('modelscale', 5, 1.0)]
    pb = bytearray()
    for k, kind, v in props:
        val = bytearray(16)
        if kind == 2:
            struct.pack_into('<Q', val, 0, cstr_a(v))
        else:
            struct.pack_into('<f', val, 0, v)
        pb += struct.pack('<Q', cstr_a(k)) + bytes(val) + struct.pack('<I', kind) + b'\0' * 4
    props_a = alloc(pb)
    rec = bytearray(48)
    struct.pack_into('<I', rec, 0, len(props))
    struct.pack_into('<Q', rec, 8, props_a)
    struct.pack_into('<I', rec, 0x14, 7)
    struct.pack_into('<3f', rec, 0x18, 100.0, 200.0, 10.0)
    struct.pack_into('<3f', rec, 0x24, 0.0, 90.0, 0.0)
    recs_a = alloc(rec)
    el = bytearray(24)
    struct.pack_into('<Q', el, 0, 0x4E4B4665632B5BE)
    struct.pack_into('<I', el, 8, 1)
    struct.pack_into('<Q', el, 0x10, recs_a)
    make_pool(POOL_ENTITYLIST, 24, 2, [bytes(el)])

    tbl = bytearray(32 * 0xE0)
    for tid, d in pools.items():
        tbl[32 * tid:32 * tid + 32] = d
    put(BASE + cw_mem.POOL_TABLE_RVA, bytes(tbl))
    node = bytearray(912)
    struct.pack_into('<I', node, 904, 2)
    struct.pack_into('<H', node, 908, 5)
    struct.pack_into('<I', node, 0, tok['tag_door_left_back_d0'])
    struct.pack_into('<3f', node, 16, 0.0, 175.0, 0.0)
    struct.pack_into('<I', node, 28, tok['tag_wheel_front_left'])
    struct.pack_into('<3f', node, 28 + 4, -6.0, 0.0, 0.0)
    node_a = alloc(node)
    put(BASE + RVA_BONE_OVERRIDE_HEAD, struct.pack('<Q', node_a))

    class A:
        names = None
        static_json = None
        out = os.path.join(os.environ.get('TEMP', '.'), 'cw_vehicles', 'selftest.json')
        record = None

    res = run(Fake(), A)
    v = res[0]
    p = v['parts']
    assert [x['model_hash'] for x in p] == [0x333, 0x111, 0x222], [hex(x['model_hash']) for x in p]
    q = angles_to_quat(0, 90, 0)
    w = q_rot(q, (60.0 - 6.0 + 1.0, 30.0 + 2.0, 12.0 + 3.0))
    got = p[1]['position']
    assert all(abs(a - (b + o)) < 1e-3 for a, b, o in zip(got, w, (100.0, 200.0, 10.0))), (got, w)
    assert v['assembly']['engine_block']['matches_map_properties'], v['assembly']
    vs = v['assembly']['variant_slots'][0]
    assert vs['tag'] == 'tag_body' and vs['members'] == ['111', '222'], vs
    assert len(v['skin_overrides']) == 2 and all(o['bone'] is not None for o in v['skin_overrides']), v['skin_overrides']
    try:
        import numpy as np

        def M(q, t):
            x, y, z, w = q
            R = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)],
                          [2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)],
                          [2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)]])
            T = np.eye(4)
            T[:3, :3], T[:3, 3] = R, t
            return T
        b1, b2 = M((0, 0, 0, 1), (60, 30, 12)), M((0, 0, s2, s2), (-40, 35, 30))
        o1 = M((0, 0, 0, 1), (-6, 0, 0))
        o2 = M(angles_to_quat(0, 175, 0), (0, 0, 0))
        posed2 = (b1 @ o1) @ np.linalg.inv(b1) @ b2 @ o2
        d2 = [o for o in v['skin_overrides'] if o['bone'] == 2][0]['posed']
        assert np.allclose(posed2[:3, 3], d2['t'], atol=1e-2), (posed2[:3, 3], d2['t'])
    except ImportError:
        pass
    A.record = os.path.join(os.path.dirname(A.out), 'selftest.vrec')
    rg = RecordingGame(Fake())
    res2 = run(rg, A, rg)
    A.record = None
    res3 = run(ReplayGame(os.path.join(os.path.dirname(A.out), 'selftest.vrec')), A)
    assert json.dumps(res2) == json.dumps(res3), 'replay differs from the recorded run'
    for i, (sa, sb) in enumerate(Fake.segs):
        if sa == BASE + RVA_STRING_BASE:
            Fake.segs[i] = (sa, bytes(8))
    res4 = run(Fake(), A)
    got4 = [x['position'] for x in res4[0]['parts']]
    assert all(abs(a - b) < 1e-3 for pa, pb in zip(got4, [x['position'] for x in p]) for a, b in zip(pa, pb)), (got4, p)
    print('selftest OK:', [hex(x['model_hash']) for x in p], got)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    for name in ('live', 'replay'):
        a = sp.add_parser(name)
        if name == 'replay':
            a.add_argument('file')
        a.add_argument('--out')
        a.add_argument('--names')
        a.add_argument('--static-json')
        if name == 'live':
            a.add_argument('--record')
    a = sp.add_parser('assets')
    a.add_argument('--names')
    sp.add_parser('selftest')
    args = ap.parse_args()
    {'live': cmd_live, 'replay': cmd_replay, 'assets': cmd_assets, 'selftest': cmd_selftest}[args.cmd](args)


if __name__ == '__main__':
    main()
