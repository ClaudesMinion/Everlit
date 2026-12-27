#!/bin/bash
# calibrate.sh <build> [folder to keep the frames in]: the HDR page's calibration screen, worked by keys over a still picture and read back
# below the layer: exact PQ codes, the game's picture on the frame Done is pressed, nothing else changed before. Exit 77 (skipped): no desktop, or its HDR is off.
B=$1; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; O=${2:-$T/out}; mkdir -p "$T/man" "$T/exp" "$T/everlit/games" "$O"; cp "$B/layer/everlit_layer.json" "$T/man/"
printf '{"file_format_version":"1.0.0","layer":{"name":"VK_LAYER_EVERLIT_shown","type":"GLOBAL","library_path":"%s/libshown_layer.so","api_version":"1.3.0","implementation_version":"1","description":"test"}}' "$B" > "$T/exp/shown.json"
printf 'enabled = true\nnr = false\nauto_hdr = true\nhdr_brightness_from_desktop = false\npeak_nits = 600\npaper_white = 203\n' > "$T/everlit/games/layer_test.toml"
python3 -c "import numpy as np; y, x = np.mgrid[0:800, 0:1280]; np.stack([x * 255 // 1279, y * 255 // 799, (x ^ y) & 255, x * 0 + 255], -1).astype(np.uint8).tofile('$T/in')"
bad=0
# to the HDR page and Calibrate; peak and paper white moved; "back": returned to where they were, so that the game has to look as before from Done on
for way in back new; do
  rm -f "$O"/*.raw; [ $way = back ] && keys="Enter Right Right Enter Down Enter Right Left Enter Up Enter Left Left Enter Down Down Enter" || keys="Enter Right Enter Down Enter Right Enter Down Enter"
  K='Insert@24,Right bracket@30,Right bracket@34,Right bracket@38,Right bracket@42'; f=50; for k in Down Down Down Down Down Down Enter; do K+=",$k@$f"; f=$((f + 5)); done
  f=$((f + 5)); for k in $keys; do K+=",$k@$f"; f=$((f + 5)); done
  env EVERLIT=1 XDG_CONFIG_HOME="$T" VK_IMPLICIT_LAYER_PATH="$T/man" VK_ADD_LAYER_PATH="$T/exp" VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation:VK_LAYER_EVERLIT_shown VK_LAYER_VALIDATE_SYNC=true VK_VALIDATION_VALIDATE_SYNC=true \
    SHOWN_OUT="$O" SHOWN_FROM=20 SHOWN_N=$((f - 10)) EVERLIT_TEST_KEYS="$K" "$B/layer_test" "$T/in" 1280 800 --frames $((f + 20)) > "$T/log" 2>&1
  r=$?; [ $r = 77 ] && exit 77; grep -qF 'shown as HDR10' "$T/log" || { cat "$T/log"; exit 77; }
  if [ $r != 0 ] || grep -qE 'VUID|SYNC-HAZARD' "$T/log"; then echo "$way: exit $r"; grep -E 'VUID|SYNC-HAZARD' "$T/log" | head -5; bad=1; fi
  python3 "$(dirname "$0")/calibrate_check.py" "$O" $way || { echo "$way: WRONG"; bad=1; }
done
grep -q '^peak_nits = 610$' "$T/everlit/games/layer_test.toml" && grep -q '^paper_white = 208$' "$T/everlit/games/layer_test.toml" || { echo "not saved"; cat "$T/everlit/games/layer_test.toml"; bad=1; }
exit $bad
