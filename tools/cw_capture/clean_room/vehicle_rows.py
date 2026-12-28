#!/usr/bin/env python3
"""vehicles.py live output -> placement rows the importer reads (<run>/models/vehicles.json).

Only the runtime-spawned vehicles (role != static): the game bakes static vehicle assemblies into the
district placements already (static.json), see docs/cw_clean_room/vehicle_assembly.md.

    python vehicle_rows.py <vehicles_raw.json> <vehicles.json>
"""
import json
import sys


def main(src, dst):
    vehicles = json.load(open(src))
    rows = []
    for v in vehicles:
        if v.get('role') == 'static':
            continue
        for part in v.get('parts', []):
            h = part.get('model_hash')
            if not h:
                continue
            x, y, z, w = part['quaternion']
            p = part['position']
            s = part.get('scale') or 1.0
            rows.append({
                'Name': part.get('name') or 'xmodel_%x' % h,
                'ModelHash': '0x%x' % h,
                'PlacementSource': 'vehicleassembly',
                'EntityIndex': v.get('entity_index'),
                'VehicleAsset': v.get('gdtasset'),
                'VehiclePreset': v.get('preset'),
                'Position': {'X': p[0], 'Y': p[1], 'Z': p[2]},
                'RotationQuaternion': {'W': w, 'X': x, 'Y': y, 'Z': z},
                'ModelScale': {'X': s, 'Y': s, 'Z': s},
            })
    json.dump(rows, open(dst, 'w'), indent=1)
    print('vehicle rows: %d parts from %d runtime vehicles' % (len(rows), len({r['EntityIndex'] for r in rows})))


if __name__ == '__main__':
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    main(sys.argv[1], sys.argv[2])
