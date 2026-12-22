#!/usr/bin/env python3
"""Picture quality per millisecond: model x model resolution x enlargement, scored against NVIDIA.

    python3 tools/quality.py [--screens 1080p,1440p] [--scales 1,0.75,...] [--models SMALL,EXP,OPTU]

For each screen size it takes upstream's single-frame input and NVIDIA's own 310.9.16 output of it
(docs/ngx-verification), area-downscales the input to the model resolution, runs the real network on
the 8060S through build/nr_bench (GPU time + one single-pass output), and enlarges the result back to
the screen offline in numpy:
  residual-bilinear / residual-bicubic   frame + enlarged (network out - network in): upstream's
                                         default "matched residual" idea, with two filters
  classic-lanczos                        the network's output enlarged directly
The offline enlargement is for ranking; the in-engine one (wilsjo2_resolve.comp) is verified later.

Scores against NVIDIA: PSNR, SSIM, and "edit recovered" = 1 - |out - nv|^2 / |in - nv|^2 (100 % =
NVIDIA's picture, 0 % = no better than leaving the frame alone). Results: build/quality/results.json
and a table on stdout.
"""
import argparse, json, re, subprocess, sys
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
UP = ROOT / "upstream"
sys.path.insert(0, str(UP / "linux/test"))
from check_rdna3 import psnr, ssim  # noqa: E402

OUT = ROOT / "build/quality"
SCREENS = {"1080p": (1920, 1080), "1440p": (2560, 1440), "4k": (3840, 2160)}
MODELS = {"SMALL": ("nr_bench", "1", "-1"), "EXP": ("nr_bench", "4", "-1"), "OPTP": ("nr_bench", "2", "2"),
          "OPTU": ("nr_bench_int4", "2", "3")}
ROOTDIR = ROOT / "build/bench/turbo"   # --root changes it


def load(path, size=None):
    im = Image.open(path).convert("RGB")
    assert size is None or im.size == size, (path, im.size)
    return np.asarray(im, np.float64)


def resize_f(a, size, resample):
    # per channel in float, so negative residuals survive
    return np.stack([np.asarray(Image.fromarray(a[..., c].astype(np.float32), "F").resize(size, resample), np.float64)
                     for c in range(a.shape[2])], -1)


def ROOTDIR_SET(path):
    global ROOTDIR
    ROOTDIR = Path(path)


def run_network(model, rgb_lo, tag, full=None):
    """GPU ms and the network's answer; with `full` (the screen's RGBA8 file, W, H) also the composition stage's
    pictures in each enlargement mode, {mode: rgb} (tests/nr_bench.cpp BENCH_COMPOSE)."""
    exe, network, layers = MODELS[model]
    h, w = rgb_lo.shape[:2]
    inp, out = OUT / f"in_{tag}.rgba8", OUT / f"out_{tag}.rgba8"
    rgba = np.concatenate([np.clip(np.rint(rgb_lo), 0, 255).astype(np.uint8),
                           np.full((h, w, 1), 255, np.uint8)], -1)
    rgba.tofile(inp)
    env = {"BENCH_OUT": str(out), "PATH": "/usr/bin"}
    cdir = OUT / f"comp_{tag}"
    if full:
        cdir.mkdir(exist_ok=True)
        env.update(BENCH_W2=str(ROOT / "build/wilsjo2-shaders"), BENCH_COMPOSE=f"{full[0]} {full[1]} {full[2]} {cdir}")
    r = subprocess.run([str(ROOT / "build" / exe), str(ROOTDIR), str(inp), str(w), str(h), "120", network, layers],
                       capture_output=True, text=True, env=env, timeout=600)
    # GPU time from the runtime's timestamps; the ring reports only some frames, so fall back to wall time
    m = re.search(r"avg ([0-9.]+)", r.stdout)
    if m and float(m.group(1)) == 0:
        m = re.search(r"wall_ms p50 ([0-9.]+)", r.stdout)
    if r.returncode or not m or not out.exists():
        sys.exit(f"{model} {tag}: nr_bench failed\n{r.stdout[-800:]}{r.stderr[-800:]}")
    (OUT / f"log_{tag}.txt").write_text(r.stdout + r.stderr)
    got = np.fromfile(out, np.uint8).reshape(h, w, 4)[..., :3].astype(np.float64)
    comp = {}
    if full:
        for f in sorted(cdir.glob("*.rgba8")):
            comp[f.stem] = np.fromfile(f, np.uint8).reshape(full[2], full[1], 4)[..., :3].astype(np.float64)
    return float(m.group(1)), got, comp


def scores(out, inp, nv):
    o = np.clip(np.rint(out), 0, 255)
    base = ((inp - nv) ** 2).sum()
    return {"psnr": round(psnr(o, nv), 3), "ssim": round(ssim(o, nv), 5),
            "edit": round(100 * (1 - ((o - nv) ** 2).sum() / base), 2)}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--screens", default="1080p,1440p")
    ap.add_argument("--scales", default="1,0.75,0.67,0.6,0.5,0.4")
    ap.add_argument("--models", default="SMALL,EXP,OPTU")
    ap.add_argument("--root", default="build/bench/turbo", help="bench root (shader set): build/bench/turbo or build/bench/generic")
    ap.add_argument("--out", default="results.json")
    ap.add_argument("--engine", action="store_true", help="enlarge with the composition stage (all its modes), not numpy")
    a = ap.parse_args()
    ROOTDIR_SET(a.root)
    OUT.mkdir(parents=True, exist_ok=True)
    rows = []
    for screen in a.screens.split(","):
        if a.scales.startswith("range:"):
            lo_, hi_, st_ = map(float, a.scales[6:].split(":"))
            a.scales = ",".join(f"{lo_ + i * st_:.3f}" for i in range(int(round((hi_ - lo_) / st_)) + 1))
        W, H = SCREENS[screen]
        inp = load(UP / f"docs/ngx-verification/310.8.0/single-frame-inputs/{W}x{H}.png", (W, H))
        nv = load(UP / f"docs/ngx-verification/310.9.16/single-frame-outputs/{W}x{H}_nvidia.png", (W, H))
        rows.append({"screen": screen, "model": "none", "scale": 0, "mode": "input", "ms": 0.0, **scores(inp, inp, nv)})
        for model in a.models.split(","):
            for s in map(float, a.scales.split(",")):
                w, h = (W, H) if s == 1 else (max(8, round(W * s / 8) * 8), max(8, round(H * s / 8) * 8))
                lo = inp if s == 1 else np.asarray(Image.fromarray(inp.astype(np.uint8)).resize((w, h), Image.BOX), np.float64)
                tag = f"{screen}_{model}_{w}x{h}"
                if a.engine:
                    full = OUT / f"full_{screen}.rgba8"
                    if not full.exists():
                        np.asarray(Image.open(UP / f"docs/ngx-verification/310.8.0/single-frame-inputs/{W}x{H}.png").convert("RGBA")).tofile(full)
                    ms, net, outs = run_network(model, lo, tag, (full, W, H))
                    if s == 1: outs["native"] = net
                else:
                  ms, net, _ = run_network(model, lo, tag)
                  outs = {"native": net} if s == 1 else {
                      "residual-bilinear": inp + resize_f(net - lo, (W, H), Image.BILINEAR),
                      "residual-bicubic": inp + resize_f(net - lo, (W, H), Image.BICUBIC),
                      "classic-lanczos": resize_f(net, (W, H), Image.LANCZOS)}
                for mode, o in outs.items():
                    row = {"screen": screen, "model": model, "scale": s, "work": f"{w}x{h}", "mode": mode, "ms": round(ms, 2),
                           **scores(o, inp, nv)}
                    rows.append(row)
                    print(f"{screen} {model:<5} {s:4.2f} {w}x{h:<5} {mode:<18} {ms:6.2f} ms  PSNR {row['psnr']:6.2f}  "
                          f"SSIM {row['ssim']:.5f}  edit {row['edit']:6.2f} %", flush=True)
    (OUT / a.out).write_text(json.dumps(rows, indent=1))


if __name__ == "__main__":
    main()
