#!/bin/bash
# gamefile.sh <build> [names]: the file for the game's folder (src/gamefile) against a small Direct3D 12 game under Proton's own Wine: what the
# game sees is the same with it and without it, and the layer gets each frame's own depth and motion. Exit 77 (skipped): no Proton or no desktop.
B=$(realpath "$1"); shift; ROOT=${EVERLIT_DATA:-$HOME/.local/share/everlit}; CACHE=${XDG_CACHE_HOME:-$HOME/.cache}; WANT=" $* "; P=${EVERLIT_TEST_PROTON:-}
[ -z "$P" ] && for d in /usr/share/steam/compatibilitytools.d/proton-cachyos-slr/files ~/.local/share/Steam/compatibilitytools.d/*/files; do [ -x "$d/bin/wine" ] && [ -f "$d/lib/wine/vkd3d-proton/x86_64-windows/d3d12core.dll" ] && { P=$d; break; }; done
[ -n "$P" ] && [ -n "$DISPLAY" ] || { echo "no Proton or no desktop"; exit 77; }
T=$(mktemp -d); H=${EVERLIT_TEST_PREFIX:-$T/home}; mkdir -p "$H"; bad=0
wine_() { env -u WAYLAND_DISPLAY -u SteamAppId HOME="$H" XDG_CACHE_HOME="$CACHE" WINEPREFIX="$H/pfx" WINEDEBUG=-all LD_LIBRARY_PATH="$P/lib/x86_64-linux-gnu:$P/lib" VKD3D_SHADER_CACHE_PATH=0 VKD3D_DEBUG=none \
  WINEDLLOVERRIDES="mscoree,mshtml,winemenubuilder.exe=d;d3d12,d3d12core,dxgi=n" VK_LOADER_LAYERS_DISABLE='VK_LAYER_MANGOHUD*,VK_LAYER_FROG*,VK_LAYER_LSFG*,VK_LAYER_LEGION*' "$@"; }
trap 'WINEPREFIX="$H/pfx" "$P/bin/wineserver" -k 2>/dev/null; rm -rf "$T"' EXIT
folder() {   # name, whose file: a game's folder with the tests' own upscaler, as version 2 or 9, and ours over it
  local D=$T/$1; mkdir -p "$D/cfg/everlit/games" "$D/man"; cp "$B/gamefile/game.exe" "$P"/lib/wine/vkd3d-proton/x86_64-windows/d3d12{,core}.dll "$P/lib/wine/dxvk/x86_64-windows/dxgi.dll" "$P"/lib/vkd3d/x86_64-windows/*.dll "$D/"; cp "$B/layer/everlit_layer.json" "$D/man/"
  case $2 in own) cp "$B/gamefile/original2.dll" "$D/amd_fidelityfx_loader_dx12.dll";; missing) cp "$B/gamefile/amd_fidelityfx.dll" "$D/amd_fidelityfx_loader_dx12.dll";;
    *) cp "$B/gamefile/amd_fidelityfx.dll" "$D/amd_fidelityfx_loader_dx12.dll"; cp "$B/gamefile/original$2.dll" "$D/amd_fidelityfx_loader_dx12.everlit-original.dll";; esac
  if [ "$2" = own ]; then cp "$B/gamefile/original2.dll" "$D/libxess.dll"; elif [ "$2" != missing ]; then cp "$B/gamefile/libxess.dll" "$D/"; cp "$B/gamefile/original$2.dll" "$D/libxess.everlit-original.dll"; fi
  if [ -n "$EVERLIT_TEST_ORIGINAL" ] && [ "$2" = 2 ]; then cp "$EVERLIT_TEST_ORIGINAL"/amd_fidelityfx_{loader,upscaler}_dx12.dll "$D/"; mv "$D/amd_fidelityfx_loader_dx12.dll" "$D/amd_fidelityfx_loader_dx12.everlit-original.dll"; cp "$B/gamefile/amd_fidelityfx.dll" "$D/amd_fidelityfx_loader_dx12.dll"; cp "$EVERLIT_TEST_ORIGINAL/libxess.dll" "$D/libxess.everlit-original.dll" 2> /dev/null; fi   # AMD's own, from a game
}
run() {   # name, then VAR=value ..., then the game's arguments
  local D=$T/$1; shift; local v=(); while [[ $1 == *=* ]]; do v+=("$1"); shift; done
  ( cd "$D" && wine_ XDG_CONFIG_HOME="$D/cfg" CALLS='calls.txt' "${v[@]}" timeout -k 5 ${LIMIT:-50} "$P/bin/wine" ./game.exe "$@" > out.txt 2> err.txt ); }
layer() { echo EVERLIT=1 EVERLIT_GAME_FILE=1 "EVERLIT_GAME_DATA_LOG=$T/$1/log" EVERLIT_GAME_FILE_TRACE=1 "EVERLIT_DATA=$ROOT" "VK_IMPLICIT_LAYER_PATH=$T/$1/man" $CHECKS; }
CHECKS="VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_VALIDATE_SYNC=true VK_VALIDATION_VALIDATE_SYNC=true"; [ -n "$NO_CHECKS" ] && CHECKS=
wanted() { [ "$WANT" = "  " ] || [[ $WANT == *" $1 "* ]]; }
say() { if [ "$2" = 0 ]; then echo "$1: ok $3"; else echo "$1: FAILED $3"; bad=1; fi; }
wine_ timeout 60 "$P/bin/wine" wineboot -i > /dev/null 2>&1

if wanted same; then   # the game cannot tell: the same picture to the byte, the same calls with the same contents, the same answers
  for v in 2 9; do folder own own; folder ours$v $v; [ $v = 9 ] && cp "$B/gamefile/original9.dll" "$T/own/amd_fidelityfx_loader_dx12.dll"
    for d in own ours$v; do run $d --no-window --frames 40 --ahead --turns --out picture; done
    r=0; grep -q '^done' "$T/own/out.txt" && for f in picture calls.txt; do cmp -s "$T/own/$f" "$T/ours$v/$f" || r=1; done || r=1; diff <(grep -v '^ms' "$T/own/out.txt") <(grep -v '^ms' "$T/ours$v/out.txt") > /dev/null || r=1
    say "same, version $v" $r "$(wc -l < "$T/ours$v/calls.txt") calls, $(stat -c %s "$T/ours$v/picture") bytes"; rm -rf "$T/own" "$T/ours$v"; done
  folder own own; folder oursx 2; for d in own oursx; do run $d --no-window --frames 40 --ahead --turns --xess --out picture; done; r=0; grep -q 'xess create 0 init 0 scale 0 jitter 0 0.25 0.75' "$T/oursx/out.txt" || r=1; for f in picture calls.txt; do cmp -s "$T/own/$f" "$T/oursx/$f" || r=1; done; say "same, XeSS" $r "$(wc -l < "$T/oursx/calls.txt") calls"
fi
if wanted missing; then folder missing missing; run missing --no-window --frames 5; grep -q 'create 4 query 4 configure 1' "$T/missing/out.txt" && grep -q '^done' "$T/missing/out.txt"; say "missing original still answers" $? "$(head -1 "$T/missing/out.txt")"; fi

follow() {   # name, version, expected share of frames, arguments: every frame's own record, and its own image
  local n=$1 v=$2 most=$3; shift 3; folder "$n" "$v"; printf 'enabled = true\nnr = true\nquality = "performance"\nedge_guard = 0.50\ngame_file = true\n' > "$T/$n/cfg/everlit/games/game.exe.toml"
  run "$n" $(layer "$n") $EXTRA "$@"; local r=0; grep -q '^done' "$T/$n/out.txt" || r=1
  local w; w=$(python3 - "$T/$n" <<'PY'
import re, sys
d = sys.argv[1]; shown = [tuple(map(int, m)) for m in re.findall(r'frame (\d+) call (\d+) image (\d+)\n', open(d + '/out.txt').read())]
seen = {}
for l in open(d + '/log'):
    m = re.match(r'trace shown=(\d+) call=(\d+) depth=#(\d+) motion=#(\d+)', l)
    if m: seen[int(m[1])] = tuple(int(x) for x in m.groups()[1:])
right = wrong = none = 0; images = {}
for n, call, k in shown:
    s = seen.get(n)
    if not s or not s[1] or not s[2]: none += 1; continue
    images.setdefault(k, set()).add(s[1:]); right += s[0] == call; wrong += s[0] != call
mixed = len(images) > 1 and bool(images[0] & images[1])
print(right, wrong, none, int(mixed))
PY
)
  set -- $w; [ "${2:-1}" = 0 ] && [ "${4:-1}" = 0 ] && [ "${1:-0}" -ge "$most" ] || r=1
  grep -qE 'VUID|SYNC-HAZARD|Validation (Error|Warning)' "$T/$n/err.txt" "$T/$n/out.txt" && { r=1; grep -hE 'VUID|SYNC-HAZARD' "$T/$n/err.txt" "$T/$n/out.txt" | head -3 | cut -c1-400; }
  [ $r = 0 ] || { tail -3 "$T/$n/out.txt"; tail -4 "$T/$n/log" | cut -c1-900; }
  say "$n" $r "$1 frames with their own, $2 with another's, $3 without"
}
network() {   # the network at work with them: both let in fully, and what they are used as is what the game said
  local n=$1 look=$2; shift 2; follow "$n" 2 $((${LONG:-600} - 10)) --frames ${LONG:-600} "$@"; grep '^sec' "$T/$n/log" | tail -1 | grep -qE "$look"; say "$n, as used" $? "$(grep '^sec' "$T/$n/log" | tail -1 | grep -o 'weight=[^ ]*\|near=[^ ]*\|scale [^ ]*' | tr '\n' ' ')"; }
silent() {   # the upscaler is switched off while playing: the probe takes over after ten seconds, and the frames go on
  follow silent 2 100 --frames 2300 --quiet-from 120 > /dev/null; grep -q 'file: silent for 10 s' "$T/silent/log" && grep -q '^done' "$T/silent/out.txt" && grep -q 'game_file_state = "used"' "$T/silent/cfg/everlit/games/game.exe.toml"; say silent $? "$(grep 'file: silent' "$T/silent/log")"; }
never() {   # never switched on: told to the desktop app
  folder never 2; printf 'enabled = true\nnr = true\nquality = "performance"\nedge_guard = 0.50\n' > "$T/never/cfg/everlit/games/game.exe.toml"; run never $(layer never) --frames 2300 --quiet-from 0; grep -q 'game_file_state = "silent"' "$T/never/cfg/everlit/games/game.exe.toml"; say "never switched on" $? "$(grep state "$T/never/cfg/everlit/games/game.exe.toml")"; }
marked() {   # both at work: the probe, which looks at the pictures, finds what the file says
  EXTRA="EVERLIT_GAME_DATA=1 EVERLIT_GAME_FILE_MARK=1 EVERLIT_GAME_DATA_LEARN=60,1,0"; follow marked 2 890 --frames 900; grep '^sec' "$T/marked/log" | tail -1 | grep -qE 'depth=#1 .* as the probe near alike.*motion=#2 .* as the probe scale 1,1 .*by the probe 1,1'; say "marked, the probe agrees" $? "$(grep '^sec' "$T/marked/log" | tail -1 | grep -o 'depth=#.*' | cut -c1-240)"; }
shown() {   # Show, and what is on the screen then
  EXTRA="EVERLIT_SHOW_GAME_DATA=1 VK_ADD_LAYER_PATH=$T/shown/exp SHOWN_OUT=$T/shown/o SHOWN_FROM=40 SHOWN_N=1"; mkdir -p "$T/shown/exp" "$T/shown/o"
  printf '{"file_format_version":"1.0.0","layer":{"name":"VK_LAYER_EVERLIT_shown","type":"GLOBAL","library_path":"%s/libshown_layer.so","api_version":"1.3.0","implementation_version":"1","description":"test"}}' "$B" > "$T/shown/exp/shown.json"
  CHECKS="VK_INSTANCE_LAYERS=VK_LAYER_EVERLIT_shown:VK_LAYER_KHRONOS_validation VK_LAYER_VALIDATE_SYNC=true"; follow shown 2 58 --frames 60 --turns; [ -n "$(ls "$T/shown/o")" ]; say "shown, a picture of it" $? "$(ls "$T/shown/o" | head -1)"; }
batch() { local pids=() p; for p in "$@"; do eval "$p" & pids+=($!); done; for p in "${pids[@]}"; do wait "$p" || bad=1; done; }
one() { wanted "$1" || return 0; bad=0; "${@:2}"; return $bad; }   # in a shell of its own
batch 'one plain follow plain 2 58 --frames 60' 'one ahead follow ahead 2 58 --frames 60 --ahead --turns' 'one anew follow anew 2 118 --frames 120 --ahead --turns --anew 20'
batch 'one xess follow xess 2 58 --frames 60 --ahead --turns --xess' 'one unknown follow unknown 9 0 --frames 60' 'one network network network "weight=1.00/1.00 near=high.*scale 1,1 " --ahead --turns' 'one pixels network pixels "weight=1.00/1.00.*scale 0.0010416.*,0.00166667" --pixels --ahead'
batch 'one silent silent' 'one never never' 'one marked marked'
batch 'one shown shown'
[ -n "$KEEP" ] && cp -r "$T"/*/ "$KEEP/" 2>/dev/null
exit $bad
