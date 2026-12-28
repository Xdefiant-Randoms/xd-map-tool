import json
import struct
import sys
from pathlib import Path


def audit(root):
    root = Path(root)
    errors, counts = [], {}

    def check(ok, message):
        if not ok:
            errors.append(message)

    def data(path, size=None):
        try:
            result = path.read_bytes()
        except OSError:
            errors.append(f'Missing/unreadable: {path.relative_to(root)}')
            return None
        if size is not None and len(result) != size:
            errors.append(f'Wrong size: {path.relative_to(root)} ({len(result)} != {size})')
            return None
        return result

    casts = list((root/'assets/models').glob('*/*.cast'))
    counts['models'] = len(casts)
    check(bool(casts), 'No model exports')
    for cast in casts:
        native = cast.parent/'_native'
        header = data(native/'xmodel.bin', 232)
        mesh = data(native/'mesh.bin', 64)
        buffer = data(native/'buffer.bin', 464)
        if buffer is not None:
            length, = struct.unpack_from('<I', buffer, 0x28)
            geometry = data(native/'geometry.bin')
            check(geometry is not None and len(geometry) >= length, f'Incomplete mesh stream: {cast.parent.name}')
        if mesh is not None:
            n, = struct.unpack_from('<H', mesh, 0x3c)
            data(native/'surfaces.bin', n*48)
        check(header is not None, f'No model header: {cast.parent.name}')

    records = list((root/'assets/models').glob('*/_native_materials/*/material.bin'))
    records += list((root/'world/native_materials').glob('*/material.bin'))
    counts['material_records'] = len(records)
    check(bool(records), 'No native material records')
    try:
        shading = {int(k,16)&0xfffffffffffffff:v for k,v in json.loads((root/'tints/shading_table.json').read_text()).items()}
    except (OSError, ValueError, TypeError):
        shading = {}
        errors.append('Missing/invalid shading table')
    unresolved = set()
    checked_shading = set()
    incomplete_parameters = set()
    for file in records:
        material = data(file,344)
        if material is None:
            continue
        folder = file.parent
        key = struct.unpack_from('<Q',material)[0]&0xfffffffffffffff
        status = shading.get(key,{}).get('status')
        if status not in ('decoded','decoded_legacy'):
            unresolved.add(f'{key:016x}:{status or "missing"}')
        if key not in checked_shading:
            checked_shading.add(key)
            record = shading.get(key, {})
            for field in ('alpha', 'alpha_test'):
                alpha = record.get(field) or {}
                params = dict(record.get('shader_constants') or {})
                params.update(alpha.get('params') or {})
                required = {factor['const'] for factor in alpha.get('factors', []) if 'const' in factor}
                if 'reveal' in (alpha.get('formula') or '').lower():
                    required.update(('alphaRevealRamp', 'alphaRevealSoftEdge', 'invertRevealMap'))
                missing = sorted(name for name in required if params.get(name) is None)
                if missing:
                    incomplete_parameters.add(f'{key:016x}:{field}:'+','.join(missing))
        data(folder/'image_table.bin', material[0x148]*24)
        for slot in range(8):
            pointer, = struct.unpack_from('<Q',material,0x40+slot*8)
            if not pointer:
                continue
            stem = f'instance_{slot}'
            block = data(folder/(stem+'.bin'),24)
            if block is None:
                continue
            words, images = struct.unpack_from('<II',block,16)
            if words:
                data(folder/(stem+'_words.bin'),words*4)
            if images:
                data(folder/(stem+'_images.bin'),images*16)
    counts['incomplete_material_parameters'] = len(incomplete_parameters)
    check(not incomplete_parameters, 'Missing captured shader parameters: '+', '.join(sorted(incomplete_parameters)))
    counts['unresolved_materials'] = len(unresolved)
    check(not unresolved, 'Unresolved shading: '+', '.join(sorted(unresolved)))

    folder = root/'collision/native_world'
    clip = data(folder/'clip_map.bin',472)
    if clip is not None:
        n, = struct.unpack_from('<H',clip,0x1ce)
        handles = data(folder/'handles.bin',n*4)
        if handles is not None:
            counts['collision_worlds'] = n
            for (handle,) in struct.iter_unpack('<I',handles):
                world = data(folder/f'world_{handle}.bin',64)
                if world is None:
                    continue
                number, = struct.unpack_from('<I',world,0x30)
                instances = data(folder/f'world_{handle}_instances.bin',number*80)
                if instances is None:
                    continue
                for index in range(number):
                    pointer, = struct.unpack_from('<Q',instances,index*80)
                    if pointer:
                        check((folder/f'shape_{pointer:016x}.bin').is_file(), f'Missing world shape {pointer:016x}')
    shapes = list((root/'collision/native').glob('*/xcollision.bin')) + list(folder.glob('shape_*.bin'))
    shapes = [p for p in shapes if not p.name.endswith('_payload.bin')]
    counts['collision_records'] = len(shapes)
    check(bool(shapes), 'No native collision records')
    for file in shapes:
        record = data(file,96)
        if record is None or struct.unpack_from('<I',record,0x20)[0] == 0:
            continue
        payload = file.parent/'payload.bin' if file.name=='xcollision.bin' else file.with_name(file.stem+'_payload.bin')
        block = data(payload)
        check(block is not None and len(block)>=264 and struct.unpack_from('<Q',block)[0]+256==len(block),
              f'Incomplete native collision payload: {payload.relative_to(root)}')
    data(root/'collision/models.bin')
    return {'schema_version':1, 'scope':'native preservation and shading checks; not runtime validation',
            'passed':not errors, 'counts':counts, 'errors':errors}


def main():
    root = Path(sys.argv[1])
    report = audit(root)
    (root/'capture_manifest.json').write_text(json.dumps(report,indent=2))
    print(json.dumps(report['counts']))
    for error in report['errors'][:20]:
        print(error)
    print(f"Capture checks: {'PASS' if report['passed'] else 'FAIL'} ({len(report['errors'])} errors)")
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
