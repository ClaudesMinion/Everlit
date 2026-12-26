#!/bin/bash
# probe.sh <build>: the game data probe against a window whose depth and motion are known (probe_test.cpp), under the validation layer
# with synchronization checks. Exit 77 (skipped): no desktop.
B=$1; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; export B T
one() {   # name, what the last line has to hold, what it must not, probe_test's arguments
  local D=$T/$1 name=$1 yes=$2 no=$3; shift 3; mkdir -p "$D/man" "$D/everlit/games"; cp "$B/layer/everlit_layer.json" "$D/man/"
  printf 'enabled = true\nnr = true\nquality = "faster"\n%b' "$KNOWN" > "$D/everlit/games/probe_test.toml"
  env EVERLIT=1 EVERLIT_GAME_DATA=1 $SHOWN EVERLIT_GAME_DATA_LOG="$D/log" XDG_CONFIG_HOME="$D" VK_IMPLICIT_LAYER_PATH="$D/man" \
    VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_VALIDATE_SYNC=true VK_VALIDATION_VALIDATE_SYNC=true "$B/probe_test" --size 960 600 --frames 420 "$@" > "$D/out" 2>&1
  local r=$? last; [ $r = 77 ] && return 77
  last=$(grep '^sec' "$D/log" | tail -1)
  if [ $r != 0 ] || grep -qE 'VUID|SYNC-HAZARD|Validation (Error|Warning)' "$D/out" || ! grep -qE "$yes" <<< "$last" || { [ -n "$no" ] && grep -qE "$no" <<< "$last"; }; then echo "$name: WRONG, exit $r"; echo "$last"; grep -E 'VUID|SYNC-HAZARD' "$D/out" | head -5; return 1; fi
  echo "$name: ok"
}
REALH='D32F[^]]* LOCKED.*RG16F [^]]* LOCKED[^]]*unit=2'; real='D32[^]]* LOCKED.*RG16F [^]]* LOCKED'; pids=(); bad=0
one plain "$real.*unit=0 flip=0" 'depth[^|]*lost=[1-9]' & pids+=($!)
one other "D16 [^]]* LOCKED.*RG16F [^]]* LOCKED[^]]*unit=2 flip=2" '' --via pass --depth d16 --motion pixels --flip 2 & pids+=($!)
for p in "${pids[@]}"; do wait "$p"; r=$?; [ $r = 77 ] && exit 77; [ $r = 0 ] || bad=1; done; pids=()
# both as pictures over the game (Show), at half size and in pixels: only that it runs clean
SHOWN="EVERLIT_SHOW_GAME_DATA=1"
one shown "$REALH" '' --half --motion pixels & pids+=($!); SHOWN=
one linear "R32F [^]]* LOCKED.*unit=1 flip=1" '' --depth r32 --linear --via barrier2 --half --motion half --flip 1 & pids+=($!)
one cleared 'cleared.*RG16F [^]]* LOCKED' 'depth[^|]*LOCKED' --clear --via dynamic & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
one wrong_ones 'depth n=3 locks=0.*motion n=3 locks=0' 'LOCKED' --no-real & pids+=($!)
one lost 'depth n=3 locks=1 lost=1.*motion n=3 locks=1 lost=1' 'LOCKED' --drop 320 & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
# found the last time: in use long before 60 frames are scored, and gone on the spot when it stops being true
KNOWN='depth_image = "D32F 1.000"\nmotion_image = "RG16F 1.000"\n'
one again 'in use depth=1.00 motion=1.00' '' --frames 160 & pids+=($!)
one again_lost 'lost=1.*lost=1.*in use depth=0.00 motion=0.00' 'LOCKED' --drop 200 & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=(); KNOWN=
# pauses, loading screens and a second of doubt cost nothing; one that was wrong for a while comes back; a mask in a depth format is not the scene's depth
KNOWN='depth_image = "D32F 1.000"\nmotion_image = "RG16F 1.000"\n'
one pause "$real.*in use depth=1.00 motion=1.00" 'lost=[1-9]' --pause 200 330 & pids+=($!)
one load "$real.*in use depth=1.00 motion=1.00" 'lost=[1-9]' --load 200 330 & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
one doubt "$real.*in use depth=1.00 motion=1.00" 'lost=[1-9]' --doubt 200 250 & pids+=($!)
one long_doubt 'motion n=3 locks=1 lost=1' 'RG16F [^]]* LOCKED' --doubt 200 420 & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
one back 'locks=2 lost=1.* LOCKED.*locks=2 lost=1.* LOCKED' 'SHUT' --drop 160 --back 200 --frames 600 & pids+=($!)
KNOWN=
one mask 'depth n=3 locks=0.*RG16F [^]]* LOCKED' 'depth[^|]*LOCKED' --mask --depth d32s8 --via pass & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
one churn "$real" '' --churn --depth d32s8 --via pass & pids+=($!)
# a camera ten times as fast, where our own estimate is the one that is wrong
one fast "$real" 'lost=[1-9]' --speed 10 & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done
exit $bad
