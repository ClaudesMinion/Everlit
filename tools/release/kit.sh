#!/usr/bin/env bash
# The kit weights.sh works with, from the engine's tree:  kit.sh UPSTREAM INT4_TOOL OUT   (OUT must not exist yet)
set -euo pipefail
up=$1; here=$(cd -- "$(dirname -- "$0")" && pwd); k=$3; mkdir -p "$k/linux/package" "$k/linux/build" "$k/linux/data"
cp -r "$up/linux/package/model-tools" "$k/linux/package/"; cp "$up/linux/build/delta_weights.py" "$k/linux/build/"
for d in experimental CC_SMALL_FP8_OPTIMIZED CC_SILVER_AARDWOLD_OPTIMIZED; do cp -r "$up/linux/data/$d" "$k/linux/data/"; done
cp "$up"/linux/data/CC_SMALL_FP8_OPTIMIZED-ultra/rdna4/*.sha256 "$k/"
cp "$2" "$here/weights.sha256" "$here/weights.sh" "$k/"; cp "$up/LICENSE" "$k/LICENSE-DLSSNR-RDNA3"
# both networks out of the file at once: half a minute instead of one
e=$k/linux/package/model-tools/extract_model.sh
python3 - "$e" <<'P'
import sys; p = sys.argv[1]; s = open(p).read()
a, b = '"$sha_3109")\n        one WEIGHTS_HT ', '"$out/CC_SMALL_FP8.bin";;'
i = s.index(a); j = s.index("\n", i + len(a)); assert s.count(a) == 1 and s.count(b) == 1
s = s[:j] + ' & first=$!' + s[j:]; s = s.replace(b, '"$out/CC_SMALL_FP8.bin"; wait $first;;'); open(p, "w").write(s)
P
