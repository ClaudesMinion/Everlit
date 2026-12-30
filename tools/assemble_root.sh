#!/usr/bin/env bash
# The shader tree libamdnr_vk.so loads (AmdnrConfig.shaders_dir), from upstream's builds:
#   <out>/dlssnr-amd/shaders/                          generic rdna3 network (+ temporal/, runtime/)
#   <out>/dlssnr-amd/shaders/wilsjo2/                  the composition stage (edge-aware enlargement)
#   <out>/dlssnr-amd/experimental/shaders/             CC_SMALL_FP8_EXPERIMENTAL
#   <out>/dlssnr-amd/CC_SMALL_FP8_OPTIMIZED[-performance|-ultra]/...
#   <out>/dlssnr-amd/CC_SILVER_AARDWOLD_OPTIMIZED[-ultra]/...                 the Full network
# Generic shaders only (the turbo profile loses fidelity on gfx1151, docs/GATES.md). Missing shader builds are made.
# Weights are not copied: the library links them in from AmdnrConfig.weights_dir on first use.
#   tools/assemble_root.sh [out]      default ~/.local/share/everlit/root
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")/.." && pwd)
bash "$here/tools/move_old.sh"
up=$here/upstream
out=$(realpath -m -- "${1:-$HOME/.local/share/everlit/root}")
S=$up/build/linux/rdna3
export PATH=$up/toolchain/glslang/bin:$PATH

build() {   # build_network.py arguments...
    (cd "$up" && python3 linux/build/build_network.py rdna3 "$@" | tail -1)
}
[ -d "$S/network" ] || build
[ -d "$S/network-experimental" ] || build --experimental
for n in CC_SMALL_FP8_OPTIMIZED CC_SMALL_FP8_OPTIMIZED-performance CC_SMALL_FP8_OPTIMIZED-ultra; do
    [ -d "$S/network-$n" ] || build --network "$n"
done
[ -d "$S/network-optimized" ] || build --network CC_SILVER_AARDWOLD_OPTIMIZED
[ -d "$S/network-ultra" ] || build --network CC_SILVER_AARDWOLD_OPTIMIZED-ultra
w2=$here/build/wilsjo2-shaders
[ -f "$w2/wilsjo2_resolve.spv" ] || (cd "$up" && bash linux/build/build_wilsjo2.sh "$w2" | tail -1)
ultra_data=$up/linux/data/CC_SMALL_FP8_OPTIMIZED-ultra/rdna4   # the only data set upstream ships for Ultra
[ -f "$ultra_data/settings.txt" ] || { echo "missing $ultra_data (Ultra's int4 tables)" >&2; exit 1; }

mkdir -p "$(dirname "$out")"
tmp=$(mktemp -d "$(dirname "$out")/.root.XXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
d=$tmp/dlssnr-amd
mkdir -p "$d/experimental" "$d/CC_SMALL_FP8_OPTIMIZED" "$d/CC_SMALL_FP8_OPTIMIZED-performance" \
         "$d/CC_SMALL_FP8_OPTIMIZED-ultra/shaders"
cp -r "$S/network" "$d/shaders"
cp -r "$w2" "$d/shaders/wilsjo2"
cp -r "$S/network-experimental" "$d/experimental/shaders"
cp -r "$S/network-CC_SMALL_FP8_OPTIMIZED" "$d/CC_SMALL_FP8_OPTIMIZED/shaders"
cp -r "$S/network-CC_SMALL_FP8_OPTIMIZED-performance" "$d/CC_SMALL_FP8_OPTIMIZED-performance/shaders"
U=$tmp/ultra-tuned   # upstream's Ultra shaders with the 8060S ones in place
python3 "$here/tools/tune_shaders.py" "$S/network-CC_SMALL_FP8_OPTIMIZED-ultra" "$U"
cp "$U"/g_* "$U"/*.txt "$d/CC_SMALL_FP8_OPTIMIZED-ultra/shaders/"
cp -r "$U/temporal" "$d/CC_SMALL_FP8_OPTIMIZED-ultra/shaders/"
rm -rf -- "$U"
cp -r "$ultra_data/." "$d/CC_SMALL_FP8_OPTIMIZED-ultra/"
# the Full network: its Quality level, which the engine looks for first, and Ultra. Ultra's tables lie over Balanced's
F=$d/CC_SILVER_AARDWOLD_OPTIMIZED; D=$up/linux/data/CC_SILVER_AARDWOLD_OPTIMIZED
[ -f "$D-ultra/rdna4/settings.txt" ] || { echo "missing $D-ultra (the Full network's int4 tables)" >&2; exit 1; }
mkdir -p "$F" "$F-ultra"
cp -r "$S/network-optimized" "$F/shaders"
python3 "$here/tools/tune_shaders.py" --full "$S/network-ultra" "$F-ultra/shaders"
cp -r "$D-balanced/rdna4/." "$F-ultra/"; cp -r "$D-ultra/rdna4/." "$F-ultra/"
rm -f "$F-ultra/"*.sha256
bash "$here/tools/kernels_id.sh" > "$d/kernels.id"   # which kernels these are: setup.sh compiles again when it no longer fits
rm -f "$d/CC_SMALL_FP8_OPTIMIZED-ultra/"*.sha256

# keep the pipeline caches and links of an earlier tree (they make starts faster)
if [ -d "$out/dlssnr-amd" ]; then
    (cd "$out/dlssnr-amd" && find . \( -name pipeline.cache -o -name pipeline-binaries -o -type l \) -print0) |
        while IFS= read -r -d '' f; do mkdir -p "$d/$(dirname "$f")"; cp -a "$out/dlssnr-amd/$f" "$d/$f"; done
    rm -rf -- "$out.old"; mv -- "$out" "$out.old"
fi
mv -- "$tmp" "$out"
trap - EXIT
rm -rf -- "$out.old"
echo "$out: $(find "$out" -name '*.spv' | wc -l) shaders"
