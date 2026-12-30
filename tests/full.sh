#!/bin/bash
# full.sh <build>: a game set to NVIDIA's larger network (network = "full", which only the desktop app writes), in real windows under the validation
# layer: it starts with it, the overlay's saves keep the line, and where its files are missing or damaged Efficient runs and the log says so.
# EVERLIT_TEST_DATA: the folder with root and weights, else the installed one. Exit 77 (skipped): no desktop, or the Full network is not there.
B=$1; DATA=${EVERLIT_TEST_DATA:-$HOME/.local/share/everlit}; W=weights/310.9.16; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; bad=0
for f in $W/CC_SILVER_AARDWOLD_OPTIMIZED.bin $W/CC_SILVER_AARDWOLD_OPTIMIZED_INT4.bin root/dlssnr-amd/CC_SILVER_AARDWOLD_OPTIMIZED-ultra; do [ -e "$DATA/$f" ] || { echo "no Full network in $DATA"; exit 77; }; done
python3 -c "
import numpy as np
for w, h in ((1280, 800), (2560, 1600)):
    y, x = np.mgrid[0:h, 0:w]; np.stack([x * 255 // (w - 1), y * 255 // (h - 1), (x ^ y) & 255, x * 0 + 255], -1).astype(np.uint8).tofile(f'$T/{w}')"
run() {   # name, data folder, width, height, settings, keys, frames
  local D=$T/$1; mkdir -p "$D/man" "$D/everlit/games"; cp "$B/layer/everlit_layer.json" "$D/man/"; printf "enabled = true\nnr = true\n$5" > "$D/everlit/games/layer_test.toml"
  env EVERLIT=1 EVERLIT_TEST_PAD=1 EVERLIT_LOG=1 EVERLIT_DATA="$2" XDG_CONFIG_HOME="$D" VK_IMPLICIT_LAYER_PATH="$D/man" VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_VALIDATE_SYNC=true VK_VALIDATION_VALIDATE_SYNC=true \
    EVERLIT_TEST_KEYS="$6" "$B/layer_test" "$T/$3" "$3" "$4" --warm 20 --frames "$7" > "$D/log" 2>&1
  local r=$?; [ $r = 77 ] && { touch "$T/skip"; return; }
  if [ $r != 0 ] || grep -qE 'VUID|SYNC-HAZARD|Validation (Error|Warning)' "$D/log"; then echo "$1: exit $r"; grep -E 'VUID|SYNC-HAZARD' "$D/log" | head -5; tail -3 "$D/log"; touch "$T/bad"; else echo "$1: ran"; fi
}
says() { grep -qF -- "$2" "$T/$1/log" || { echo "$1: the log lacks \"$2\""; grep '^\[everlit\]' "$T/$1/log" | head; bad=1; }; }
never() { ! grep -qF -- "$2" "$T/$1/log" || { echo "$1: the log has \"$2\""; bad=1; }; }
has() { grep -qx -- "$2" "$T/$1/everlit/games/layer_test.toml" || { echo "$1: the file lacks $2"; cat "$T/$1/everlit/games/layer_test.toml"; bad=1; }; }
# after an install the driver compiles the shaders first, which takes longer than the windows below wait
for m in full ultra; do
  "$B/headless_test" "$T/1280" 1280 800 --model $m --preset balanced --format rgba8 --frames 1 --root "$DATA/root" --weights "$DATA/$W" > "$T/first" 2>&1 || { echo "$m did not run without a window"; tail -5 "$T/first"; exit 1; }
done
OPEN='Pad open@60,Pad down@70,Pad right@76,Pad right@82,Pad A@88,Pad B@110'   # the menu, 1/3 for 1/2, and closed again: saved
mkdir -p "$T/less/$W"; ln -s "$DATA/root" "$T/less/root"; for f in "$DATA/$W"/CC_SMALL*.bin; do ln -s "$f" "$T/less/$W/"; done
mkdir -p "$T/torn/$W"; cp -rH --reflink=auto "$DATA/root" "$T/torn/root"; rm -f "$T/torn/root/dlssnr-amd/"*.bin; for f in "$DATA/$W"/*.bin; do ln -s "$f" "$T/torn/$W/"; done
rm "$T/torn/$W/CC_SILVER_AARDWOLD_OPTIMIZED.bin"; head -c 100000 "$DATA/$W/CC_SILVER_AARDWOLD_OPTIMIZED.bin" > "$T/torn/$W/CC_SILVER_AARDWOLD_OPTIMIZED.bin"
run chosen "$DATA" 1280 800 'network = "full"\nquality = "balanced"\n' "$OPEN" 260 &
run ultra "$DATA" 2560 1600 'network = "full"\nquality = "ultra_performance"\n' '' 60 &   # not offered at this size: runs as Performance, and the file keeps what it says
run efficient "$DATA" 1280 800 'quality = "balanced"\n' "$OPEN" 260 &
run missing "$T/less" 1280 800 'network = "full"\nquality = "balanced"\n' "$OPEN" 260 &
run damaged "$T/torn" 1280 800 'network = "full"\nquality = "balanced"\n' '' 60 &
wait; [ -e "$T/skip" ] && exit 77; [ -e "$T/bad" ] && bad=1
says chosen 'the Full network'; says chosen 'Full, balanced'; has chosen 'network = "full"'; has chosen 'spread = 3'
says ultra 'works at 992x624'; has ultra 'quality = "ultra_performance"'
never efficient Full; has efficient 'spread = 3'; ! grep -q network "$T/efficient/everlit/games/layer_test.toml" || { echo 'the menu wrote a network'; bad=1; }
says missing 'the Full network is not installed: Efficient runs'; says missing 'balanced, foveated, ready'; never missing 'Full, '; has missing 'network = "full"'; has missing 'spread = 3'
says damaged '; Efficient runs'; says damaged 'balanced, foveated, ready'; has damaged 'network = "full"'
exit $bad
