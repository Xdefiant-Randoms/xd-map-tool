import json
import os
import shutil
import subprocess
import sys
import time

import deform
import manifest
import zombify

HERE = os.path.dirname(os.path.abspath(__file__))


def opt(name, default=None):
    return sys.argv[sys.argv.index(name) + 1] if name in sys.argv else default


def blender_run(blender, manifest_path, extra):
    cmd = [blender, "-b", "--factory-startup", "--python", os.path.join(HERE, "blender_scene.py"), "--",
           manifest_path, "--threads", "12"] + list(extra)
    done = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=False)
    for ln in done.stdout.splitlines():
        if ln.startswith(("RENDERED", "SAVED", "Traceback")) or "Error" in ln:
            print("   ", ln)
    return done.returncode


def complete_texture_set(char, textures_dir):
    copied = 0
    for entry in char.sheets.values():
        for path in entry["maps"].values():
            target = os.path.join(textures_dir, os.path.basename(path))
            if not os.path.isfile(target):
                shutil.copy2(path, target)
                copied += 1
    return copied


def main():
    exported, cast_path, out_root, blender = sys.argv[1:5]
    seed = int(opt("--seed", "1"))
    views = opt("--views", "front,threeq,back,face")
    samples = opt("--samples", "64")
    pose = opt("--pose", "bind")
    name = os.path.splitext(os.path.basename(cast_path))[0]
    out_dir = os.path.join(out_root, name)
    work = os.path.join(out_dir, "work")
    preview = os.path.join(out_dir, "preview")
    textures_dir = os.path.join(out_dir, "textures")
    os.makedirs(preview, exist_ok=True)
    os.makedirs(textures_dir, exist_ok=True)

    t0 = time.time()
    index = manifest.character_index(exported)
    if "--keep-textures" in sys.argv:
        char = zombify.Character(cast_path, index)
    else:
        char, _wounds = zombify.run(exported, cast_path, out_dir, seed, "--debug" in sys.argv)
    copied = complete_texture_set(char, textures_dir)
    print("textures %.1fs (%d unchanged sheets copied)" % (time.time() - t0, copied))

    zombie_cast = os.path.join(out_dir, name + "_zombie.cast")
    info = deform.deform(char, zombie_cast, jaw_degrees=float(opt("--jaw", "13")))
    print("mesh %s (jaw %.0f deg, %d verts moved)" % (os.path.basename(zombie_cast), info["jaw"], info["moved"]))

    def write_manifest(label, source, override, unpack=False):
        folder = os.path.join(work, label)
        os.makedirs(folder, exist_ok=True)
        data = manifest.build(cast_path, index, folder, override, unpack)
        data["cast"] = os.path.abspath(source)
        path = os.path.join(folder, "manifest.json")
        with open(path, "w") as f:
            json.dump(data, f, indent=1)
        return path

    t0 = time.time()
    zombie_manifest = write_manifest("zombie", zombie_cast, textures_dir)
    blender_run(blender, zombie_manifest, [
        "--out", os.path.join(preview, "zombie"), "--views", views, "--samples", samples, "--pose", pose,
        "--save-blend", os.path.join(out_dir, name + "_zombie.blend")])
    print("zombie renders %.1fs" % (time.time() - t0))

    if "--no-original" not in sys.argv:
        t0 = time.time()
        blender_run(blender, write_manifest("original", cast_path, None), [
            "--out", os.path.join(preview, "original"), "--views", views, "--samples", samples])
        print("original renders %.1fs" % (time.time() - t0))

    if "--glb" in sys.argv:
        export_manifest = write_manifest("export", zombie_cast, textures_dir, unpack=True)
        blender_run(blender, export_manifest, [
            "--out", os.path.join(preview, "unused"), "--views", "", "--plain",
            "--save-glb", os.path.join(out_dir, name + "_zombie.glb")])
        shutil.rmtree(os.path.join(work, "export"), ignore_errors=True)


if __name__ == "__main__":
    main()
