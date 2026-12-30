#!/usr/bin/env python3
"""The Ultra network's shaders tuned for the Radeon 8060S (gfx1151, 20 WGPs).

    python3 tools/tune_shaders.py [--full] SHIPPED_DIR OUT_DIR [KERNEL[,KERNEL]:NAME=value,-NAME...]

A trial (tools/kernel_try.py) gives kernels more settings after OUT_DIR, on top of theirs here.

--full: the Full network (upstream's network-ultra) with the settings of FULL. Else
OUT_DIR becomes SHIPPED_DIR (upstream's network-CC_SMALL_FP8_OPTIMIZED-ultra) with the kernels of TUNED recompiled from
upstream's sources plus patches/rdna3-8060s.patch. Every change keeps the output bit for bit (tests/tuned_check.py):
  NR_FIXP_LEAN     fixed attention: no K products, norm, scaling, rounding or store (nothing reads them)
  NR_STREAM_MLP=0, NR_QK_TOGETHER, NR_WAVE_UNIFORM, NR_PIPE, NR_ATTN_BPF, NR_ACT_PAT
                   order of the same operations, chosen by timing on this GPU
  NR_MLP_STREAM, NR_PV_STREAM, NR_EXPAND_GROUP
                   the MLP's second product follows each piece of its first, and P.V each query tile: same operations, same
                   order into every sum, far fewer registers
  NR_I4_PD         int4 operand steps read ahead
  NR_QUANT_FMA, NR_QUANT_MIXLO, NR_QUANT_UNIT, NR_FIXP_ROT
                   the e4m3 rounding and the fixed table's pair swap in fewer instructions
"""
import json, shutil, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
UP = ROOT / "upstream"
SRC = UP / "linux/shaders/rdna3"
Q = ["NR_QUANT_FMA=3", "NR_QUANT_MIXLO=1", "NR_QUANT_UNIT=1"]
W = ["NR_WAVE_UNIFORM=1"]
P = ["NR_MLP_STREAM=1", "NR_PV_STREAM=1", "NR_EXPAND_GROUP=2"]
C32 = Q + W + ["NR_ACT_PAT=0", "-NR_STREAM_MLP"]
TUNED = {
    **{k: C32 + ["NR_FIXP_LEAN=1", "NR_FIXP_ROT=1"] for k in
       ("fswinimagepreds32nh", "fswinimagepost32", "fswinfusedup32", "fswin32nhd")},
    **{k: C32 for k in ("fswin32nh", "fswindsp32nh")},
    # P: less alive at once in the persistent kernels, so no register is spilled to memory (104 to 112 were)
    **{k: Q + P + ["NR_QK_TOGETHER=0", "-NR_EXPAND_KLOOP"] for k in ("fswinpds64", "fswinpup64")},
    **{k: Q + P for k in ("fswinpds128", "fswinpup128", "fswinpds256", "fswinpup256")},
    **{k: Q + W for k in ("gemmproj4s", "gemmvact4c", "gemmprojc", "gemmvact4", "gemmprojt")},
    # upstream reads four int4 steps ahead here: 256 registers of operands beside 96 of sums, 393 spilled. Two fit
    "gemmvqkvnorms4": Q + W + ["NR_PIPE=1", "NR_I4_PD=2"],
    "gemmprojs": Q + W + ["NR_PIPE=2"],
    "attn": Q + ["NR_ATTN_BPF=1"],
    "vitattn": Q,
    "ffwd3": Q,
}
# The Full network (CC_SILVER_AARDWOLD_OPTIMIZED-ultra). What is not here gains nothing: attn4, ffwd3, vitattn, most int4 products
FULL = {
    **{k: TUNED[k] for k in ("fswinimagepreds32nh", "fswinimagepost32", "fswin32nhd", "fswin32nh", "fswinpds64", "fswinpup64",
                             "gemmvqkvnorms4", "gemmprojs")},
    **{k: C32 + ["NR_FIXP_LEAN=1", "NR_FIXP_ROT=1"] for k in ("fswinfusedup32nh", "fswindsp32nh")},
    **{k: Q + W for k in ("fswin32v", "fswin32nhe")},   # the real attention, blocks 2, 68 and 69
    "fswinpds128": Q + P + W, "fswinpup128": Q + P,
    **{k: Q + W + ["NR_MLP_STREAM=1", "NR_PV_STREAM=1"] for k in ("fswinpds256", "fswinpup256")},   # int4 inside: NR_EXPAND_GROUP stays 1
}
# The post block again with the Natural / Cinematic grade, which upstream has for RDNA 4 only
GRADED = {"fswinimagepost32": "fswinimagepost32_grade"}


def main():
    full = "--full" in sys.argv
    argv = [a for a in sys.argv if a != "--full"]
    if len(argv) < 3:
        sys.exit(__doc__)
    tuned = FULL if full else TUNED
    for spec in argv[3:]:
        names, _, change = spec.partition(":")
        for name in names.split(","):
            new = change.split(","); given = {c.lstrip("-").split("=")[0] for c in new}
            tuned[name] = [c for c in tuned.get(name, []) if c.lstrip("-").split("=")[0] not in given] + new
    shipped, out = Path(argv[1]), Path(argv[2])
    base = json.loads((SRC / "pipelines.json").read_text())["pipelines"]
    over = json.loads((SRC / f"pipelines-{'ultra' if full else 'CC_SMALL_FP8_OPTIMIZED-ultra'}.json").read_text())

    def table(name):
        if name in over["new"]:
            e = over["new"][name]
            source, defines = base[e["base"]]["source"], base[e["base"]]["defines"]   # without the network's own changes to it
        else:
            e = over["change"].get(name, {})
            source, defines = base[name]["source"], base[name]["defines"]
        return source, [d for d in defines if d not in e.get("remove", [])] + e.get("add", [])

    with tempfile.TemporaryDirectory() as t:
        src = Path(t) / "rdna3"
        shutil.copytree(SRC, src)
        subprocess.run(["patch", "-s", "-p1", "-d", str(src), "-i", str(ROOT / "patches/rdna3-8060s.patch")], check=True)
        subprocess.run(["patch", "-s", "-p1", "-d", str(src), "-i", str(ROOT / "patches/rdna3-style-grade.patch")], check=True)
        shutil.copy2(UP / "linux/shaders/rdna4/include/nr_style_grade.glsl", src / "include")
        shutil.rmtree(out, ignore_errors=True)
        shutil.copytree(shipped, out)

        def compile_one(name, more=(), to=None):
            source, defines = table(name)
            change = tuned.get(name, [])
            names = {c.lstrip("-").split("=")[0] for c in change}
            defines = [d for d in defines if d.split("=")[0] not in names] + [c for c in change if c[0] != "-"]
            r = subprocess.run([str(UP / "toolchain/glslang/bin/glslang"), "-V", "--target-env", "vulkan1.3",
                                f"-I{src / 'include'}", *("-D" + d for d in [*defines, *more]), str(src / source),
                                "-o", str(out / f"g_{to or name}.spv")], capture_output=True, text=True)
            return f"{name}: {r.stdout}{r.stderr}" if r.returncode else None

        failed = [e for e in ThreadPoolExecutor().map(compile_one, tuned) if e]
        failed += [e for name, to in GRADED.items() if (e := compile_one(name, ["NR_STYLE_GRADE=1"], to))]
        if failed:
            sys.exit("\n".join(failed))
    print(f"{out}: {len(tuned)} shaders tuned for the 8060S")


if __name__ == "__main__":
    main()
