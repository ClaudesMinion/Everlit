#!/usr/bin/env python3
"""Try changes to the shipped network's kernels: the same bytes, and faster?

    python3 tools/kernel_try.py [--res 1344x832] [--rounds 3] LABEL=KERNEL[,KERNEL]:NAME=value[,-NAME] ...

Each LABEL is a shader folder made by tools/tune_shaders.py with those settings on top (`+` joins more KERNEL:... parts).
A kernel's own time is compared, rounds interleaved with the kernels as they ship. "bytes" compares a hash of every value the
network makes, layer by layer, and the picture; only "same" may be kept. See tools/kernel_map.py for the conditions.
"""
import argparse, hashlib, re, statistics, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import kernel_map as km




def make(label, specs):
    out = km.PROF / "try" / label
    r = subprocess.run([sys.executable, str(km.ROOT / "tools/tune_shaders.py"), *(["--full"] if km.FULL else []), str(km.ULTRA / "shaders"), str(out), *specs], capture_output=True, text=True)
    return None if r.returncode else out, (r.stdout + r.stderr).strip()


def values(w, h, shaders):
    # never with --reuse: the dump then reads past the arena and the GPU faults
    pic = km.PROF / "try/out.f32"; pic.unlink(missing_ok=True)
    out = km.run(w, h, shaders, "--no-reuse", "--value-stats", "--out-image", str(pic)).stdout
    rows = re.findall(r"^(\d+)\s+-?\d+\s+(\S+ \S+)\s+(e4m3 twin|arena as f16).*\s([0-9a-f]{16})$", out, re.M)
    if len(rows) < 40 or not pic.exists():
        sys.exit(f"{shaders}: only {len(rows)} values, picture {pic.exists()}")
    return {(k, v): (who, x) for k, who, v, x in rows}, hashlib.sha256(pic.read_bytes()).hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--res", default="1344x832")
    ap.add_argument("--rounds", type=int, default=3)
    km.options(ap)
    ap.add_argument("tries", nargs="+")
    a = ap.parse_args()
    km.choose(a)   # the shaders as installed; every tuned kernel is made anew from the sources
    km.build(); w, h = map(int, a.res.split("x"))
    want = {"shipped": []} | {t.partition("=")[0]: t.partition("=")[2].split("+") for t in a.tries}
    with ThreadPoolExecutor(4) as ex:
        made = dict(zip(want, ex.map(lambda i: make(*i), want.items())))
    for n, (d, said) in made.items():
        if not d:
            print(f"{n}: does not compile\n{said[-600:]}")
    run = {n: d for n, (d, _) in made.items() if d}
    base = values(w, h, run["shipped"]); got = {n: [] for n in run}; same = {}
    for n, d in run.items():
        v = values(w, h, d); wrong = [who for k, (who, x) in base[0].items() if v[0].get(k, ("", ""))[1] != x]
        same[n] = "same" if not wrong and v[1] == base[1] else f"DIFFERENT from {wrong[0] if wrong else 'the picture'} on"
    for _ in range(a.rounds):
        for n, d in run.items():
            got[n].append(km.times(w, h, d))
    mid = lambda n, k: statistics.median(g[0][k][0] for g in got[n])
    print(f"{a.res}, {a.rounds} rounds, ms")
    for n in run:
        ks = sorted({k for s in want[n] for k in s.partition(":")[0].split(",")})
        total = statistics.median(g[1] for g in got[n])
        print(f"  {n:<14} {total:.3f} in all, bytes {same[n]}; " + ", ".join(f"{k} {mid('shipped', k):.3f} -> {mid(n, k):.3f} ({100 * (mid(n, k) / mid('shipped', k) - 1):+.1f} %, {min(g[0][k][0] for g in got[n]):.3f} to {max(g[0][k][0] for g in got[n]):.3f})" for k in ks))


if __name__ == "__main__":
    main()
