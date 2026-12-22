#!/usr/bin/env python3
"""Make a shader folder that is the built rdna3 network with some pipelines recompiled.

    python3 tools/variant.py OUT_DIR PIPELINE[,PIPELINE...] NAME=value [NAME ...] [-NAME]

Copies upstream/build/linux/rdna3/network to OUT_DIR and recompiles the named pipelines from
upstream's pipelines.json with the extra defines (a define replaces the table's define of the same
name; -NAME drops it), using upstream's pinned glslang. For tools/sweep.py `label:@OUT_DIR`.
"""
import json, shutil, subprocess, sys
from pathlib import Path

UP = Path(__file__).resolve().parents[1] / "upstream"


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    out, names, extra = Path(sys.argv[1]), sys.argv[2].split(","), sys.argv[3:]
    table = json.loads((UP / "linux/shaders/rdna3/pipelines.json").read_text())["pipelines"]
    shutil.rmtree(out, ignore_errors=True)
    shutil.copytree(UP / "build/linux/rdna3/network", out)
    add = [d for d in extra if not d.startswith("-")]
    drop = {d[1:] for d in extra if d.startswith("-")}
    override = {d.split("=")[0] for d in add} | drop
    for name in names:
        e = table[name]
        defines = [d for d in e["defines"] if d.split("=")[0] not in override] + add
        r = subprocess.run([str(UP / "toolchain/glslang/bin/glslang"), "-V", "--target-env", "vulkan1.3",
                            "-I" + str(UP / "linux/shaders/rdna3/include")] + ["-D" + d for d in defines] +
                           [str(UP / "linux/shaders/rdna3" / e["source"]), "-o", str(out / f"g_{name}.spv")],
                           capture_output=True, text=True)
        if r.returncode:
            sys.exit(f"{name}: glslang failed\n{r.stdout}{r.stderr}")
    print(f"{out}: {', '.join(names)} with {' '.join(extra)}")


if __name__ == "__main__":
    main()
