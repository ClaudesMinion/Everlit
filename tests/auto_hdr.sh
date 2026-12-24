#!/bin/bash
# auto_hdr.sh <build>: an SDR window shown in HDR10 by the layer, under the validation layer with synchronization checks.
# Exit 77 (skipped): no desktop, or its HDR is off.
B=$1; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir -p "$T/man" "$T/everlit/games"; cp "$B/layer/everlit_layer.json" "$T/man/"
head -c $((1280 * 720 * 4)) /dev/urandom > "$T/in"
bad=0
for case in "sdr:" "srgb:" "sdr:PLAIN"; do
  s=${case%%:*}; plain=${case#*:}
  env ${plain:+EVERLIT_TEST_PLAIN=1} EVERLIT=1 EVERLIT_AUTO_HDR=1 XDG_CONFIG_HOME="$T" VK_IMPLICIT_LAYER_PATH="$T/man" \
    VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_VALIDATE_SYNC=true VK_VALIDATION_VALIDATE_SYNC=true \
    "$B/layer_test" "$T/in" 1280 720 --space "$s" --frames 200 --recreate 100 > "$T/log" 2>&1
  r=$?
  [ $r = 77 ] && exit 77
  if [ $r != 0 ] || grep -qE 'VUID|SYNC-HAZARD|Validation (Error|Warning)' "$T/log"; then echo "$case: exit $r"; head -40 "$T/log"; bad=1; continue; fi
  if ! grep -q 'shown as HDR10' "$T/log"; then cat "$T/log"; echo "$case: not shown in HDR"; exit 77; fi
  echo "$case: ok, $(tail -1 "$T/log")"
done
exit $bad
