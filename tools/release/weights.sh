#!/usr/bin/env bash
# Every weights file Everlit uses, made on the user's machine from their own nvngx_dlssnr.dll (310.9.16), each kept only with its known checksum:
#   weights.sh DLL OUT KIT NETS     KIT: the engine's scripts and tables with the int4 tool; NETS: the installed dlssnr-amd folder
# Says "step N of 4" as it goes, for the app. The DLL is only read.
set -euo pipefail
dll=$(realpath -- "$1"); out=$2; kit=$(realpath -- "$3"); nets=$(realpath -- "$4"); mt=$kit/linux/package/model-tools
export PYTHONDONTWRITEBYTECODE=1 PYTHONNOUSERSITE=1
mkdir -p "$out"; out=$(realpath -- "$out"); tmp=$(mktemp -d "$out/.making.XXXXXX"); trap 'rm -rf -- "${tmp:?}"' EXIT; export TMPDIR=$tmp
trap 'exit 130' INT TERM
echo "step 1 of 4"
mkdir "$tmp/x" "$tmp/done"; bash "$mt/extract_model.sh" "$dll" "$tmp/x" >/dev/null
[[ -f $tmp/x/CC_SMALL_FP8.bin ]] || { echo "This is version 310.8.0 of the file. Everlit needs 310.9.16." >&2; exit 3; }
echo "step 2 of 4"
mkdir "$tmp/pkg"; ln -s "$kit/dlssnr-int4-weights" "$kit"/*_INT4*.sha256 "$tmp/pkg/"; ln -s "$nets/CC_SMALL_FP8_OPTIMIZED-ultra" "$tmp/pkg/"
small() {
  python3 "$mt/import_small_model.py" "$tmp/x/CC_SMALL_FP8.bin" --reference-small "$tmp/x/CC_SMALL_FP8.bin" --int4 --int4-package "$tmp/pkg" --output "$tmp/small" >/dev/null
  find "$tmp/small" -name 'CC_SMALL_FP8*.bin' -exec mv -n -t "$tmp/done" {} +
}
full() {
  local n=CC_SILVER_AARDWOLD_OPTIMIZED
  python3 "$kit/linux/build/delta_weights.py" apply "$tmp/x/CC_SILVER_AARDWOLD.bin" "$kit/linux/data/$n/$n.delta" "$tmp/done/$n.bin" >/dev/null
  "$kit/dlssnr-int4-weights" --network "$n" "$tmp/done/$n.bin" "$nets/$n-ultra" "$tmp/done/${n}_INT4.bin" >/dev/null
}
small & a=$!; full & b=$!; wait $a; echo "step 3 of 4"; wait $b
mv "$tmp/x/CC_SILVER_AARDWOLD.bin" "$tmp/done/"
echo "step 4 of 4"
(cd "$tmp/done" && sha256sum -c --quiet "$kit/weights.sha256") >&2 || { echo "The weights came out wrong (checksum)." >&2; exit 4; }
mv -f -- "$tmp/done/"*.bin "$out/"
echo "done"
