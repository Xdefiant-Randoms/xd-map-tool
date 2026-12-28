import os
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

from PIL import Image, ImageDraw

import inventory_filter

HERE = os.path.dirname(os.path.abspath(__file__))


def opt(name, default=None):
    return sys.argv[sys.argv.index(name) + 1] if name in sys.argv else default


def main():
    exported, out_root, blender = sys.argv[1:4]
    only = [s.lower() for s in opt("--only", "").split(",") if s]
    workers = int(opt("--workers", "2"))
    views = opt("--views", "front,face")
    samples = opt("--samples", "40")
    seed = int(opt("--seed", "1"))
    casts = inventory_filter.full_bodies(exported)
    if only:
        casts = [c for c in casts if any(o in os.path.basename(c).lower() for o in only)]
    os.makedirs(out_root, exist_ok=True)

    def job(item):
        number, cast_path = item
        name = os.path.splitext(os.path.basename(cast_path))[0]
        done = os.path.join(out_root, name, "preview", "zombie_%s.png" % views.split(",")[-1])
        if "--skip-done" in sys.argv and os.path.isfile(done):
            return name, 0.0, "kept"
        t0 = time.time()
        cmd = [sys.executable, os.path.join(HERE, "make_zombie.py"), exported, cast_path, out_root, blender,
               "--views", views, "--samples", samples, "--seed", str(seed + number)]
        run = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=False)
        with open(os.path.join(out_root, name + ".log"), "w", encoding="utf-8") as f:
            f.write(run.stdout)
        status = "ok" if run.returncode == 0 and os.path.isfile(done) else "FAILED"
        return name, time.time() - t0, status

    names = []
    with ThreadPoolExecutor(max_workers=workers) as pool:
        for name, seconds, status in pool.map(job, list(enumerate(casts))):
            print("%-44s %6.0fs %s" % (name, seconds, status), flush=True)
            if status != "FAILED":
                names.append(name)

    first, last = views.split(",")[0], views.split(",")[-1]
    tile_w, tile_h = 300, 466
    per_page = 6
    for page in range(0, len(names), per_page):
        chunk = names[page:page + per_page]
        sheet = Image.new("RGB", (3 * tile_w, len(chunk) * (tile_h + 16)), (14, 14, 16))
        draw = ImageDraw.Draw(sheet)
        for row, name in enumerate(chunk):
            y = row * (tile_h + 16)
            shots = [("original_%s.png" % first, None), ("zombie_%s.png" % first, None), ("zombie_%s.png" % last, "square")]
            for col, (file, shape) in enumerate(shots):
                path = os.path.join(out_root, name, "preview", file)
                if not os.path.isfile(path):
                    continue
                im = Image.open(path).convert("RGB")
                if shape == "square":
                    im = im.resize((tile_w, tile_w), Image.LANCZOS)
                    sheet.paste(im, (col * tile_w, y + (tile_h - tile_w) // 2))
                else:
                    im = im.resize((tile_w, tile_h), Image.LANCZOS)
                    sheet.paste(im, (col * tile_w, y))
            draw.text((4, y + tile_h + 2), name, fill=(235, 235, 235))
        target = os.path.join(out_root, "review_%d.png" % (page // per_page))
        sheet.save(target)
        print("sheet", target, flush=True)


if __name__ == "__main__":
    main()
