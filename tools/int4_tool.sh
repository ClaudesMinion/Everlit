#!/usr/bin/env bash
# Upstream's tool that makes the int4 weights, compiled into a folder:  tools/int4_tool.sh DIR   -> DIR/dlssnr-int4-weights
set -euo pipefail
cd -- "$(dirname -- "$0")/../upstream"; B=$1; mkdir -p "$B/gen"
python3 linux/build/generate_device_chain.py toolchain/Vulkan-Headers "$B/gen/nr_device_chain_sizes.hpp" >/dev/null
source linux/build/arch/rdna3.sh
g++ ${CXXFLAGS:-} -std=c++17 -O2 -w -DNR_INT4=1 -Itoolchain/Vulkan-Headers/include -Ilinux/src -Ilinux/src/core -Ilinux/src/layer "-I$B/gen" "${NR_PRODUCT_DEFINES[@]}" \
    linux/src/tools/nr_int4_weights.cpp linux/src/core/nr_native_plan.cpp -lvulkan -lpthread ${LDFLAGS:-} -o "$B/dlssnr-int4-weights"
