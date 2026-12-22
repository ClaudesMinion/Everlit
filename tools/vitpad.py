#!/usr/bin/env python3
"""The ViT raster's padding class of a work extent, without the GPU (upstream nr_graph.cpp's rule on mkplan's plan).

    python3 tools/vitpad.py WxH [WxH ...]          one line per extent
    python3 tools/vitpad.py --screen 1920x1200     every 8-aligned extent of that aspect from 0.40 to 1.00
    python3 tools/vitpad.py --best 1920x1200       the zero-class extents (aspect within 1 %) that give the most
                                                   pixels for their predicted GPU time (the efficient sizes)

Predicted GPU ms = the plan's token count, fitted on 20 measured OPT Ultra extents on the 8060S (mean error 0.2 ms,
max 0.9; docs/GATES.md item 4): ms = TOKENS_A * tokens + TOKENS_B.

Classes: "zero" (rows or columns of zero padding: the 1080p native class, normal results), "edge" (padding from the
image's edge only: a different, warmer edit), "none" (no padding: the network collapses). See docs/GATES.md item 3.
"""
import subprocess, sys
from pathlib import Path

MKPLAN = Path(__file__).resolve().parents[1] / "build/prof/mkplan"


TOKENS_A, TOKENS_B = 3.644144e-06, 0.7943   # OPT Ultra, generic shaders, 8060S on AC + performance


def plan_steps(w, h):
    plan = subprocess.run([str(MKPLAN), str(w), str(h), "small"], capture_output=True, text=True, check=True).stdout
    return [l.split() for l in plan.splitlines() if l and not l.startswith("#")]


def predicted_ms(steps):
    return TOKENS_A * sum(int(s[5]) for s in steps) + TOKENS_B


def pad(w, h, steps=None):
    steps = steps or plan_steps(w, h)
    vit_first = min(int(s[0]) for s in steps if s[17].startswith("CCVit1D"))
    get = lambda block: next((int(s[3]), int(s[4])) for s in steps if int(s[0]) == block and int(s[1]) == 0)
    hw, ww = get(0)
    hc, wc = get(vit_first - 1)
    rh, rw = get(vit_first)
    ih, iw = (hw + 31) // 32, (ww + 31) // 32
    zr, zc, gr, gc = (ih + 1) // 2, (iw + 1) // 2, (hc + 1) // 2, (wc + 1) // 2
    er, zrows = max(0, min(rh, gr) - zr), max(0, rh - max(zr, gr))
    ec, zcols = max(0, min(rw, gc) - zc), max(0, rw - max(zc, gc))
    cls = "zero" if zrows or zcols else "edge" if er or ec else "none"
    return cls, f"raster {rw}x{rh} rows {er}e/{zrows}z cols {ec}e/{zcols}z"


def main():
    if sys.argv[1:2] == ["--best"]:
        W, H = map(int, sys.argv[2].split("x"))
        cands = []
        for w in range(round(W * 0.4 / 8) * 8, W + 1, 8):
            for h in {int(round(w * H / W / 8)) * 8 + d for d in (-8, 0, 8)}:
                if h > H or abs((w / h) / (W / H) - 1) > 0.01: continue
                steps = plan_steps(w, h)
                cls, d = pad(w, h, steps)
                if cls == "zero": cands.append((predicted_ms(steps), w * h, w, h, d))
        # cost comes in steps (the plan's token count): the largest extent of each step is the efficient one
        steps_by_cost = {}
        for ms, px, w, h, d in cands:
            k = round(ms, 1)
            if px > steps_by_cost.get(k, (0,))[0]: steps_by_cost[k] = (px, w, h, d)
        best = 0
        for k in sorted(steps_by_cost):
            px, w, h, d = steps_by_cost[k]
            if px > best:
                best = px
                print(f"{w}x{h:<5} scale {px ** 0.5 / (W * H) ** 0.5:.3f}  ~{k:5.1f} ms  {d}")
        return
    if sys.argv[1:2] == ["--screen"]:
        W, H = map(int, sys.argv[2].split("x"))
        seen = set()
        for i in range(40, 101):
            s = i / 100
            w, h = round(W * s / 8) * 8, round(H * s / 8) * 8
            if (w, h) in seen: continue
            seen.add((w, h))
            cls, d = pad(w, h)
            print(f"{s:.2f} {w}x{h:<5} {cls:<5} {d}")
    else:
        for e in sys.argv[1:]:
            cls, d = pad(*map(int, e.split("x")))
            print(f"{e:>10} {cls:<5} {d}")


if __name__ == "__main__":
    main()
