#!/usr/bin/env bash
# The Full network's weights (CC_SILVER_AARDWOLD_OPTIMIZED.bin and its _INT4.bin), from CC_SILVER_AARDWOLD.bin, which setup.sh takes
# out of your DLL. As the engine's own installer makes them; kept only when their checksums are right.
#   tools/full_weights.sh DIR [OUT]    DIR holds CC_SILVER_AARDWOLD.bin; OUT, default DIR, gets the two files
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")/.." && pwd); up=$here/upstream; N=CC_SILVER_AARDWOLD_OPTIMIZED
from=$(realpath -- "$1"); out=$(realpath -- "${2:-$1}"); D=$up/linux/data/$N; S=$up/build/linux/rdna3/network-ultra
[[ -f $from/CC_SILVER_AARDWOLD.bin && -d $S ]] || { echo "missing: $from/CC_SILVER_AARDWOLD.bin or $S (tools/setup.sh makes both)" >&2; exit 1; }
tmp=$(mktemp -d "$out/.full.XXXXXX"); trap 'rm -rf -- "$tmp"' EXIT
right() { [[ $(sha256sum -- "$1" | cut -d' ' -f1) == $(cut -d' ' -f1 "$2") ]] || { echo "$(basename "$1") came out wrong (checksum)" >&2; exit 1; }; }
python3 "$up/linux/build/delta_weights.py" apply "$from/CC_SILVER_AARDWOLD.bin" "$D/$N.delta" "$tmp/$N.bin" >/dev/null
right "$tmp/$N.bin" "$D/$N.bin.sha256"
bash "$here/tools/int4_tool.sh" "$tmp/int4"
e=$tmp/$N-ultra; mkdir -p "$e/shaders"; cp "$S"/g_* "$S"/*.txt "$e/shaders/"; cp -r "$S/temporal" "$e/shaders/"
cp -r "$D-balanced/rdna4/." "$e/"; cp -r "$D-ultra/rdna4/." "$e/"
"$tmp/int4/dlssnr-int4-weights" --network "$N" "$tmp/$N.bin" "$e" "$tmp/${N}_INT4.bin" >/dev/null
right "$tmp/${N}_INT4.bin" "$D-balanced/rdna4/${N}_INT4.bin.sha256"
mv -- "$tmp/$N.bin" "$out/"; mv -- "$tmp/${N}_INT4.bin" "$out/"   # the int4 file last: setup.sh and the app ask for it
