#!/usr/bin/env python3
"""Where the shipped network's time goes, kernel by kernel: time per dispatch and what each compiled kernel is made of.

    python3 tools/kernel_map.py [--res 1344x832,832x528] [--rounds 3] [--shaders DIR] [--asm-only] [--json FILE]

Runs upstream's nr_graph --per-layer on the Ultra network as Everlit ships it (tuned kernels, int4 ViT), sizes interleaved,
median of the rounds. The kernels' machine code is RADV's own listing (RADV_DEBUG), read in the order the kernels are made.
GPU otherwise idle, mains, performance profile. The timed run puts a barrier and a timestamp after every dispatch, so its sum
is above the network's time in a game.
"""
import argparse, collections, json, os, re, statistics, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
UP, PROF = ROOT / "upstream", ROOT / "build/prof"
DATA = Path.home() / ".local/share/everlit/root/dlssnr-amd"
ULTRA = DATA / "CC_SMALL_FP8_OPTIMIZED-ultra"
EXE = PROF / "nr_graph_ultra"
FULL = False


def options(ap):
    ap.add_argument("--full", action="store_true", help="the Full network instead of Efficient")
    ap.add_argument("--root", type=Path, help="another shader tree than the installed one")


def choose(a):
    global DATA, ULTRA, FULL
    FULL = a.full
    if a.root:
        DATA = a.root / "dlssnr-amd"
    ULTRA = DATA / ("CC_SILVER_AARDWOLD_OPTIMIZED-ultra" if FULL else "CC_SMALL_FP8_OPTIMIZED-ultra")


def build():
    src = [ROOT / "build/gen/core/nr_graph.cpp", UP / "linux/src/core/nr_native_plan.cpp"]
    if EXE.exists() and EXE.stat().st_mtime > src[0].stat().st_mtime:
        return
    PROF.mkdir(parents=True, exist_ok=True)
    ninja = (ROOT / "build/build.ninja").read_text()   # the settings the library is built with
    block = ninja[ninja.index("nr_upstream_core_int4.dir/gen/core/nr_runtime.cpp.o:"):]
    flags = [re.search(rf"^  {k} = (.*)$", block, re.M)[1].split() for k in ("FLAGS", "INCLUDES")]
    subprocess.run(["g++", "-O2", *flags[0], *flags[1], "-w", *map(str, src), "-o", str(EXE), "-lvulkan", "-lpthread"], check=True)


def inputs(w, h):
    plan, blob = PROF / f"plan_{w}x{h}{'_full' if FULL else ''}.txt", PROF / f"in_{w}x{h}.f32"
    if not plan.exists():
        plan.write_text(subprocess.run([str(PROF / "mkplan"), str(w), str(h), "big" if FULL else "small"], capture_output=True, text=True, check=True).stdout)
    if not blob.exists():
        import numpy as np
        from PIL import Image
        im = Image.open(UP / "docs/ngx-verification/310.8.0/single-frame-inputs/1920x1080.png").convert("RGBA").resize((w, h), Image.LANCZOS)
        (np.asarray(im, np.float32).reshape(-1, 4) / 255).tofile(blob)
    return plan, blob


def run(w, h, shaders, *more, env=None):
    plan, blob = inputs(w, h)
    name = "CC_SILVER_AARDWOLD_OPTIMIZED" if FULL else "CC_SMALL_FP8_OPTIMIZED"
    e = {**os.environ, "EVERLIT_DISABLE": "1", "NR_I4_DIR": str(ULTRA / "vit"), "NR_I4_WEIGHTS": str(DATA / f"{name}_INT4.bin")}
    if FULL:
        e |= {"NR_SWI4_DIR": str(ULTRA / "swin"), "NR_SWI4_ROT": "8"}
        more = ("--model-pack-variant", "performance", *more)
    else:
        e |= {"NR_I4_DIR_SINK": str(ULTRA / "vit-sink"), "NR_I4_WEIGHTS_SINK": str(DATA / f"{name}_INT4_SINK.bin")}
    e |= env or {}
    r = subprocess.run([str(EXE), "--plan", str(plan), "--model-pack", str(DATA / f"{name}.bin"), "--spv-dir", str(shaders), "--host-boundary",
                        "--reuse", "--source-width", str(w), "--source-height", str(h), "--in-image", str(blob), *more], capture_output=True, text=True, env=e, timeout=300)
    if r.returncode:
        sys.exit(f"nr_graph {w}x{h}: exit {r.returncode}\n{r.stdout[-1500:]}\n{r.stderr[-1500:]}")
    return r


def times(w, h, shaders):
    """kernel -> [ms, dispatches], the sum, and the GPU's clock"""
    out = run(w, h, shaders, "--warmup", "20", "--repeats", "40", "--per-layer").stdout
    k = collections.defaultdict(lambda: [0.0, 0])
    for m in re.finditer(r"^\S+/(\S+)\s+\d+\s+(\d+)\s+[\d.]+\s+([\d.]+)\s+[\d.]+%", out, re.M):
        k[m[1]][0] += float(m[3]); k[m[1]][1] += int(m[2])
    mhz = re.search(r"one submit: [\d.]+ ms\s+@ (\S+) MHz", out)
    return dict(k), float(re.search(r"sum of the dispatches\s+\d+\s+([\d.]+)", out)[1]), mhz and mhz[1]


KINDS = [   # the first that matches; what a line of the listing is for
    ("matrix", r"v_wmma|v_dot|v_mfma"),
    ("shuffle", r"v_mov_b16|v_mov_b32|v_pack_b32|v_permlane|v_perm_b32|v_alignb|v_swap|v_lshl_or|v_and_or|v_bfi|v_readlane|v_writelane|v_readfirstlane"),
    ("convert", r"v_cvt|v_fma_mix|v_pk_.*cvt|v_ldexp|v_frexp"),
    ("clamp", r"v_(pk_)?(max|min|maxmin|minmax|med3|cndmask)"),
    ("spill", r"scratch_"),
    ("memory", r"buffer_|global_|ds_|image_|flat_"),
    ("other vector", r"v_"),
    ("scalar", r"s_"),
]


def listing(w, h, shaders):
    """kernel -> counts, from the driver's listing. Static: a loop's body counts once."""
    r = run(w, h, shaders, "--warmup", "0", "--repeats", "1", "--per-layer", "--dispatch-grid", env={"RADV_DEBUG": "nocache,asm,shaderstats"})
    (PROF / "listing.txt").write_text(r.stderr + "\n=====STDOUT=====\n" + r.stdout)
    return r


def count(text):
    c = collections.Counter()
    for op in re.findall(r"^\s*((?:v|s|scratch|buffer|global|ds|image|flat)_[a-z0-9_]+)", text, re.M):
        for name, pat in KINDS:
            if re.match(pat, op):
                c[name] += 1
                break
    return c


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--res", default="1344x832,832x528")
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--shaders", type=Path)
    options(ap)
    ap.add_argument("--asm-only", action="store_true")
    ap.add_argument("--json", type=Path)
    a = ap.parse_args()
    choose(a); a.shaders = a.shaders or ULTRA / "shaders"
    build()
    sizes = [tuple(map(int, r.split("x"))) for r in a.res.split(",")]
    if a.asm_only:
        r = listing(*sizes[0], a.shaders)
        print(f"{PROF / 'listing.txt'}: {len(r.stderr)} bytes")
        return
    got = {s: [] for s in sizes}
    for _ in range(a.rounds):
        for s in sizes:
            got[s].append(times(*s, a.shaders))
    out = {}
    for s in sizes:
        total = statistics.median(t for _, t, _ in got[s])
        k = {n: [statistics.median(g[0].get(n, [0, 0])[0] for g in got[s]), got[s][0][0][n][1]] for n in got[s][0][0]}
        out["%dx%d" % s] = {"total": total, "kernels": k}
        print(f"\n{s[0]}x{s[1]}: {total:.3f} ms, rounds " + ", ".join(f"{t:.3f}" for _, t, _ in got[s]) + f", GPU {got[s][0][2]} MHz")
        for n, (ms, d) in sorted(k.items(), key=lambda x: -x[1][0]):
            print(f"  {n:<22} {d:>3} x {1000 * ms / d:7.1f} us  {ms:6.3f} ms  {100 * ms / total:5.1f} %")
    if a.json:
        a.json.write_text(json.dumps(out, indent=1))


if __name__ == "__main__":
    main()
