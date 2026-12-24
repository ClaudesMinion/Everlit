#!/bin/bash
# Installs the layer for this user (no root): install_layer.sh [--remove]. It loads only in games started with EVERLIT=1 (or AMDNR=1).
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
data=${XDG_DATA_HOME:-$HOME/.local/share}/vulkan/implicit_layer.d
lib=$HOME/.local/lib/everlit; manifest=$data/everlit.json
remove_old() {   # an install under the project's first name: with both, every frame would be processed twice
  local old=$HOME/.local/lib/amdnr
  rm -f "$data/amdnr.json" "$old/libVkLayer_amdnr.so" "$old/libamdnr_vk.so.0"; rmdir "$old" 2>/dev/null || true
}
if [[ ${1:-} == --remove ]]; then
  remove_old; rm -f "$manifest" "$lib/libVkLayer_everlit.so"; rmdir "$lib" 2>/dev/null || true
  echo "Removed. Game settings stay in ~/.config/everlit."; exit 0
fi
bash "$here/tools/move_old.sh"
[[ -d $HOME/.local/share/everlit/root/dlssnr-amd ]] || { echo "Shaders are missing: run tools/assemble_root.sh first." >&2; exit 1; }
ninja -C "$here/build" amdnr_layer >/dev/null
mkdir -p "$lib" "$data"
# to a new file, then renamed: a running game keeps the one it has open
f=libVkLayer_everlit.so; cp -L "$here/build/$f" "$lib/$f.new"; mv "$lib/$f.new" "$lib/$f"
remove_old
sed "s|\"library_path\": .*|\"library_path\": \"$lib/$f\",|" "$here/build/layer/everlit_layer.json" > "$manifest"
echo "Installed. Add EVERLIT=1 to a game's launch options (Steam: EVERLIT=1 %command%)."
