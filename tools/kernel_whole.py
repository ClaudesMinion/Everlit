#!/usr/bin/env python3
"""The whole network as a game runs it, for shader folders against the installed ones: no barrier added, kernels overlap.

    python3 tools/kernel_whole.py [--res 1344x832] [--rounds 5] FOLDER ...

FOLDER is made by tools/kernel_try.py or tools/tune_shaders.py. A kernel's own time (kernel_map.py, kernel_try.py) can shrink
without the network getting faster, when nothing waits for it: this decides. Order turns round every round; the change is the
mean of each round's own, with its standard error. See tools/kernel_map.py for the conditions.
"""
import argparse, re, statistics
from pathlib import Path
import kernel_map as km


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--res", default="1344x832")
    ap.add_argument("--rounds", type=int, default=5)
    km.options(ap)
    ap.add_argument("folders", nargs="+", type=Path)
    a = ap.parse_args()
    km.choose(a)
    km.build(); w, h = map(int, a.res.split("x"))
    run = {"installed": km.ULTRA / "shaders"} | {f.name: f for f in a.folders}
    got = {n: [] for n in run}
    for i in range(a.rounds):
        for n in list(run)[::-1 if i % 2 else 1]:
            out = km.run(w, h, run[n], "--warmup", "30", "--repeats", "120").stdout
            got[n].append(float(re.search(r"one submit: ([\d.]+) ms", out)[1]))
    for n, t in got.items():
        d = [100 * (x / y - 1) for x, y in zip(t, got["installed"])]
        err = statistics.stdev(d) / len(d) ** .5 if len(d) > 1 else 0
        print(f"{a.res} {n:<14} {statistics.mean(t):.3f} ms  {statistics.mean(d):+.1f} % (+-{err:.1f})  " + " ".join(f"{x:.2f}" for x in t))


if __name__ == "__main__":
    main()
