# Building Everlit

For playing, the [AppImage](../README.md#install) is all you need. This is for building it yourself.

## What it takes

- An RDNA 3.5 GPU with RADV (Mesa 26.3 is what was tested) and `VK_KHR_cooperative_matrix`
- `nvngx_dlssnr.dll` 310.9.16, from your own game
- Build tools. On Arch or CachyOS:

```bash
sudo pacman -S --needed git curl base-devel cmake ninja glslang vulkan-headers vulkan-icd-loader wayland wayland-protocols libxcb glfw python python-numpy qt6-base qt6-svg   # the last two: the desktop app
```

## Build and install

```bash
git clone https://github.com/ClaudesMinion/Everlit.git
cd Everlit
tools/setup.sh "/path/to/nvngx_dlssnr.dll"
```

This fetches the pinned sources it builds on, compiles the shaders, makes the weights from your DLL (each file checked
against known checksums) and installs the layer for your user. No root. It downloads about 1 GB and took about 8 minutes here, most of it
downloading. It can be run again; finished steps are skipped.

To remove it: first **Remove all** on the app's General page, if you have placed a Game data file in any game, then `tools/install_layer.sh --remove`. Weights and shaders stay in `~/.local/share/everlit`, settings in `~/.config/everlit`.

To update: close your games, then `git pull` and run `tools/setup.sh` with the DLL again. When the kernels have changed, as in this update, it compiles the shaders again and adds what is new, such as the Full network,
and the first start afterwards takes about a minute to show NR.

Coming from linux-amdnr-rdna3: run `tools/install_layer.sh` with no game open. It takes the old layer out and moves its settings, shaders and weights.

The desktop app is built when Qt 6 is there. For the **Game data file**, add `-DEVERLIT_GAME_FILE=ON` to the `cmake` call (it needs `mingw-w64`) and run `tools/install_layer.sh` again.

## The release

```bash
tools/release/build.sh
```

It needs `podman` and the sources `tools/setup.sh` fetches. Everything is compiled in a container on Ubuntu 22.04 (glibc 2.35) without a network, so that it runs on
other systems; the AppImage and its SHA-256 land in `build/release/out/`. The shaders are the same to the byte as those built here. `tools/release/check.sh DLL` then tries the
AppImage's whole first start, its update and removal in home folders of their own, and in containers of other systems.

## How it works

- `src/core/`: `libamdnr_vk`, the network with everything around it, C interface in [`include/amdnr_vk.h`](../include/amdnr_vk.h)
- `src/layer/`: the Vulkan layer and its menu
- `src/shaders/`: HDR, steady lighting, motion and reuse, foveation
- `tools/tune_shaders.py`, `patches/`: the custom 8060S kernels, DLSSNR-RDNA3's shaders rewritten with byte-identical results, and the grade of Natural and Cinematic, which upstream has for RDNA 4 only
- [`docs/GATES.md`](GATES.md): the working log, with every measurement on the way

Tests: `cmake --build build && ctest --test-dir build` (needs the GPU and the weights).

