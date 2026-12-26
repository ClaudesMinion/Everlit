#!/usr/bin/env bash
# Everything from a fresh clone to an installed layer, for this user only (no root):
#   tools/setup.sh /path/to/nvngx_dlssnr.dll
# The DLL is NVIDIA's (version 310.9.16) and comes from your own copy of a game that ships it. It is only read, once, for the
# network's weights; it is never run and not needed afterwards. Steps already done are skipped, so it can be run again.
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")/.." && pwd)
data=$HOME/.local/share/everlit; W=$data/weights/310.9.16; up=$here/upstream
bash "$here/tools/move_old.sh"
dll=${1:-}
if [[ ! -f $W/CC_SMALL_FP8_OPTIMIZED_INT4_SINK.bin ]]; then
  [[ -f $dll ]] || { echo "usage: tools/setup.sh /path/to/nvngx_dlssnr.dll (version 310.9.16)" >&2; exit 2; }
  dll=$(realpath -- "$dll")
fi
for t in git curl python3 cmake ninja g++ glslangValidator wayland-scanner pkg-config; do
  command -v "$t" >/dev/null || { echo "missing: $t (see README.md, What you need)" >&2; exit 1; }
done
python3 -c 'import numpy' 2>/dev/null || { echo "missing: python numpy" >&2; exit 1; }

echo "== 1/5 sources"
tag=v0.1.1-z1e.5; commit=6eea0c919a8c7e1fdc71abe1f475aaf90530d45a
[[ -d $up/.git ]] || git clone -q --depth 1 --branch "$tag" https://github.com/saaaaaaaaaaaaaaaaaas/DLSSNR-RDNA3.git "$up"
[[ $(git -C "$up" rev-parse HEAD) == "$commit" ]] || { echo "upstream/ is not $tag ($commit)" >&2; exit 1; }
[[ -f $here/third_party/imgui/imgui.cpp ]] || git clone -q --depth 1 --branch v1.93.1 https://github.com/ocornut/imgui.git "$here/third_party/imgui"
[[ -d $up/toolchain/glslang && -d $up/toolchain/Vulkan-Headers ]] || (cd "$up" && bash fetch_deps.sh)

echo "== 2/5 shaders"
# compiled again when the kernels in this repository are not the installed ones
root=$data/root/dlssnr-amd
[[ -f $root/shaders/shader-constants.txt && -f $root/kernels.id && $(<"$root/kernels.id") == "$(bash "$here/tools/kernels_id.sh")" ]] || bash "$here/tools/assemble_root.sh"

echo "== 3/5 weights, from your DLL"
if [[ ! -f $W/CC_SMALL_FP8_OPTIMIZED_INT4_SINK.bin ]]; then
  tmp=$(mktemp -d); trap 'rm -rf -- "$tmp"' EXIT
  mkdir -p "$W" "$tmp/x" "$tmp/int4/gen"
  bash "$up/linux/package/model-tools/extract_model.sh" "$dll" "$tmp/x"
  # upstream's tool that makes the int4 weights, and the tables it reads
  cd "$up"; B=$tmp/int4
  python3 linux/build/generate_device_chain.py toolchain/Vulkan-Headers "$B/gen/nr_device_chain_sizes.hpp" >/dev/null
  source linux/build/arch/rdna3.sh
  inc=(-Itoolchain/Vulkan-Headers/include -Ilinux/src -Ilinux/src/core -Ilinux/src/layer "-I$B/gen")
  g++ -std=c++17 -O2 -w -DNR_INT4=1 "${inc[@]}" "${NR_PRODUCT_DEFINES[@]}" linux/src/tools/nr_int4_weights.cpp linux/src/core/nr_native_plan.cpp \
      -lvulkan -lpthread -o "$B/dlssnr-int4-weights"
  e=$B/CC_SMALL_FP8_OPTIMIZED-ultra; s=build/linux/rdna3/network-CC_SMALL_FP8_OPTIMIZED-ultra
  mkdir -p "$e/shaders"; cp "$s"/g_* "$s"/*.txt "$e/shaders/"; cp -r "$s/temporal" "$e/shaders/temporal"
  cp -r linux/data/CC_SMALL_FP8_OPTIMIZED-ultra/rdna4/. "$e/"; mv "$e"/*.sha256 "$B/"
  python3 linux/package/model-tools/import_small_model.py "$tmp/x/CC_SMALL_FP8.bin" --reference-small "$tmp/x/CC_SMALL_FP8.bin" \
      --int4 --int4-package "$tmp" --output "$tmp/out" >/dev/null
  cp "$tmp/x/CC_SILVER_AARDWOLD.bin" "$W/"
  find "$tmp/out" -name 'CC_SMALL_FP8*.bin' -exec cp -n {} "$W/" \;
  [[ -f $W/CC_SMALL_FP8_OPTIMIZED_INT4_SINK.bin ]] || { echo "the weights were not made" >&2; exit 1; }
  cd "$here"
fi

echo "== 4/5 build"
cmake -S "$here" -B "$here/build" -G Ninja -DAMDNR_ROOT="$data/root" >/dev/null
ninja -C "$here/build" amdnr_layer | tail -1

echo "== 5/5 install"
bash "$here/tools/install_layer.sh"
