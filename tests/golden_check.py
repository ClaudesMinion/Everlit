#!/usr/bin/env python3
"""T4 golden frame for libamdnr_vk.so (ctest golden_*).

    golden_check.py <build dir> <in.rgba8> <W> <H> <root>

1. 100 %: the library's output equals nr_bench_int4's (the same network on the same RGBA16F frame) byte for byte.
2. Determinism: Balanced twice gives the same bytes.
3. Quality: each preset's share of SMALL native's change (docs/GATES.md "16:10 presets") at least its gate.
"""
import os, subprocess, sys
from pathlib import Path
import numpy as np

build, inp, W, H, root = Path(sys.argv[1]), sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), sys.argv[5]
tmp = build / "golden"
tmp.mkdir(exist_ok=True)
GATES = {"native": 97, "high": 92, "balanced": 90, "fast": 85, "faster": 80, "fastest": 67}


def bench(exe, network, layers, out):
    env = {"PATH": "/usr/bin", "BENCH_OUT": str(out), "HOME": os.environ.get("HOME", "")}
    subprocess.run([str(build / exe), root, inp, str(W), str(H), "3", network, layers], env=env, check=True,
                   capture_output=True)
    return np.fromfile(out, np.uint8).reshape(H, W, 4)


def lib(preset, out):
    subprocess.run([str(build / "headless_test"), inp, str(W), str(H), "--preset", preset, "--root", root,
                    "--dump-raw", str(out)], check=True, capture_output=True)
    return np.fromfile(out, np.uint8).reshape(H, W, 4)


ok = True
a, b = bench("nr_bench_int4", "2", "3", tmp / "bench_native.rgba8"), lib("native", tmp / "lib_native.rgba8")
same = (a == b).all()
print(f"native: library vs bench {'identical' if same else 'DIFFERENT'}")
ok &= bool(same)
x, y = lib("balanced", tmp / "lib_balanced_1.rgba8"), lib("balanced", tmp / "lib_balanced_2.rgba8")
same = (x == y).all()
print(f"balanced twice: {'identical' if same else 'DIFFERENT'}")
ok &= bool(same)
ref = bench("nr_bench", "1", "-1", tmp / "bench_small.rgba8")[..., :3].astype(float)
src = np.fromfile(inp, np.uint8).reshape(H, W, 4)[..., :3].astype(float)
base = ((src - ref) ** 2).sum()
for preset, gate in GATES.items():
    o = (b if preset == "native" else x if preset == "balanced" else lib(preset, tmp / f"lib_{preset}.rgba8"))[..., :3].astype(float)
    e = 100 * (1 - ((o - ref) ** 2).sum() / base)
    print(f"{preset:<9} {e:6.2f} % of SMALL native (gate {gate})")
    ok &= e >= gate
print("PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
