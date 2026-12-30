#!/usr/bin/env bash
# The AppImage of the last build.sh, tried from the first start to its removal:  tools/release/check.sh /path/to/nvngx_dlssnr.dll [one of: fresh faults full stopped fedora ubuntu]
# Here, in home folders of their own (your install is not touched), and on Fedora and Ubuntu in containers without a card. The game tests must not run beside it.
set -euo pipefail
only=${2:-}; cd -- "$(dirname -- "$0")/../.."; dll=$(realpath "$1"); R=$PWD/build/release; app=$(realpath "$R/last")/parts; T=$(mktemp -d "$R/check.XXXXXX"); bad=0
for s in fedora ubuntu; do podman image exists everlit-on-$s || podman build -q -t everlit-on-$s -f tools/release/systems/$s tools/release/systems; done
ninja -C build setup_test > /dev/null; t=build/setup_test; P=$app/AppDir/usr/lib/everlit
for c in fresh faults full stopped fedora ubuntu; do mkdir -p "$T/$c"; done
on() { podman run --rm --userns=keep-id --network=none -v "$app/AppDir:/app:ro" -v "$app/test:/test:ro" -v "$T/$1:/h" -v "$dll:/dll:ro" -e QT_QPA_PLATFORM=offscreen everlit-on-$1 sh -c '
  /test/setup_test /app/usr/lib/everlit /dll /h nocard && HOME=/h EVERLIT=1 vulkaninfo --summary 2>/dev/null | grep -i everlit || exit 1
  for f in /app/usr/bin/everlit /app/usr/plugins/platforms/*.so; do ldd $f | grep "not found" && exit 1; done; grep ^PRETTY /etc/os-release; ldd --version | head -1'; }
one() { local n=$1; shift; [[ -z $only || $only == "$n" ]] || return 0; if "$@" > "$T/$n.txt" 2>&1; then echo "ok    $n"; else echo "WRONG $n"; tail -n 12 "$T/$n.txt"; return 1; fi; }
one fresh $t "$P" "$dll" "$T/fresh" fresh & a=$!; one fedora on fedora & b=$!; one ubuntu on ubuntu & c=$!; for p in $a $b $c; do wait $p || bad=1; done
one faults $t "$P" "$dll" "$T/faults" faults & a=$!; one stopped $t "$P" "$dll" "$T/stopped" stopped & b=$!
one full unshare -Urm sh -c "mount -t tmpfs -o size=2500M none '$T/full' && $t '$P' '$dll' '$T/full' full" & c=$!; for p in $a $b $c; do wait $p || bad=1; done
echo "$T"; exit $bad
