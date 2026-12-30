#!/usr/bin/env bash
# In the container: the network's shaders, compiled anew, as the tree the layer loads:  shaders.sh OUT
set -euo pipefail
cd /src; export PATH=/src/upstream/toolchain/glslang/bin:$PATH
one() { (cd upstream && python3 linux/build/build_network.py rdna3 "$@" > "/work/shaders-${*: -1}.log" 2>&1) || { tail -5 "/work/shaders-${*: -1}.log"; return 1; }; }
export -f one
# the first makes what they share; then the rest beside each other
(cd upstream && python3 linux/build/build_network.py rdna3 > /work/shaders-base.log 2>&1)
printf '%s\n' "--experimental" "--network CC_SMALL_FP8_OPTIMIZED" "--network CC_SMALL_FP8_OPTIMIZED-performance" "--network CC_SMALL_FP8_OPTIMIZED-ultra" "--network CC_SILVER_AARDWOLD_OPTIMIZED" "--network CC_SILVER_AARDWOLD_OPTIMIZED-ultra" |
  xargs -P 3 -I{} bash -c 'one {}'
HOME=/work/home bash tools/assemble_root.sh "$1"
