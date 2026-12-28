import os
import sys

from PIL import Image, ImageDraw


def main():
    root, out = sys.argv[1:3]
    view = sys.argv[3] if len(sys.argv) > 3 else "zombie_front"
    cols = int(sys.argv[4]) if len(sys.argv) > 4 else 10
    shots = []
    for name in sorted(os.listdir(root)):
        path = os.path.join(root, name, "preview", view + ".png")
        if os.path.isfile(path):
            shots.append((name, path))
    if not shots:
        raise SystemExit("no %s renders under %s" % (view, root))
    first = Image.open(shots[0][1])
    w = 220
    h = int(first.height * w / first.width)
    rows = (len(shots) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * w, rows * (h + 14)), (14, 14, 16))
    draw = ImageDraw.Draw(sheet)
    for i, (name, path) in enumerate(shots):
        im = Image.open(path).convert("RGB").resize((w, h), Image.LANCZOS)
        x, y = (i % cols) * w, (i // cols) * (h + 14)
        sheet.paste(im, (x, y))
        draw.text((x + 3, y + h + 1), name.replace("chr_", "")[:34], fill=(235, 235, 235))
    sheet.save(out)
    print(len(shots), "characters ->", out, sheet.size)


if __name__ == "__main__":
    main()
