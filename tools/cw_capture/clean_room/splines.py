#!/usr/bin/env python3
"Cold War spline source records -> splined_models.json (the file import/cw/spline_controls reads)."
import argparse
import json
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))

GFX_MAP_INSTANCES, GFX_MAP_SEGMENTS = 0x448, 0x458
INSTANCE_STRIDE, SEGMENT_STRIDE = 100, 192


def decode_segments(blob):
    out = []
    for i in range(len(blob) // SEGMENT_STRIDE):
        f = struct.unpack_from('<48f', blob, i * SEGMENT_STRIDE)
        out.append({
            'SegmentIndex': i,
            'distFromStartNode': [f[0]][0],
            'length': f[1],
            'bezierEval': list(f[2:14]),
            'entBezierDerEval': list(f[14:23]),
            'entToAlignedRowMajor': list(f[23:32]),
            'modelToWldRowMajor': list(f[32:41]),
            'modelToWld_origin': list(f[41:44]),
            'bankAngleBezierEval': list(f[44:48]),
        })
    return out


def decode_instances(blob, segment_count):
    out = []
    for i in range(len(blob) // INSTANCE_STRIDE):
        w = struct.unpack_from('<25I', blob, i * INSTANCE_STRIDE)
        f = struct.unpack_from('<25f', blob, i * INSTANCE_STRIDE)
        if w[0] == 0 and w[1] == 0:
            continue
        rec = {
            'SplineInstanceIndex': i,
            'modelXExtent': f[0], 'instanceLength': f[1],
            'modelSplineOrigin': list(f[2:5]), 'distFromStartNode': f[5],
            'modelScale': f[6], 'upDownOffset': f[7], 'leftRightOffset': f[8],
            'segmentBegin': w[9], 'segmentEnd': w[10], 'spliningAxisType': w[11],
            'prefabScale': f[12], 'prefabOrigin': list(f[13:16]), 'prefabAxisRowMajor': list(f[16:25]),
        }
        out.append(rec)
    return out


def build_json(instances_blob, segments_blob, readback_unchanged=True):
    segs = decode_segments(segments_blob)
    return {
        'schema': 'cw-model-splines-v1',
        'status': 'captured_source_data',
        'instances': {'count': len(instances_blob) // INSTANCE_STRIDE, 'stride': INSTANCE_STRIDE,
                      'readback_unchanged': readback_unchanged, 'file': 'splines/instances.bin'},
        'segments': {'count': len(segs), 'stride': SEGMENT_STRIDE,
                     'readback_unchanged': readback_unchanged, 'file': 'splines/segments.bin'},
        'segment_end_exclusive': True,
        'Segments': segs,
        'Instances': decode_instances(instances_blob, len(segs)),
    }


def compare(mine, gt):
    bad = 0
    for key, label in (('Segments', 'segments'), ('Instances', 'instances')):
        a, b = mine[key], gt[key]
        if len(a) != len(b):
            print('%s: count %d vs %d' % (label, len(a), len(b)))
            bad += 1
            continue
        worst = 0.0
        mism = 0
        for x, y in zip(a, b):
            for k, v in y.items():
                w = x.get(k)
                vs = v if isinstance(v, list) else [v]
                ws = w if isinstance(w, list) else [w]
                for p, q in zip(ws, vs):
                    d = abs(p - q)
                    worst = max(worst, d)
                    if d > 1e-5 * max(1.0, abs(q)):
                        mism += 1
        print('%s: %d records, %d field mismatches, worst abs diff %.3g' % (label, len(a), mism, worst))
        bad += mism
    for k in ('count', 'stride'):
        for blk in ('instances', 'segments'):
            if mine[blk][k] != gt[blk][k]:
                print('%s.%s %r vs %r' % (blk, k, mine[blk][k], gt[blk][k]))
                bad += 1
    return bad


def offline(args):
    ib = open(os.path.join(args.folder, 'instances.bin'), 'rb').read()
    sb = open(os.path.join(args.folder, 'segments.bin'), 'rb').read()
    doc = build_json(ib, sb)
    print('decoded %d instance slots (%d used), %d segments' % (len(ib) // INSTANCE_STRIDE, len(doc['Instances']), len(doc['Segments'])))
    if args.compare:
        gt = json.load(open(args.compare))
        print('mismatches:', compare(doc, gt))
    if args.out:
        json.dump(doc, open(args.out, 'w'))
        print('wrote', args.out)


def read_buffer(game, gfx_map, offset):
    desc_ptr = game.u64(gfx_map + offset)
    desc = game.read(desc_ptr, 56)
    data, stride, count = struct.unpack_from('<QII', desc, 0)
    size = struct.unpack_from('<I', desc, 0x2C)[0]
    if stride * count != size:
        raise SystemExit('descriptor at gfx_map+0x%X: stride*count != size (%d*%d vs %d)' % (offset, stride, count, size))
    a = game.read(data, size)
    b = game.read(data, size)
    return stride, count, a, a is not None and a == b


def live(args):
    from cw_mem import Game
    game = Game()
    gfx_map = game.gfx_map()
    s1, c1, ib, ok1 = read_buffer(game, gfx_map, GFX_MAP_INSTANCES)
    s2, c2, sb, ok2 = read_buffer(game, gfx_map, GFX_MAP_SEGMENTS)
    if (s1, s2) != (INSTANCE_STRIDE, SEGMENT_STRIDE):
        raise SystemExit('unexpected strides %d / %d - layout changed' % (s1, s2))
    os.makedirs(os.path.join(args.out, 'splines'), exist_ok=True)
    open(os.path.join(args.out, 'splines', 'instances.bin'), 'wb').write(ib)
    open(os.path.join(args.out, 'splines', 'segments.bin'), 'wb').write(sb)
    doc = build_json(ib, sb, ok1 and ok2)
    path = os.path.join(args.out, 'splined_models.json')
    json.dump(doc, open(path, 'w'))
    print('wrote %s: %d instances (%d used), %d segments, readback stable %s' % (path, c1, len(doc['Instances']), c2, ok1 and ok2))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    a = sp.add_parser('offline')
    a.add_argument('folder')
    a.add_argument('--compare')
    a.add_argument('--out')
    b = sp.add_parser('live')
    b.add_argument('--out', required=True)
    args = ap.parse_args()
    offline(args) if args.cmd == 'offline' else live(args)


if __name__ == '__main__':
    main()
