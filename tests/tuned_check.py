#!/usr/bin/env python3
"""The 8060S shaders (tools/tune_shaders.py) against upstream's, through libamdnr_vk.so: same bytes at every preset.

    tuned_check.py <build dir> <shipped root> <tuned root> <in.rgba8> <W> <H> [...more in W H]
"""
import hashlib, re, statistics, subprocess, sys, tempfile
from pathlib import Path

exe = Path(sys.argv[1]) / "headless_test"
roots, frames = sys.argv[2:4], sys.argv[4:]
ok = True
with tempfile.TemporaryDirectory() as t:
    for i in range(0, len(frames), 3):
        inp, w, h = frames[i:i + 3]
        for preset in ("native", "high", "balanced", "fast", "faster", "fastest"):
            got = []
            for root in roots:
                out = Path(t) / "out.rgba8"
                out.unlink(missing_ok=True)
                r = subprocess.run([str(exe), inp, w, h, "--preset", preset, "--root", root, "--frames", "150",
                                    "--dump-raw", str(out)], capture_output=True, text=True)
                if r.returncode or not out.exists():
                    sys.exit(f"{root} {preset}: exit {r.returncode}\n{r.stdout}{r.stderr}")
                ms = sorted(map(float, re.search(r"gpu ms: ([\d. ]+)", r.stdout)[1].split()))
                got.append((hashlib.sha256(out.read_bytes()).hexdigest(),
                            f"median {statistics.median(ms):.2f} ms, 95 % under {ms[int(len(ms) * .95)]:.2f} ms"))
            same = got[0][0] == got[1][0]
            ok &= same
            print(f"{w}x{h} {preset:<9} {'identical' if same else 'DIFFERENT'}")
            for name, g in zip(("shipped", "tuned"), got):
                print(f"    {name:<8}", g[1])
print("PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
