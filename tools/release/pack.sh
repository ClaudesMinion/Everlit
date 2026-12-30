#!/usr/bin/env bash
# In the container: the AppImage from what the other scripts made:  pack.sh PARTS OUT   (PARTS/AppDir must not exist yet)
set -euo pipefail
p=$1; out=$2; a=$p/AppDir; q=/opt/qt/6.8.3/gcc_64; v=$(cat /src/tools/release/VERSION); in=$a/usr/lib/everlit
mkdir -p "$a/usr/bin" "$a/usr/plugins" "$in/gamefile" "$in/licences" "$out"
cp "$p/bin/everlit" "$a/usr/bin/"; printf '[Paths]\nPrefix=..\nPlugins=plugins\n' > "$a/usr/bin/qt.conf"
for l in Core Gui Widgets DBus Svg OpenGL WaylandClient XcbQpa; do cp -L "$q/lib/libQt6$l.so.6" "$a/usr/lib/"; done
for l in uc i18n data; do cp -L "$q/lib/libicu$l.so.73" "$a/usr/lib/"; done
for l in cursor.so.0 icccm.so.4 image.so.0 keysyms.so.1 render-util.so.0 util.so.1 xkb.so.1 randr.so.0 shm.so.0 sync.so.1 xfixes.so.0 render.so.0 shape.so.0; do cp -L "/lib/x86_64-linux-gnu/libxcb-$l" "$a/usr/lib/"; done
for l in libxkbcommon.so.0 libxkbcommon-x11.so.0 libwayland-cursor.so.0; do cp -L "/lib/x86_64-linux-gnu/$l" "$a/usr/lib/"; done
for f in platforms/libqxcb.so platforms/libqwayland-generic.so platforms/libqoffscreen.so platformthemes/libqxdgdesktopportal.so iconengines/libqsvgicon.so imageformats/libqsvg.so wayland-shell-integration/libxdg-shell.so wayland-decoration-client/libbradient.so; do mkdir -p "$a/usr/plugins/${f%/*}"; cp "$q/plugins/$f" "$a/usr/plugins/$f"; done
patchelf --set-rpath '$ORIGIN/../lib' "$a/usr/bin/everlit"; for f in "$a"/usr/plugins/*/*.so; do patchelf --set-rpath '$ORIGIN/../../lib' "$f"; done; for f in "$a"/usr/lib/lib*.so*; do patchelf --set-rpath '$ORIGIN' "$f"; done
cp "$p/bin/libVkLayer_everlit.so" "$p/bin/everlit_layer.json" "$p/bin/everlit-gpu" "$p/bin/libamdnr_vk.so.0" "$in/"; patchelf --set-rpath '$ORIGIN' "$in/everlit-gpu"
sed -i 's|"library_path": .*|"library_path": "set at install",|' "$in/everlit_layer.json"
cp "$p/bin/amd_fidelityfx.dll" "$p/bin/libxess.dll" "$in/gamefile/"; cp -r "$p/root" "$p/kit" "$p/python" "$in/"
echo "$v" > "$in/VERSION"; cp /src/docs/images/everlit.svg "$in/"; cp /src/docs/images/everlit.svg "$a/everlit.svg"; ln -s everlit.svg "$a/.DirIcon"
cp /src/LICENSE "$in/licences/Everlit-GPL-3.0.txt"; cp /src/THIRD_PARTY.md "$in/licences/"; cp -r /src/tools/release/licences/. "$in/licences/"; cp /src/third_party/imgui/LICENSE.txt "$in/licences/DearImGui-MIT.txt"; cp "$p/python/LICENSE" "$in/licences/Python.txt"; cp /src/upstream/THIRD_PARTY.md "$in/licences/DLSSNR-RDNA3-THIRD_PARTY.md"
printf '[Desktop Entry]\nType=Application\nName=Everlit\nComment=Neural lighting for games: on everywhere, and per game\nExec=everlit\nIcon=everlit\nCategories=Game;Settings;\nStartupWMClass=everlit\n' > "$a/everlit.desktop"
printf '#!/bin/sh\nexec "$(dirname "$(readlink -f "$0")")/usr/bin/everlit" "$@"\n' > "$a/AppRun"; chmod 755 "$a/AppRun"; chmod -R u+w,go+rX "$a"
f=$out/Everlit-$v-x86_64.AppImage
mksquashfs "$a" /work/fs.sqfs -root-owned -noappend -comp zstd -Xcompression-level 19 -b 512K -quiet -no-progress
cat /opt/runtime /work/fs.sqfs > "$f"; chmod 755 "$f"; (cd "$out" && sha256sum "$(basename "$f")" > SHA256SUMS); ls -la "$out"
# nothing asks for a newer system than the one built on, and nothing names the machine it was built on
worst=$(find "$a" -type f \( -name '*.so*' -o -perm -100 \) -exec sh -c 'objdump -T "$1" 2>/dev/null' _ {} \; | grep -oE 'GLIBC_[0-9.]+' | sort -Vu | tail -1); echo "newest glibc asked for: $worst"; [ "$(printf '%s\nGLIBC_2.35\n' "$worst" | sort -V | tail -1)" = GLIBC_2.35 ]
if find "$a" -iname '*nvngx*' -o -name 'CC_*.bin' | grep .; then echo 'NVIDIA files in the package' >&2; exit 1; fi
