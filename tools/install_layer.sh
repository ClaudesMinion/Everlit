#!/bin/bash
# Installs the layer for this user (no root): install_layer.sh [--remove]. It loads only in games started with AMDNR=1.
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
data=${XDG_DATA_HOME:-$HOME/.local/share}
lib=$HOME/.local/lib/amdnr; manifest=$data/vulkan/implicit_layer.d/amdnr.json
if [[ ${1:-} == --remove ]]; then
  rm -f "$manifest" "$lib/libVkLayer_amdnr.so" "$lib/libamdnr_vk.so.0"; rmdir "$lib" 2>/dev/null || true
  echo "Removed. Game settings stay in ~/.config/amdnr."; exit 0
fi
[[ -d $HOME/.local/share/amdnr/root/dlssnr-amd ]] || { echo "Shaders are missing: run tools/assemble_root.sh first." >&2; exit 1; }
ninja -C "$here/build" amdnr_layer >/dev/null
mkdir -p "$lib" "$(dirname "$manifest")"
# to a new file, then renamed: a running game keeps the one it has open
f=libVkLayer_amdnr.so; cp -L "$here/build/$f" "$lib/$f.new"; mv "$lib/$f.new" "$lib/$f"
sed "s|\"library_path\": .*|\"library_path\": \"$lib/libVkLayer_amdnr.so\",|" "$here/build/layer/amdnr_layer.json" > "$manifest"
echo "Installed. Add AMDNR=1 to a game's launch options (Steam: AMDNR=1 %command%)."
