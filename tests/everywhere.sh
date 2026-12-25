#!/bin/bash
# everywhere.sh <build>: who gets the layer, with real windows: the desktop app's switch, a game's own file and the launch options
# against each other; that a new game gets its file; and that settings written beforehand are the ones it starts with. Exit 77 (skipped): no desktop.
B=$1; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; mkdir -p "$T/man" "$T/everlit/games"; cp "$B/layer/everlit_layer.json" "$T/man/"; bad=0
unset EVERLIT AMDNR EVERLIT_DISABLE AMDNR_DISABLE SteamAppId SteamGameId WINEPREFIX STEAM_COMPAT_DATA_PATH
F=$T/everlit/games/probe_test.toml
one() {   # name, yes or no, frames, variables
  local name=$1 want=$2 frames=$3; shift 3
  env "$@" EVERLIT_LOG=1 XDG_CONFIG_HOME="$T" VK_IMPLICIT_LAYER_PATH="$T/man" timeout 60 "$B/probe_test" --size 640 400 --frames "$frames" > "$T/$name" 2>&1; local r=$?; [ $r = 77 ] && exit 77
  local got=no; grep -q '\[everlit\]' "$T/$name" && got=yes
  if [ $r != 0 ] || [ $got != "$want" ]; then echo "$name: WRONG, exit $r, Everlit in it: $got"; tail -3 "$T/$name"; bad=1; else echo "$name: ok"; fi
}
has() { grep -qx "$1" "$F" || { echo "the file lacks: $1"; bad=1; }; }
conf() { echo "everywhere = $1" > "$T/everlit/config.toml"; }
one off no 20 SteamAppId=1
[ -e "$F" ] && { echo "a file without the layer"; bad=1; }
conf true
one no_game no 20 A=1
one new_steam yes 40 SteamAppId=1
has 'enabled = true'; has 'nr = false'   # in the list from now on, and off as every new game
rm -f "$F"; one new_proton yes 40 STEAM_COMPAT_DATA_PATH=/x; has 'enabled = true'
sed -i 's/^enabled.*/enabled = false/' "$F"; one switched_off no 20 SteamAppId=1
sed -i 's/^enabled.*/enabled = true/' "$F"; one launch_off no 20 SteamAppId=1 EVERLIT=0
touch -d "2 days ago" "$F"; conf false; one by_name yes 20 A=1
[ -n "$(find "$F" -mmin -5)" ] || { echo "played now, but its file has the old time"; bad=1; }
rm -f "$F"; one removed no 20 SteamAppId=1
printf 'enabled = true\nquality = "balanced"\n' > "$F"; one before yes 20 A=1
grep -q 'quality balanced' "$T/before" || { echo "the quality set beforehand is not used"; bad=1; }
exit $bad
