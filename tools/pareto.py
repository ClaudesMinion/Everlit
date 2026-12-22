#!/usr/bin/env python3
"""The best picture per millisecond from build/quality/results.json (tools/quality.py).

    python3 tools/pareto.py [--metric edit|psnr|ssim]

Per screen: every configuration sorted by GPU time, the Pareto front marked (no other configuration
is both faster and better), and the cheapest configuration within reach of a few quality targets.
"""
import argparse, json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--metric", default="edit", choices=("edit", "psnr", "ssim"))
    ap.add_argument("--file", default="results.json", help="in build/quality/")
    a = ap.parse_args()
    rows = json.loads((ROOT / "build/quality" / a.file).read_text())
    for screen in dict.fromkeys(r["screen"] for r in rows):
        rs = [r for r in rows if r["screen"] == screen and r["model"] != "none"]
        base = next(r for r in rows if r["screen"] == screen and r["model"] == "none")
        rs.sort(key=lambda r: (r["ms"], -r[a.metric]))
        best, front = -1e9, set()
        for i, r in enumerate(rs):
            if r[a.metric] > best:
                best = r[a.metric]
                front.add(i)
        print(f"\n{screen}: no NR = PSNR {base['psnr']:.2f}, SSIM {base['ssim']:.5f}, edit 0 %")
        print(f"  {'':2}{'model':<6}{'scale':>6} {'work':>10} {'mode':<18}{'ms':>7}{'PSNR':>8}{'SSIM':>9}{'edit %':>8}")
        for i, r in enumerate(rs):
            mark = "* " if i in front else "  "
            print(f"  {mark}{r['model']:<6}{r['scale']:>6.2f} {r.get('work', ''):>10} {r['mode']:<18}{r['ms']:>7.2f}"
                  f"{r['psnr']:>8.2f}{r['ssim']:>9.5f}{r['edit']:>8.2f}")
        top = max(r[a.metric] for r in rs)
        for frac in (1.0, 0.98, 0.95, 0.90):
            target = top * frac if a.metric == "edit" else top - (1 - frac) * 10
            ok = [r for r in rs if r[a.metric] >= target]
            c = min(ok, key=lambda r: r["ms"])
            print(f"  cheapest with {a.metric} >= {target:.2f}: {c['model']} {c['scale']:.2f} {c['mode']} {c['ms']:.2f} ms")


if __name__ == "__main__":
    main()
