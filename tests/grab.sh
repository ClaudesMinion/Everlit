#!/bin/bash
# grab.sh <build>: grab_test in an X server of its own that nobody sees (gamescope without a screen). Exit 77 (skipped): no gamescope.
command -v gamescope > /dev/null || exit 77
B=$1; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; mkdir -p "$T/man" "$T/everlit/games"; cp "$B/layer/everlit_layer.json" "$T/man/"; printf 'enabled = true\nnr = false\n' > "$T/everlit/games/layer_test.toml"
head -c $((1280 * 800 * 4)) /dev/zero > "$T/in"
cat > "$T/run" <<R
#!/bin/bash
export EVERLIT=1 EVERLIT_TEST_PAD=1 EVERLIT_X11=1 XDG_CONFIG_HOME="$T" VK_IMPLICIT_LAYER_PATH="$T/man"
"$B/grab_test" "$B/layer_test" "$T/in" "$T" > "$T/log" 2>&1; echo \$? > "$T/exit"
R
chmod +x "$T/run"; env -u WAYLAND_DISPLAY -u DISPLAY timeout 100 gamescope --backend headless -W 1280 -H 800 -- "$T/run" > "$T/gs" 2>&1
cat "$T/log"; [ -f "$T/exit" ] || { tail -5 "$T/gs"; exit 1; }; exit "$(cat "$T/exit")"
