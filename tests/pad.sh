#!/bin/bash
# pad.sh <build>: the menu worked by a pad alone, by scripted presses, under the validation layer with synchronization checks. Every page is walked
# row by row and has to give the focus to each control it has; then what the buttons do. Exit 77 (skipped): no desktop.
B=$1; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; export B T
SAVED='depth_image = "D32F 1.000 u22 n1 near0"\nmotion_image = "RG16F 1.000 u12 n1 way0"\n'
python3 -c "import numpy as np; y, x = np.mgrid[0:800, 0:1280]; np.stack([x * 255 // 1279, y * 255 // 799, (x ^ y) & 255, x * 0 + 255], -1).astype(np.uint8).tofile('$T/in')"
script() { python3 - "$@" <<'P'
import sys
at = int(sys.argv[1]); out = []
walk = 'up;up;up;' + ('left;' * 8 + 'right;' * 8 + 'down;') * int(sys.argv[3])
for k in sys.argv[2].replace('WALK', walk).split(';'):
    k = k.strip()
    if not k: continue
    if k[0] == '.': at += int(k[1:]); continue        # ".40": wait so many frames
    out.append(f'Pad {k}@{at}'); at += (int(k.split(':')[1]) + 2) if ':' in k else 4
print(','.join(out), at)
P
}
run() {   # name, settings of the game, first frame, presses ("WALK": over the whole page), rows, the game and its arguments
  local D=$T/$1 name=$1 K n; mkdir -p "$D/man" "$D/everlit/games"; cp "$B/layer/everlit_layer.json" "$D/man/"
  read -r K n <<< "$(script "$3" "$4" "$5" | sed 's/ \([0-9]*\)$/\t\1/' | tr ' \t' '~ ')"; K=${K//\~/ }
  for g in layer_test probe_test; do printf "enabled = true\nnr = false\n$2" > "$D/everlit/games/$g.toml"; done; shift 5
  env EVERLIT=1 EVERLIT_TEST_PAD=1 XDG_CONFIG_HOME="$D" VK_IMPLICIT_LAYER_PATH="$D/man" VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_VALIDATE_SYNC=true VK_VALIDATION_VALIDATE_SYNC=true \
    EVERLIT_TEST_KEYS="$K" "$@" --frames $((n + 150)) > "$D/log" 2>&1
  local r=$?; [ $r = 77 ] && return 77
  if [ $r != 0 ] || grep -qE 'VUID|SYNC-HAZARD|Validation (Error|Warning)' "$D/log"; then echo "$name: exit $r"; grep -E 'VUID|SYNC-HAZARD' "$D/log" | head -5; return 1; fi
}
all() {   # name, the page as the log names it: were all its controls in reach?
  python3 - "$T/$1/log" "$1" "$2" <<'P'
import re, sys
seen, of = {}, {}
for m in re.finditer(r'pad: page (\w+) control (-?\d+) of (\d+)', open(sys.argv[1], errors='replace').read()):
    if m[1] == sys.argv[3]: seen.setdefault(int(m[3]), set()).add(int(m[2]))
most = max(seen) if seen else 0; missed = sorted(set(range(most)) - seen.get(most, set()))
print(f'{sys.argv[2]}: {most - len(missed)} of {most} controls reached' + (f', not {missed}' if missed else '')); sys.exit(bool(missed) or most < 10)
P
}
says() { grep -qF -- "$2" "$T/$1/$3" || { echo "$1: no \"$2\" in $3"; cat "$T/$1/$3" | grep -v '^pad' | tail -30; return 1; }; }
P() { echo "$B/layer_test" "$T/in" 1280 800; }
export -f script run all says P
page() { local n=$1 name=$2 set=$3 rb= i; for ((i = 0; i < n; ++i)); do rb+='RB;'; done; run "$name" "$set" 24 "open;$rb;WALK" "$4" $(P) && all "$name" "$n"; }
pids=(); bad=0; reap() { local p r; for p in "${pids[@]}"; do wait "$p"; r=$?; [ $r = 77 ] && exit 77; [ $r = 0 ] || bad=1; done; pids=(); }
page 0 picture '' 9 & pids+=($!)
page 1 look '' 13 & pids+=($!)
page 2 multi_pass 'passes = 2\n' 8 & pids+=($!)
page 3 lsfg '' 10 & pids+=($!)
reap
page 4 hdr '' 8 & pids+=($!)
page 5 limiter 'limit = 75\n' 7 & pids+=($!)
page 6 performance '' 5 & pids+=($!)
page 7 hotkeys '' 7 & pids+=($!)
reap
# Advanced, with a game whose data are known: its button, every row, Show for as long as A is held, back by B
(export EVERLIT_GAME_DATA=1 EVERLIT_GAME_DATA_LEARN=60,1,0; run advanced "$SAVED" 200 'open;RB;A;WALK;.10;up;right;A:30;.10;B;.10;B' 11 "$B/probe_test" --size 960 600 && all advanced 1a && { n=$(grep -c '^pad.* show$' "$T/advanced/log"); echo "advanced: Show for $n frames of 30"; [ "$n" -ge 28 ] && [ "$n" -le 32 ]; }) & pids+=($!)
# Auto HDR: its page and the calibration; B leaves that without its values, back on the button it was opened with
(run calibrate 'auto_hdr = true\nhdr_brightness_from_desktop = false\npeak_nits = 600\npaper_white = 203\n' 24 'open;RB;RB;RB;RB;WALK;up;A;.10;right;right;down;.4;down;.4;up;.4;B;.20' 9 $(P); r=$?; [ $r = 0 ] || exit $r
 grep -qF 'shown as HDR10' "$T/calibrate/log" || { echo 'calibrate: skipped, HDR is off'; exit 0; }
 all calibrate 4 && python3 - "$T/calibrate/log" <<'Q' &&
import re, sys
t = [tuple(m) for m in re.findall(r'pad: page (\w+) control (-?\d+) of', open(sys.argv[1], errors='replace').read())]
c = [n for n, x in enumerate(t) if x[0] == '4c']; ok = bool(c) and t[c[0]][1] == '0' and {t[n][1] for n in c} == {'0', '1', '2'} and t[c[-1] + 1] == t[c[0] - 1] == t[-1]
print('calibrate: ' + ('its three controls, and back to its button' if ok else 'WRONG')); sys.exit(not ok)
Q
 says calibrate 'peak_nits = 600' everlit/games/layer_test.toml) & pids+=($!)
# What the buttons do: a switch, a slider by one step and held, a button row, B closes, a pad's button bound to the menu and used
(run change '' 24 'open;down;right;left;A;down;down;A;.8;RB;down;left;.4;down;left:150;.10;RB;LB;.4;B;.150' 1 $(P) && says change 'spread = 1' everlit/games/layer_test.toml && says change 'steady_light = false' everlit/games/layer_test.toml && says change 'strength = 0.99' everlit/games/layer_test.toml \
 && { grep -qE '^light = 0\.[0-9]' "$T/change/everlit/games/layer_test.toml" || { echo 'change: light did not run'; exit 1; }; }) & pids+=($!)
# 1/3 is there without the game's motion data, and it is what runs
(run third 'nr = true\n' 24 'open;down;right;right;A;.8;B;.60' 1 $(P) && says third 'spread = 3' everlit/games/layer_test.toml && says third 'per frame: 1/3' log) & pids+=($!)
(run bind '' 24 'open;LB;A;.4;B;.4;A;.4;X;.10;X;.10;X;.10;down;down;right;A;.10;B;.150' 1 $(P) && says bind 'menu = "Pad X"' everlit/config.toml && says bind 'pad_menu = "select"' everlit/config.toml) & pids+=($!)
reap
exit $bad
