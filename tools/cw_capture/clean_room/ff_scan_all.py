import os, re, struct, sys, time
import ffread
vc, ic = int(sys.argv[1]), int(sys.argv[2])
pat = re.compile(re.escape(struct.pack("<I", vc)) + b".{4}" + re.escape(struct.pack("<I", ic)), re.S)
t0=time.time()
for fn in sorted(os.listdir(ffread.ZONE)):
    if not fn.endswith('.ff') or os.path.getsize(os.path.join(ffread.ZONE, fn)) < 100000: continue
    try:
        carry=b''; base=0; hits=[]
        with open(os.path.join(ffread.ZONE, fn),'rb') as f:
            _r, start = ffread.read_header(f)
            for pos, cs, rs, comp in ffread.chunks(f, start):
                raw = ffread.oodle_decompress(comp, rs)
                buf = carry+raw
                for m in pat.finditer(buf):
                    hits.append(base-len(carry)+m.start()-4)
                carry = buf[-16:]; base += rs
        if hits: print(fn, [hex(h) for h in hits], flush=True)
    except Exception as e:
        print(fn, 'ERR', e, flush=True)
print('done', time.time()-t0)
