#!/bin/bash
# clip.sh <build>: a clip of the test window's depth and motion recorded (EVERLIT_GAME_DATA_CLIP) under the validation layer, then replayed (clip_test). Exit 77 (skipped): no desktop.
B=$1; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; mkdir -p "$T/man" "$T/everlit/games" "$T/clips"; cp "$B/layer/everlit_layer.json" "$T/man/"
printf 'enabled = true\nnr = true\nquality = "faster"\ndepth_image = "D32F 1.000 u22 n1 near0"\nmotion_image = "RG16F 1.000 u12 n1 way10"\n' > "$T/everlit/games/probe_test.toml"
env EVERLIT=1 EVERLIT_GAME_DATA=1 EVERLIT_GAME_DATA_CLIP="$T/clips" EVERLIT_TEST_KEYS=F9@120,F9@140 XDG_CONFIG_HOME="$T" VK_IMPLICIT_LAYER_PATH="$T/man" \
  VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_VALIDATE_SYNC=true VK_VALIDATION_VALIDATE_SYNC=true "$B/probe_test" --size 1280 800 --frames 240 --motion pixels --flip 2 > "$T/out" 2>&1
r=$?; [ $r = 77 ] && exit 77
if [ $r != 0 ] || grep -qE 'VUID|SYNC-HAZARD' "$T/out"; then echo "recording: WRONG, exit $r"; grep -E 'VUID|SYNC-HAZARD' "$T/out" | head -5; exit 1; fi
C=("$T"/clips/*); [ ${#C[@]} = 1 ] && grep -q '^frames 90' "${C[0]}/clip.txt" && ! grep -q '^have .*[0-2]' "${C[0]}/clip.txt" || { echo "WRONG: not one whole clip"; ls -R "$T/clips"; cat "$T"/clips/*/clip.txt; exit 1; }
"$B/clip_test" "${C[0]}" --frames 24 --spread 2 --min-explained 0.6 2>/dev/null | grep -E '^(all|1/|the vec|/)'; exit "${PIPESTATUS[0]}"
