#!/usr/bin/env python3
"""Second-image check: a 1920x1080 frame without an NVIDIA reference, scored against our own SMALL native output
(99 % of NVIDIA's edit on the portrait). OPT Ultra at the given work extents, edge-aware enlargement.
    python3 tools/crosscheck.py IMAGE.png WxH [WxH ...]"""
import subprocess, sys
from pathlib import Path
import numpy as np
from PIL import Image
ROOT = Path(__file__).resolve().parents[1]
import os
OUT = ROOT / "build/quality" / os.environ.get("CROSS_TAG", "cross")
OUT.mkdir(parents=True, exist_ok=True)
img = np.asarray(Image.open(sys.argv[1]).convert("RGBA"))
H, W = img.shape[:2]
full = OUT / "full.rgba8"; img.tofile(full)

def run(exe, net, layers, w, h):
    lo = img if (w, h) == (W, H) else np.asarray(Image.fromarray(img).resize((w, h), Image.BOX))
    lo = lo.copy(); lo[..., 3] = 255
    inp, out, cdir = OUT / f"in_{w}x{h}.rgba8", OUT / f"out_{exe}_{w}x{h}.rgba8", OUT / f"comp_{exe}_{w}x{h}"
    cdir.mkdir(exist_ok=True); lo.tofile(inp)
    env = {"PATH": "/usr/bin", "BENCH_OUT": str(out), "BENCH_W2": str(ROOT / "build/wilsjo2-shaders"),
           "BENCH_COMPOSE": f"{full} {W} {H} {cdir}"}
    r = subprocess.run([str(ROOT / "build" / exe), str(ROOT / "build/bench/generic"), str(inp), str(w), str(h), "120", net, layers],
                       capture_output=True, text=True, env=env, timeout=600)
    if r.returncode: sys.exit(r.stdout[-600:] + r.stderr[-600:])
    vit = next((l for l in r.stdout.splitlines() if l.startswith("ViT raster")), "")
    import re
    m = re.search(r"avg ([0-9.]+)", r.stdout)
    ms = float(m.group(1)) if m else 0.0
    if ms == 0.0:
        m = re.search(r"wall_ms p50 ([0-9.]+)", r.stdout); ms = float(m.group(1)) if m else 0.0
    global LAST_MS; LAST_MS = ms
    f = cdir / ("composed.rgba8" if (w, h) == (W, H) else "edge.rgba8")
    return np.fromfile(f, np.uint8).reshape(H, W, 4)[..., :3].astype(np.float64), vit

ref, _ = run("nr_bench", "1", "-1", W, H)
src = img[..., :3].astype(np.float64)
base = ((src - ref) ** 2).sum()
for e in sys.argv[2:]:
    w, h = map(int, e.split("x"))
    import os
    m = os.environ.get("MODEL", "OPTU")
    exe, net, lay = {"OPTU": ("nr_bench_int4", "2", "3"), "OPTP": ("nr_bench", "2", "2"), "SMALL": ("nr_bench", "1", "-1"), "EXP": ("nr_bench", "4", "-1")}[m]
    o, vit = run(exe, net, lay, w, h)
    pad = vit.split(": ")[1].split(";")[0] if vit else "?"
    print(f"{e:>10}  {LAST_MS:6.2f} ms  {100 * (1 - ((o - ref) ** 2).sum() / base):6.2f} %  {pad}", flush=True)
