import os
import subprocess
import sys

from PIL import Image, ImageDraw

import manifest
import inventory_filter

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    exported, out_dir, blender = sys.argv[1:4]
    only = sys.argv[4].lower() if len(sys.argv) > 4 else ""
    os.makedirs(out_dir, exist_ok=True)
    index = manifest.character_index(exported)
    shots = []
    for cast_path in inventory_filter.full_bodies(exported):
        name = os.path.splitext(os.path.basename(cast_path))[0]
        if only and only not in name.lower():
            continue
        work = os.path.join(out_dir, name)
        shot = os.path.join(work, "roster_front.png")
        if not os.path.isfile(shot):
            os.makedirs(work, exist_ok=True)
            data = manifest.build(cast_path, index, work)
            import json
            with open(os.path.join(work, "manifest.json"), "w") as f:
                json.dump(data, f, indent=1)
            subprocess.run([blender, "-b", "--factory-startup", "--python", os.path.join(HERE, "blender_scene.py"),
                            "--", os.path.join(work, "manifest.json"), "--out", os.path.join(work, "roster"),
                            "--views", "front", "--samples", "20", "--percent", "50", "--threads", "12"],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
        if os.path.isfile(shot):
            shots.append((name, shot))
            print("ok", name, flush=True)
        else:
            print("FAILED", name, flush=True)
    cols = 8
    w, h = 450, 700
    for page in range(0, len(shots), cols * 2):
        chunk = shots[page:page + cols * 2]
        rows = (len(chunk) + cols - 1) // cols
        sheet = Image.new("RGB", (cols * w // 2, rows * (h // 2 + 14)), (16, 16, 18))
        draw = ImageDraw.Draw(sheet)
        for i, (name, shot) in enumerate(chunk):
            im = Image.open(shot).convert("RGB").resize((w // 2, h // 2), Image.LANCZOS)
            x, y = (i % cols) * (w // 2), (i // cols) * (h // 2 + 14)
            sheet.paste(im, (x, y))
            draw.text((x + 3, y + h // 2 + 1), name.replace("chr_", "")[:34], fill=(235, 235, 235))
        target = os.path.join(out_dir, "roster_%d.png" % (page // (cols * 2)))
        sheet.save(target)
        print("sheet", target, flush=True)


main()
