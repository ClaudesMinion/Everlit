#!/bin/bash
# Installs the layer and, where Qt 6 is, the desktop app for this user (no root): install_layer.sh [--remove]. The layer loads in games
# switched on in the app, by name or all at once, and in those started with EVERLIT=1 (or AMDNR=1).
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
data=${XDG_DATA_HOME:-$HOME/.local/share}/vulkan/implicit_layer.d
lib=$HOME/.local/lib/everlit; manifest=$data/everlit.json
share=${XDG_DATA_HOME:-$HOME/.local/share}; app=$HOME/.local/bin/everlit; entry=$share/applications/everlit.desktop; icon=$share/icons/hicolor/scalable/apps/everlit.svg
remove_old() {   # an install under the project's first name: with both, every frame would be processed twice
  local old=$HOME/.local/lib/amdnr
  rm -f "$data/amdnr.json" "$old/libVkLayer_amdnr.so" "$old/libamdnr_vk.so.0"; rmdir "$old" 2>/dev/null || true
}
if [[ ${1:-} == --remove ]]; then
  if [[ -f $share/everlit/installed.toml ]]; then echo "Everlit still has a file in a game's folder. Open Everlit, General, Remove all, then run this again." >&2; exit 1; fi
  remove_old; rm -f "$manifest" "$lib/libVkLayer_everlit.so"; rmdir "$lib" 2>/dev/null || true
  rm -f "$app" "$entry" "$icon" "$share"/everlit/gamefile/{amd_fidelityfx,libxess}.dll; rmdir "$share/everlit/gamefile" 2>/dev/null || true
  echo "Removed. Game settings stay in ~/.config/everlit."; exit 0
fi
bash "$here/tools/move_old.sh"
[[ -d $HOME/.local/share/everlit/root/dlssnr-amd ]] || { echo "Shaders are missing: run tools/assemble_root.sh first." >&2; exit 1; }
[[ -f $here/build/build.ninja && -f $here/build/libVkLayer_everlit.so ]] || cmake -S "$here" -B "$here/build" -G Ninja >/dev/null
ninja -C "$here/build" amdnr_layer >/dev/null
with_app=; if grep -q "^build everlit:" "$here/build/build.ninja"; then ninja -C "$here/build" everlit >/dev/null; with_app=1; fi
mkdir -p "$lib" "$data"
# to a new file, then renamed: a running game keeps the one it has open
f=libVkLayer_everlit.so; cp -L "$here/build/$f" "$lib/$f.new"; mv "$lib/$f.new" "$lib/$f"
if grep -q "^build gamefile:" "$here/build/build.ninja"; then   # -DEVERLIT_GAME_FILE=ON: kept here, for the app to place in a game's folder
  ninja -C "$here/build" gamefile >/dev/null; mkdir -p "$share/everlit/gamefile"; for g in amd_fidelityfx libxess; do cp "$here/build/gamefile/$g.dll" "$share/everlit/gamefile/.new"; mv "$share/everlit/gamefile/.new" "$share/everlit/gamefile/$g.dll"; done
fi
remove_old
sed "s|\"library_path\": .*|\"library_path\": \"$lib/$f\",|" "$here/build/layer/everlit_layer.json" > "$manifest"
grep -qF "\"$lib/libVkLayer_everlit.so\"" "$manifest" || { echo "The layer's manifest came out wrong: $manifest" >&2; exit 1; }
if [[ $with_app ]]; then
  mkdir -p "$(dirname "$app")" "$(dirname "$entry")" "$(dirname "$icon")"
  cp "$here/build/everlit" "$app.new"; mv "$app.new" "$app"
  cp "$here/docs/images/everlit.svg" "$icon"
  printf '[Desktop Entry]\nType=Application\nName=Everlit\nComment=Neural lighting for games: on everywhere, and per game\nExec="%s"\nIcon=everlit\nCategories=Game;Settings;\nStartupWMClass=everlit\n' "$app" > "$entry"
  echo "Installed. Open Everlit from the application menu to switch it on for every Steam and Proton game."
  echo "For one game only: EVERLIT=1 in its launch options (Steam: EVERLIT=1 %command%)."
else
  echo "Installed, without the desktop app (Qt 6 not found). Add EVERLIT=1 to a game's launch options (Steam: EVERLIT=1 %command%)."
fi
