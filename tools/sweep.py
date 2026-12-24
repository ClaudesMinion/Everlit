#!/usr/bin/env python3
"""Time upstream's small network under variants, back to back, with nr_graph --per-layer.

    python3 tools/sweep.py [--res 1440x810] [--spv DIR] [--rounds 3] VARIANT...

A VARIANT is `label:NAME=value,NAME=value` of environment variables (nr_graph reads
NR_PERSIST_WG_<C>, NR_PERSIST_LEVELS, NR_STRAG_PCT_ENV, ...), or `label:@DIR` for another
shader folder (a rebuilt pipeline set), or `label:--flag=value` for nr_graph flags.
The baseline (no change) runs first in every round; rounds interleave so clock drift hits
all variants alike. Prints the sum of the dispatches (median over rounds) and the change against
the baseline, plus the per-kernel lines that moved by more than 2 %.
Run with the GPU otherwise idle, on mains power in the performance profile.
"""
import argparse, os, re, statistics, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PROF = ROOT / "build" / "prof"
UP = ROOT / "upstream"
MODEL = Path.home() / ".local/share/everlit/weights/310.9.16/CC_SMALL_FP8.bin"


def inputs(w, h):
    plan = PROF / f"plan_{w}x{h}.txt"
    if not plan.exists():
        plan.write_text(subprocess.run([str(PROF / "mkplan"), str(w), str(h), "small"],
                                       capture_output=True, text=True, check=True).stdout)
    blob = PROF / f"in_{w}x{h}.f32"
    if not blob.exists():
        import numpy as np
        from PIL import Image
        im = Image.open(UP / "docs/ngx-verification/310.8.0/single-frame-inputs/1920x1080.png").convert("RGBA")
        if (w, h) != im.size:
            im = im.resize((w, h), Image.LANCZOS)
        (np.asarray(im, np.float32).reshape(-1, 4) / 255).tofile(blob)
    return plan, blob


def run(w, h, spv, env, flags):
    plan, blob = inputs(w, h)
    cmd = [str(PROF / "nr_graph"), "--plan", str(plan), "--model-pack", str(MODEL), "--spv-dir", str(spv),
           "--host-boundary", "--reuse", "--source-width", str(w), "--source-height", str(h),
           "--in-image", str(blob), "--warmup", "3", "--repeats", "10", "--per-layer"] + flags
    r = subprocess.run(cmd, capture_output=True, text=True, env={**os.environ, **env}, timeout=600)
    total, kernels = None, {}
    for line in r.stdout.splitlines():
        m = re.match(r"\S+/(\S+)\s+\d+\s+\d+\s+[0-9.]+\s+([0-9.]+)\s+[0-9.]+%", line)
        if m:
            kernels[m.group(1)] = kernels.get(m.group(1), 0.0) + float(m.group(2))
        m = re.match(r"sum of the dispatches\s+\d+\s+([0-9.]+)", line)
        if m:
            total = float(m.group(1))
    if total is None:
        sys.exit(f"nr_graph failed ({' '.join(cmd[-3:])}):\n{r.stdout[-1500:]}{r.stderr[-1500:]}")
    return total, kernels


def parse(v):
    label, _, spec = v.partition(":")
    env, flags, spv = {}, [], None
    for item in filter(None, spec.split(",")):
        if item.startswith("@"):
            spv = Path(item[1:])
        elif item.startswith("--"):
            flags += item.split("=", 1)
        else:
            k, _, val = item.partition("=")
            env[k] = val
    return label, env, flags, spv


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--res", default="1440x810")
    ap.add_argument("--spv", default=str(UP / "build/linux/rdna3/network"))
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("variants", nargs="+")
    a = ap.parse_args()
    w, h = map(int, a.res.split("x"))
    variants = [("baseline", {}, [], None)] + [parse(v) for v in a.variants]
    results = {v[0]: [] for v in variants}
    for _ in range(a.rounds):
        for label, env, flags, spv in variants:
            results[label].append(run(w, h, spv or a.spv, env, flags))
    base = statistics.median(t for t, _ in results["baseline"])
    bk = {k: statistics.median(r[1].get(k, 0) for r in results["baseline"]) for k in results["baseline"][0][1]}
    print(f"{a.res}, {a.rounds} rounds, sum of dispatches (median):")
    for label, *_ in variants:
        t = statistics.median(x for x, _ in results[label])
        spread = max(x for x, _ in results[label]) - min(x for x, _ in results[label])
        line = f"  {label:<22} {t:7.3f} ms  ({(t - base) / base * 100:+5.1f} %, spread {spread:.3f})"
        if label != "baseline":
            ks = {k: statistics.median(r[1].get(k, 0) for r in results[label]) for k in bk}
            moved = [f"{k} {bk[k]:.2f}->{ks[k]:.2f}" for k in bk if bk[k] > 0.05 and abs(ks[k] - bk[k]) / bk[k] > 0.02]
            if moved:
                line += "\n      " + ", ".join(moved)
        print(line)


if __name__ == "__main__":
    main()
