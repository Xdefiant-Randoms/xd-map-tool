import pathlib
import shutil
import re
import subprocess
import sys
import time

import os
GREYHOUND = pathlib.Path(os.environ.get("XD_GREYHOUND_DIR") or (pathlib.Path(__file__).parent / "Greyhound-UI-render-8c2b7e1-win-x64"))
BATCH = 60
NAME = re.compile(r'^\s*"Name":\s*"([^"]+)"')


def names_in(path):
    found = set()
    if not path.exists():
        return found
    with path.open(encoding="utf-8", errors="replace") as stream:
        for line in stream:
            m = NAME.match(line)
            if m:
                found.add(m.group(1))
    return found


def main():
    run = pathlib.Path(sys.argv[1]).resolve()
    out = pathlib.Path(sys.argv[2]).resolve()
    vertex_colours = "--vertex-colors" in sys.argv[3:]
    with_vertex_colours = "--with-vertex-colors" in sys.argv[3:]
    out.mkdir(parents=True, exist_ok=True)
    names = set()
    for rel in ("models/static.json", "models/non_static.json", "models/dynamic.json", "models/spline.json"):
        found = names_in(run / rel)
        print(f"{rel}: {len(found)} unique names", flush=True)
        names |= found
    names = sorted(names)
    (out / "model_names.txt").write_text("\n".join(names), encoding="utf-8")
    print(f"total unique models: {len(names)}", flush=True)

    env = dict(**__import__("os").environ, SUPERTERRAIN_PYTHON=str(GREYHOUND / "tools" / "runtime" / "python.exe"))
    failed = []
    started = time.time()
    for i in range(0, len(names), BATCH):
        batch = names[i:i + BATCH]
        if vertex_colours:
            cmd = [str(GREYHOUND / "Greyhound.exe"), "assets", "export", "--type", "model",
                   "--model-format", "cast", "--no-model-images", "--largest-lod", "--vertex-colors",
                   "--skip-existing", "--model-batch-root", str(out / "models_vc"), "--export-root", str(out)]
        else:
            cmd = [str(GREYHOUND / "Greyhound.exe"), "assets", "export", "--type", "model",
                   "--model-format", "cast", "--image-format", "png", "--model-images", "--largest-lod",
                   "--skip-existing", "--model-batch-root", str(out / "models"), "--export-root", str(out)]
            if with_vertex_colours:
                cmd.insert(9, "--vertex-colors")
        for name in batch:
            cmd += ["--name", name]
        result = subprocess.run(cmd, cwd=GREYHOUND, env=env, capture_output=True, text=True, errors="replace")
        status = "ok" if result.returncode == 0 else f"exit {result.returncode}"
        if result.returncode not in (0, 3):
            failed.append((i, result.returncode, result.stderr[-300:]))
        print(f"[{i + len(batch)}/{len(names)}] {status} ({time.time() - started:.0f}s)", flush=True)
    print(f"done; {len(failed)} failed batch(es)", flush=True)
    for i, code, err in failed:
        print(f"  batch at {i}: exit {code}: {err.strip()}", flush=True)
    if vertex_colours:
        copied = 0
        for cast in (out / "models_vc").glob("*/*.cast"):
            target = out / "models" / cast.parent.name / cast.name
            if target.parent.is_dir():
                shutil.copyfile(cast, target)
                copied += 1
        print(f"copied {copied} vertex-coloured casts over models/", flush=True)


if __name__ == "__main__":
    main()
