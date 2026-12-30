#!/usr/bin/env bash
# In the container: the layer, the library, the desktop app, the game data files and the tool that makes the weights:  code.sh OUT
set -euo pipefail
cd /src; out=$1; b=/work/build; mkdir -p "$out" /work/pc
printf 'pkgdatadir=/opt/wayland-protocols\nName: wayland-protocols\nDescription: pinned\nVersion: 1.50\n' > /work/pc/wayland-protocols.pc
export PKG_CONFIG_PATH=/work/pc
map="-ffile-prefix-map=/src=. -ffile-prefix-map=/work=."
# libstdc++ inside the layer: it is loaded into other people's programs, which bring their own
cmake -S . -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release -DEVERLIT_GAME_FILE=ON -DGLSLANG=/src/upstream/toolchain/glslang/bin/glslangValidator \
  -DCMAKE_CXX_FLAGS="$map" -DCMAKE_C_FLAGS="$map" -DCMAKE_SHARED_LINKER_FLAGS="-static-libstdc++ -static-libgcc" -DAMDNR_ROOT=/unused > /work/cmake.log
ninja -C "$b" amdnr_layer amdnr_vk everlit everlit-gpu gamefile setup_test > /work/ninja.log || { grep -E 'error|Error' /work/ninja.log | head -30; exit 1; }
CXXFLAGS="$map" LDFLAGS="-static-libstdc++ -static-libgcc -s" bash tools/int4_tool.sh /work/int4
cp "$b/libVkLayer_everlit.so" "$b/everlit" "$b/everlit-gpu" /work/int4/dlssnr-int4-weights "$b/gamefile/amd_fidelityfx.dll" "$b/gamefile/libxess.dll" "$b/layer/everlit_layer.json" "$out/"
cp -L "$b/libamdnr_vk.so.0" "$out/"
mkdir -p "$out/../test"; cp "$b/setup_test" "$out/../test/"; patchelf --set-rpath /app/usr/lib "$out/../test/setup_test"; printf '[Paths]\nPrefix=/app/usr\nPlugins=plugins\n' > "$out/../test/qt.conf"   # for check.sh, not packed
for f in "$out/everlit" "$out/../test/setup_test"; do   # Qt's CMake files name them; the app calls nothing in them, and not every system has libOpenGL
  if nm -D --undefined-only "$f" | grep -qE ' (gl|egl|glX)[A-Z]'; then echo "$f uses OpenGL" >&2; exit 1; fi; patchelf --remove-needed libOpenGL.so.0 --remove-needed libGLX.so.0 "$f"; done
strip --strip-unneeded "$out/libVkLayer_everlit.so" "$out/libamdnr_vk.so.0" "$out/everlit" "$out/everlit-gpu"
