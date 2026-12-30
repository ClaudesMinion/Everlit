#!/usr/bin/env bash
# The release, built in a container (podman) on Ubuntu 22.04, from this folder as it stands:  tools/release/build.sh   -> build/release/out/
# The first run makes the container (about 2 GB) and compiles the network's shaders; later ones keep both while they fit.
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")/../.." && pwd); cd "$here"; R=$here/build/release; id=$(bash tools/kernels_id.sh); keep=$R/shaders-$id
[[ -d upstream/toolchain/glslang && -f third_party/imgui/imgui.cpp ]] || { echo "Run tools/setup.sh first: it fetches the sources." >&2; exit 1; }
podman image exists everlit-build && [[ -f $R/image.id && $(<"$R/image.id") == "$(sha256sum < tools/release/Containerfile)" ]] || { podman build -t everlit-build -f tools/release/Containerfile tools/release; mkdir -p "$R"; sha256sum < tools/release/Containerfile > "$R/image.id"; }
mkdir -p "$R"; W=$(mktemp -d "$R/run.XXXXXX"); mkdir -p "$W/src/upstream" "$W/src/third_party" "$W/work/home" "$W/parts"; echo "in $W"
git ls-files -z --cached --others --exclude-standard -- src include tools patches tests CMakeLists.txt LICENSE THIRD_PARTY.md docs/images/everlit.svg | rsync -a --from0 --files-from=- ./ "$W/src/"
rsync -a --exclude /build --exclude .git --exclude /artifacts --exclude '/toolchain/slang*' upstream/ "$W/src/upstream/"; rsync -a --exclude .git third_party/ "$W/src/third_party/"
run() { podman run --rm --userns=keep-id --network=none -v "$W/src:/src" -v "$W/work:/work" -v "$W/parts:/parts" everlit-build bash "$@"; }
run /src/tools/release/code.sh /parts/bin > "$W/code.log" 2>&1 & c=$!
run /src/tools/release/python.sh /parts/python > "$W/python.log" 2>&1 & y=$!
if [[ -d $keep ]]; then cp -r "$keep" "$W/parts/root"; else run /src/tools/release/shaders.sh /parts/root > "$W/shaders.log" 2>&1 || { tail "$W/shaders.log"; exit 1; }; cp -r "$W/parts/root" "$keep"; fi
wait $c || { tail -30 "$W/code.log"; exit 1; }; wait $y || { tail "$W/python.log"; exit 1; }
bash tools/release/kit.sh upstream "$W/parts/bin/dlssnr-int4-weights" "$W/parts/kit"
run /src/tools/release/pack.sh /parts /parts/out
mkdir -p "$R/out"; cp "$W"/parts/out/* "$R/out/"; ln -sfn "$W" "$R/last"; echo "$R/out"
