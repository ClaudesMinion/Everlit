#!/usr/bin/env python3
"""The fixed test pictures: how much of Native's change each quality reproduces.

    python3 tools/bench.py add a|b PICTURE...    copies pictures into a set and notes their names and hashes
    python3 tools/bench.py check                 is every picture there, unchanged, and nothing else?
    python3 tools/bench.py match [--size 2560x1600] [--foveated 0|1] [--build DIR]

The pictures are game pictures: they stay in ~/.local/share/everlit/bench/{a,b}, never in the repository. tests/bench_set.txt has
their names and SHA-256. Set a is for choosing between settings, set b has no part in a choice and says whether it holds elsewhere.
match refuses to run when the set on disk is not the one in that file: numbers from different pictures do not compare.
Match = 1 - |out - native|^2 / |in - native|^2, native being the whole network without Foveated; every frame, Steady lighting off.
"""
import argparse, hashlib, shutil, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LIST = ROOT / "tests/bench_set.txt"
HOME = Path.home() / ".local/share/everlit/bench"
LEVELS = [("Native", "native"), ("Quality", "high"), ("Balanced", "balanced"), ("Performance", "faster"), ("Ultra Performance", "fastest")]


def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest()


def listed():
    if not LIST.exists(): return {}
    return {n: h for h, n in (l.split(None, 1) for l in LIST.read_text().splitlines() if l.strip() and l[0] != "#")}


def write(entries):
    LIST.write_text("# The fixed test pictures (tools/bench.py): SHA-256 and name. The pictures themselves are not in the repository.\n"
                    + "".join(f"{h}  {n}\n" for n, h in sorted(entries.items())))


def problems():
    want = listed(); have = {str(p.relative_to(HOME)): p for s in "ab" for p in sorted((HOME / s).glob("*")) if p.is_file()}
    out = [f"missing: {n}" for n in want if n not in have] + [f"not in the list: {n}" for n in have if n not in want]
    out += [f"changed: {n}" for n in want if n in have and sha(have[n]) != want[n]]
    return out or ([] if want else ["the list is empty"])


def match(a):
    import numpy as np
    from PIL import Image
    W, H = map(int, a.size.split("x")); exe = Path(a.build).resolve() / "chain_test"; score = {k: {"a": [], "b": []} for k, _ in LEVELS}
    with tempfile.TemporaryDirectory() as t:
        src, dst = Path(t) / "in.rgba8", Path(t) / "out.rgba8"

        def run(preset, fovea):
            r = subprocess.run([exe, src, str(W), str(H), "--format", "rgba8", "--preset", preset, "--full", "1", "--foveated", str(fovea), "--frames", "2", "--dump-raw", dst], capture_output=True, text=True)
            if r.returncode: sys.exit(f"{preset}: {r.stderr[-400:]}")
            return np.fromfile(dst, np.uint8).reshape(H, W, 4)[..., :3].astype(np.float32)
        for name in sorted(listed()):
            im = Image.open(HOME / name).convert("RGB"); k = max(W / im.width, H / im.height)   # fills the screen, the middle of it
            im = im.resize((max(W, round(im.width * k)), max(H, round(im.height * k))), Image.LANCZOS) if k != 1 else im
            x, y = (im.width - W) // 2, (im.height - H) // 2; im = im.crop((x, y, x + W, y + H)).convert("RGBA"); src.write_bytes(im.tobytes())
            given = np.asarray(im)[..., :3].astype(np.float32); native = run("native", 0); change = ((given - native) ** 2).sum()
            line = []
            for label, preset in LEVELS:
                m = 100 * (1 - ((run(preset, a.foveated) - native) ** 2).sum() / change); score[label][name[0]].append(m); line.append(f"{m:4.0f}")
            print(f"{name:40s} {' '.join(line)}", flush=True)
    n = {s: len(score["Native"][s]) for s in "ab"}; print(f"\n{a.size}, Foveated {'on' if a.foveated else 'off'}, {n['a']} pictures in a, {n['b']} in b; mean (worst)")
    for label, _ in LEVELS: print(f"| {label} | " + " / ".join(f"{np.mean(v):.0f} ({min(v):.0f})" if v else "-" for v in score[label].values()) + " % |")


p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter); c = p.add_subparsers(dest="do", required=True)
q = c.add_parser("add"); q.add_argument("set", choices="ab"); q.add_argument("pictures", nargs="+", type=Path)
c.add_parser("check")
q = c.add_parser("match"); q.add_argument("--size", default="2560x1600"); q.add_argument("--foveated", type=int, default=1); q.add_argument("--build", default=ROOT / "build")
a = p.parse_args()
if a.do == "add":
    e = listed(); (HOME / a.set).mkdir(parents=True, exist_ok=True)
    for f in a.pictures:
        n = f"{a.set}/{f.name.replace(' ', '_')}"
        if n in e and e[n] != sha(f): sys.exit(f"{n} is in the set already, with another picture")
        if sha(f) in e.values() and n not in e: sys.exit(f"{f.name}: this picture is in the set already")
        if not (HOME / n).exists(): shutil.copy2(f, HOME / n)
        e[n] = sha(HOME / n)
    write(e); print(len(e), "pictures")
else:
    bad = problems()
    if bad: print("\n".join(bad), "\nNot the fixed set: no match is reported.", sep="\n"); sys.exit(1)
    if a.do == "check": print(len(listed()), "pictures, all as listed")
    else: match(a)
