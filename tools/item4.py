#!/usr/bin/env python3
"""Tuning item 4: the downscale filter before the network and the Detail strength (TransferStrength) of the
edge-aware composition, at given work extents, against our SMALL native output at the screen size.

    python3 tools/item4.py IMAGE.png WxH [WxH ...]

Filters: area (the default so far), triangle / bicubic / lanczos (PIL, antialiased), point (one bilinear tap
at each work pixel's centre, as a GPU sampler does without mips: upstream's "bilinear before encoding").
Strengths 0.75 .. 2 come from one network run each (tests/nr_bench.cpp BENCH_COMPOSE_T).
"""
import os, subprocess, sys
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/quality" / os.environ.get("ITEM4_TAG", "item4")
OUT.mkdir(parents=True, exist_ok=True)
STRENGTHS = os.environ.get("ITEM4_T", "0.75,1.25,1.5,2").split(",")
img = np.asarray(Image.open(sys.argv[1]).convert("RGBA"))
H, W = img.shape[:2]
full = OUT / "full.rgba8"
img.tofile(full)


def point(a, w, h):
    # one bilinear tap per work pixel at its centre, in the source's pixel grid (no prefilter)
    a = a.astype(np.float64)
    ys = (np.arange(h) + 0.5) * (H / h) - 0.5
    xs = (np.arange(w) + 0.5) * (W / w) - 0.5
    y0 = np.clip(np.floor(ys).astype(int), 0, H - 2); x0 = np.clip(np.floor(xs).astype(int), 0, W - 2)
    fy = np.clip(ys - y0, 0, 1)[:, None, None]; fx = np.clip(xs - x0, 0, 1)[None, :, None]
    r = lambda yy, xx: a[yy][:, xx]
    top = r(y0, x0) * (1 - fx) + r(y0, x0 + 1) * fx
    bot = r(y0 + 1, x0) * (1 - fx) + r(y0 + 1, x0 + 1) * fx
    return np.clip(np.rint(top * (1 - fy) + bot * fy), 0, 255).astype(np.uint8)


FILTERS = {"area": Image.BOX, "triangle": Image.BILINEAR, "bicubic": Image.BICUBIC, "lanczos": Image.LANCZOS, "point": None}


def run(exe, net, layers, w, h, filt, strengths=()):
    if (w, h) == (W, H):
        lo = img.copy()
    elif FILTERS[filt] is None:
        lo = point(img, w, h)
    else:
        lo = np.asarray(Image.fromarray(img).resize((w, h), FILTERS[filt])).copy()
    lo[..., 3] = 255
    tag = f"{exe}_{w}x{h}_{filt}"
    inp, out, cdir = OUT / f"in_{tag}.rgba8", OUT / f"out_{tag}.rgba8", OUT / f"comp_{tag}"
    cdir.mkdir(exist_ok=True)
    lo.tofile(inp)
    env = {"PATH": "/usr/bin", "BENCH_OUT": str(out), "BENCH_W2": str(ROOT / "build/wilsjo2-shaders"),
           "BENCH_COMPOSE": f"{full} {W} {H} {cdir}", "BENCH_COMPOSE_T": ",".join(strengths)}
    r = subprocess.run([str(ROOT / "build" / exe), str(ROOT / "build/bench/generic"), str(inp), str(w), str(h), "12", net, layers],
                       capture_output=True, text=True, env=env, timeout=600)
    if r.returncode:
        sys.exit(r.stdout[-600:] + r.stderr[-600:])
    load = lambda name: np.fromfile(cdir / f"{name}.rgba8", np.uint8).reshape(H, W, 4)[..., :3].astype(np.float64)
    if (w, h) == (W, H):
        return {"1": load("composed")}
    return {"1": load("edge"), **{t: load(f"edge_t{t}") for t in strengths}}


ref = run("nr_bench", "1", "-1", W, H, "area")["1"]
src = img[..., :3].astype(np.float64)
base = ((src - ref) ** 2).sum()
score = lambda o: 100 * (1 - ((o - ref) ** 2).sum() / base)
print(f"{'extent':>10} {'filter':<9}" + "".join(f"{'T=' + t:>8}" for t in ["1"] + STRENGTHS))
for e in sys.argv[2:]:
    w, h = map(int, e.split("x"))
    for filt in FILTERS:
        outs = run("nr_bench_int4", "2", "3", w, h, filt, STRENGTHS)
        print(f"{e:>10} {filt:<9}" + "".join(f"{score(outs[t]):8.2f}" for t in ["1"] + STRENGTHS), flush=True)
