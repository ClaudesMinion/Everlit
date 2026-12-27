#!/bin/bash
# probe.sh <build>: the game data probe against a window whose depth and motion are known (probe_test.cpp), under the validation layer
# with synchronization checks. Exit 77 (skipped): no desktop.
B=$1; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; export B T
one() {   # name, what the last line has to hold, what it must not, probe_test's arguments
  local D=$T/$1 name=$1 yes=$2 no=$3; shift 3; mkdir -p "$D/man" "$D/everlit/games"; cp "$B/layer/everlit_layer.json" "$D/man/"
  printf 'enabled = true\nnr = true\nquality = "faster"\n%b' "$KNOWN" > "$D/everlit/games/probe_test.toml"
  env EVERLIT=1 EVERLIT_GAME_DATA=1 EVERLIT_GAME_DATA_LEARN=${LEARN:-60,1,0} $SHOWN EVERLIT_GAME_DATA_LOG="$D/log" XDG_CONFIG_HOME="$D" VK_IMPLICIT_LAYER_PATH="$D/man" \
    VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_VALIDATE_SYNC=true VK_VALIDATION_VALIDATE_SYNC=true "$B/probe_test" --size 960 600 --frames 420 "$@" > "$D/out" 2>&1
  local r=$? last; [ $r = 77 ] && return 77
  last=$(grep '^sec' "$D/log" | tail -1)
  if [ $r != 0 ] || grep -qE 'VUID|SYNC-HAZARD|Validation (Error|Warning)' "$D/out" || ! grep -qE "$yes" <<< "$last" || { [ -n "$no" ] && grep -qE "$no" <<< "$last"; } || ! grep -q "$FILE" "$D/everlit/games/probe_test.toml"; then echo "$name: WRONG, exit $r"; echo "$last"; grep -E 'VUID|SYNC-HAZARD' "$D/out" | head -5; return 1; fi
  echo "$name: ok"
}
SAVED='depth_image = "D32F 1.000 u22 n1 near0"\nmotion_image = "RG16F 1.000 u12 n1 way0"\n'   # as a verdict is written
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
one lost 'depth n=3 locks=1 lost=1.*motion n=3 locks=1 lost=1.*in use depth=0.00 motion=0.00' '' --drop 300 & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
# found the last time: in use long before 60 frames are scored, and gone on the spot when it stops being true
KNOWN=$SAVED
one again 'in use depth=1.00 motion=1.00' '' --frames 160 & pids+=($!)
one again_lost 'lost=1.*lost=1.*in use depth=0.00 motion=0.00' '' --drop 200 & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=(); KNOWN=
# pauses, loading screens and a second of doubt cost nothing; one that was wrong for a while comes back; a mask in a depth format is not the scene's depth
KNOWN=$SAVED
one pause "$real.*in use depth=1.00 motion=1.00" 'lost=[1-9]' --pause 200 330 & pids+=($!)
one load "$real.*in use depth=1.00 motion=1.00" 'lost=[1-9]' --load 200 330 & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
one doubt "$real.*in use depth=1.00 motion=1.00" 'lost=[1-9]' --doubt 200 250 & pids+=($!)
one long_doubt "$real.*in use depth=1.00 motion=0.[4-7]" 'lost=[1-9]' --doubt 150 420 & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
one back 'locks=1 lost=1.*locks=1 lost=1.*in use depth=1.00 motion=1.00' '' --drop 160 --back 260 --frames 1100 & pids+=($!)
# a menu over the game, in which it draws no depth; the images made anew, at once and only much later; two motion images in turn
one menu "$real.*in use depth=1.00 motion=1.00" 'lost=[1-9]' --menu 150 330 & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
one over "$real.*in use depth=1.00 motion=1.00" 'lost=[1-9]' --pause 150 330 --over 150 330 & pids+=($!)
one anew "lost=0 gone=1.*lost=0 gone=1.*in use depth=1.00 motion=1.00" '' --away 100 101 --frames 700 & pids+=($!)
one turns "$real.*in use depth=1.00 motion=1.00" 'lost=[1-9]' --turns & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
# failing again and again: noted, and the next session gives the game up
FILE='game_data_note = "often lost"' one often 'lost=[3-9]' '' --every 420 --drop 100 --back 230 --frames 1600 & pids+=($!)
KNOWN="$KNOWN"'game_data_note = "often lost"\n'
FILE='motion_image = "unreliable"' one given_up 'lost=[3-9]' 'LOCKED|in use depth=[^0]' --every 420 --drop 100 --back 230 --frames 1600 & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
KNOWN=
one mask 'depth n=3 locks=0.*RG16F [^]]* LOCKED' 'depth[^|]*LOCKED' --mask --depth d32s8 --via pass & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
one churn "$real" '' --churn --depth d32s8 --via pass & pids+=($!)
# hundreds of images, most of them drawn once and never again (Black Flag): the two that are used are kept, and read
one many "$real" 'lost=[1-9]' --many 150 --frames 700 & pids+=($!)
# a camera ten times as fast, where our own estimate is the one that is wrong
one fast "$real" 'lost=[1-9]' --speed 10 & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
# learning uses nothing; what was learned is used from the next cut; a verdict that is wrong, or finds no such image, is learned anew
LEARN=100000,1,0
one learning 'depth n=3 locks=0.*motion n=3 locks=0' 'LOCKED|in use depth=[^0]' & pids+=($!)
LEARN=60,1,1
LEARN=300,1,2 one learned_over "$real" 'lost=[1-9]' --pause 40 300 --over 40 300 --frames 800 & pids+=($!)
one learned "$real.*in use depth=1.00 motion=1.00" 'lost=[1-9]' --load 200 230 & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=(); LEARN=
KNOWN='depth_image = "R16 1.000 u12 n1 near0"\nmotion_image = "RG32F 1.000 u12 n1 way0"\n'
one wrong_known "lost=1.*$real" 'R16 [^]]* LOCKED|RG32F [^]]* LOCKED' & pids+=($!)
KNOWN='depth_image = "D16 0.500 u22 n1 near0"\nmotion_image = "RG16S 0.500 u12 n1 way0"\n'
one no_such "$real" 'lost=[1-9]' & pids+=($!); KNOWN=
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
# "none" by an older version's tests is looked into again; by this one's it stands
KNOWN='depth_image = "none"\nmotion_image = "RG16F 1.000 u12 n1 way0"\ngame_data_found = "2026-12-26, probe 2, depth none in 1794"\n'
one old_none "$real" 'lost=[1-9]' & pids+=($!)
KNOWN=${KNOWN/probe 2/probe 5}
one none_stands 'depth n=3 locks=0.*RG16F [^]]* LOCKED' 'depth[^|]*LOCKED' & pids+=($!); KNOWN=
for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=()
# what is known comes only after a long title screen: used from then on, not learned again (this run cannot learn)
KNOWN=$SAVED; LEARN=100000,1,0
one late "$real.*in use depth=1.00 motion=1.00" 'lost=[1-9]' --away 2 200 --frames 520 & pids+=($!); KNOWN=; LEARN=
for p in "${pids[@]}"; do wait "$p" || bad=1; done
exit $bad
