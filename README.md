<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/everlit-logo.svg">
  <img src="docs/images/everlit-logo-light.svg" alt="Everlit" height="72">
</picture>

# Everlit

*Neural lighting on every frame.*

Formerly linux-amdnr-rdna3: `AMDNR=1` and old settings keep working.

Native Linux neural rendering for AMD's RDNA 3.5 graphics. It runs NVIDIA's DLSS Neural Rendering network
on a **Radeon 8060S** (Strix Halo, `gfx1151`) with Mesa's RADV driver, as a Vulkan layer that works in games with
one environment variable: `EVERLIT=1`. It has its own in-game menu, supports HDR, and uses no Windows code at run time.

![The same frame with NR off and on](docs/images/before-after.jpg)

*The Witcher 3, a 1920×1080 capture enlarged to 2560×1600. Right: this project at its default settings.*

![Gears of War: E-Day with NR off and on](docs/images/gears.jpg)

*Gears of War: E-Day, a frame from an HDR screen recording, shown and processed here in SDR with Fast. Games with modern lighting change much
less: a little more contrast on metal and in the shadows. Faces, daylight and older games show NR best.*

> **You need your own copy of NVIDIA's `nvngx_dlssnr.dll`, version 310.9.16.** It comes with games that use DLSS
> Neural Rendering (Metro 2033 Redux has it). Setup reads the network's weights out of it once; the DLL is never
> run and not needed afterwards. Neither the DLL nor any weights are in this repository, and please don't add them.

> **Tested on one machine only:** Legion 7 15ASH11, Ryzen AI Max+ 388 / Radeon 8060S, CachyOS, Mesa 26.3.2 and 26.3.3,
> KDE Plasma on Wayland. Other RDNA 3 and 3.5 cards may work but are untested. Not affiliated with or endorsed by NVIDIA or AMD.

## What it does

- Runs on the finished picture of a Vulkan game, or a DirectX game through Proton (DXVK, VKD3D-Proton).
- Works out its own resolution from the game's, at any shape. Tested at 16:10 (1920×1200, 2560×1600) and 16:9 (1920×1080, 2560×1440).
- SDR, HDR10 and scRGB. HDR is recognised by itself, also under Proton. **Auto HDR** shows SDR games in HDR10.
- Settings are saved per game.

![The in-game menu](docs/images/menu.png)

| Setting | What it is for |
|---|---|
| **Quality** | The size the network works at: Fastest, Faster, Fast, Balanced, High, Native. Fastest is clearly weaker, for when time matters most |
| **Strength** | How much of the network's change is shown. Does not change the cost |
| **Per frame** | How much of the network runs each frame: All, 1/2 or 1/3. Its light is carried along with the motion in between. 1/2 nearly halves the cost; 1/3 takes a little more off, and its light follows the game a frame later still |
| **Foveated** | Works a little coarser towards the edges of the screen, at full detail in the middle. No effect on Fastest and Faster, nor on Balanced and High on screens around 2560 wide |
| **Steady lighting** | Keeps the network's light from flickering, on still and moving surfaces |
| **Compare** | A line across the screen: the game's own picture on its left |

**A new game starts with NR off.** Turn it on with Delete or in the menu; the choice is kept for that game. The other settings
start at Faster, 100 % strength, with Per frame at 1/2, and Foveated and Steady lighting on. While NR is off the network isn't loaded.

### Multi-pass, for games with time to spare

![NR off, 1, 2 and 3 passes](docs/images/multi-pass.jpg)

On the **Multi-Pass** page the network can run two or three times, each time on its own answer: stronger skin texture, hair, light and
shadow. It is meant for older games. The default is always 1 pass.

| Setting | What it is for |
|---|---|
| **Passes** | 1, 2 or 3 |
| **Performance** | Runs the further passes at about half the pixels, whatever the quality. A little of what they add is lost |
| **Strength** | How much of what they add is shown, 80 % by default. Does not change the cost |
| **Keep colours** | Takes only light, shadow and texture from the further passes. Off, they wash warm light out |

GPU time per frame at 2560×1600, SDR, other settings at their defaults:

| Passes | | With Performance on |
|---|---|---|
| 1 | 3.3 ms | |
| 2 | 5.1 ms | 4.8 ms |
| 3 | 7.0 ms | 6.3 ms |

Every pass shimmers a little more in motion and makes pure green darker.

## Speed

GPU time per frame at 2560×1600, SDR, on the 8060S, with Foveated on (the default) and off:

| Quality | All | 1/2 | 1/3 | All, Foveated off | 1/2, Foveated off | 1/3, Foveated off |
|---|---|---|---|---|---|---|
| Fastest (640×384) | 4.0 ms | 2.5 ms | 2.1 ms | same | same | same |
| Faster (832×528) | 5.6 ms | **3.3 ms** | 2.9 ms | same | same | same |
| Fast | 8.1 ms | 4.8 ms | 4.3 ms | 10.9 ms | 6.2 ms | 5.4 ms |
| Balanced (1344×832) | 11.3 ms | 6.5 ms | 5.8 ms | same | same | same |
| High (1472×1040) | 15.5 ms | 8.8 ms | 8.0 ms | same | same | same |
| Native | 28.5 ms | 17.7 ms | 16.0 ms | 38.4 ms | 22.2 ms | 20.2 ms |

Bold: the default settings. At 1920×1200 they take 3.0 ms (All 5.3 ms, 1/3 2.6 ms). A still test picture on mains power; a game that
fills the GPU itself can make them longer.

How much of Native's change each size reproduces in still pictures at 2560×1600, with the whole network run every frame. The first figure is
for the 16 pictures the sizes were chosen with, the second for 16 others:

| Quality | Match with Native |
|---|---|
| Fast, Foveated | 59 / 71 % |
| Fast | 72 / 81 % |

Fastest, Faster, Balanced and High came later and were chosen on other pictures, mostly GTA 6, which are harder. All figures here are from those:

| Quality (Foveated on) | Match with Native | Match with Fast |
|---|---|---|
| Fastest | 47 / 29 % | 72 / 66 % |
| Faster (the default) | 63 / 51 % | 84 / 80 % |
| Fast | 62 / 51 % | 95 / 95 % |
| Balanced | 81 / 72 % | 86 / 83 % |
| High | 84 / 78 % | 84 / 81 % |
| Native | 90 / 87 % | 78 / 74 % |

Native is not 100 % because Foveated is on. Fast is compared with an earlier choice of its size, so it is not 100 % either.

The match counts only the change NR makes. The whole picture is much closer. Four scenes against Native without Foveated, colour difference
as CIE76 (about 2.3 is just noticeable side by side):

| | Mean difference | Pixels over 2.3 | Pixels over 5 |
|---|---|---|---|
| NR off | 2.8 | 42 % | 15 % |
| Fastest | 1.8 | 24 % | 3.8 % |
| Faster | 1.5 | 17 % | 1.8 % |
| Fast | 1.4 | 18 % | 1.8 % |
| Balanced | 1.1 | 10 % | 0.7 % |
| High | 1.1 | 8 % | 0.4 % |

What Fast at 1/2 gives up in play, measured with an earlier version in one scene (walking past a wall in Red Dead Redemption) against Native running every
frame without smoothing: fine detail in the whole picture is about 98 %, where the game with NR off has 86 %. Of the lasting
fine detail the network itself adds, about half is kept, and its overall change of light and colour matches Native 81 %.
In motion that is hard to see; in still screenshots it can be noticed.

## What you need

- An RDNA 3.5 GPU with RADV (Mesa 26.3 is what was tested) and `VK_KHR_cooperative_matrix`
- `nvngx_dlssnr.dll` 310.9.16, from your own game
- Build tools. On Arch or CachyOS:

```bash
sudo pacman -S --needed git curl base-devel cmake ninja glslang vulkan-headers vulkan-icd-loader wayland wayland-protocols libxcb glfw python python-numpy
```

## Install

```bash
git clone https://github.com/ClaudesMinion/Everlit.git
cd Everlit
tools/setup.sh "/path/to/nvngx_dlssnr.dll"
```

This fetches the pinned sources it builds on, compiles the shaders, makes the weights from your DLL (each file checked
against known checksums) and installs the layer for your user. No root. It downloads about 1 GB and took about 8 minutes here, most of it
downloading. It can be run again; finished steps are skipped.

To remove the layer: `tools/install_layer.sh --remove`. Weights and shaders stay in `~/.local/share/everlit`, settings in `~/.config/everlit`.

Coming from linux-amdnr-rdna3: run `tools/install_layer.sh` with no game open. It takes the old layer out and moves its settings, shaders and weights.

## Use

Add `EVERLIT=1` to the game, start it, and press **Delete** to turn NR on:

- **Steam:** launch options `EVERLIT=1 %command%`
- **Faugus, Lutris, Heroic:** the environment variable `EVERLIT` with the value `1`

| Key | |
|---|---|
| Insert | Menu |
| Delete | NR on or off |
| `[` `]` | Menu pages |
| Arrows, Enter | Move and change |

The keys can be changed in the menu. **The very first start takes about a minute to show NR:** the driver compiles the
network's shaders while you see the game's own picture. After that they are kept.

`EVERLIT=0` keeps the layer out of a game.

### Frame generation (optional)

The **LSFG** page controls [lsfg-vk](https://github.com/PancakeTAS/lsfg-vk) 2. It is not part of this project: install it
yourself, together with Lossless Scaling from Steam, before or after this. Nothing needs linking. Each time a game starts,
NR looks for both and takes over that game's lsfg-vk profile, on or off as you had it. Without a profile it starts off.
Your own lsfg-vk configuration is only read, never changed.

| Setting | What it is for |
|---|---|
| **Multiplier** | 2x, 3x or 4x: how many frames are shown for each one the game makes. **Auto** chooses between them while you play |
| **Target** | With Auto: how many frames per second to show, up to your display's refresh rate. Starts just below it |
| **Flow scale**, **Performance** | Lower, or on, costs less GPU time |

Auto holds the game to the target divided by the multiplier, so real and generated frames come evenly. It goes up a step when the game can't
keep up and down again when there is time to spare, at most every four seconds. If 4x isn't enough either, fewer frames than the target are shown.
On a busy GPU a change can take one longer frame (49 ms in a test).

### Auto HDR

The **HDR** page can show an SDR game in HDR. Turn HDR on in the desktop first. It works with NR on or off and with frame generation.

| Setting | What it is for |
|---|---|
| **Auto HDR** | Off by default. Brightens the top of the picture and leaves the rest as it was |
| **Peak** | Your display's brightest white, 300 to 2000 nits |
| **Paper white** | How bright the game's normal white is. In a game with HDR of its own: tells NR the same |

The game needs Wayland: windows on X11 or XWayland are not offered HDR. Under Proton that means `PROTON_ENABLE_WAYLAND=1`. White text in
menus goes to the peak as well; lower Peak if it is too bright. Settings files call these `auto_hdr`, `peak_nits` and `paper_white`.

### Frame limiter

The **Limiter** page holds the game to a frame rate. It works with NR on or off. With frame generation it counts the game's own frames.

| Setting | What it is for |
|---|---|
| **Frame limit** | Off, 30, 60, 90, 120, or Custom from 20 up to your display's refresh rate |
| **Framerate smoothing** | Holds the game just below the rate it reaches by itself. Fewer stutters and dips; it can't remove all of them |

Smoothing works whether the GPU or the processor limits the game. It lowers the limit after a second of late frames and raises it after five seconds of a
lighter load. When NR is switched or its quality changed it measures again, for about two seconds. Expect it to cost about 2 to 8 % of the frame rate, most in uneven games.

Turning smoothing on sets the frame limit to Off. Auto on the LSFG page takes the place of both.

## If something is wrong

- **Nothing happens:** NR starts off in a new game, press Delete. Give the first start a minute or two. Then check that the game is 64-bit and uses Vulkan or Proton, and that `EVERLIT=1` reaches it.
- **Flicker or shimmer:** keep Steady lighting on. Object outlines still flicker a little.
- **Muzzle flashes and other very short lights:** on 1/2 and 1/3 the flash itself can show slightly wrong colours, because it is gone before
  the network has answered. All avoids most of it.
- **The frame rate slides down while the GPU is mostly idle:** try turning the game's AMD Anti-Lag 2 off. That cured it in one game (Longshot).
- **The GPU stalls:** the network's waits are limited to about 13 ms and NR turns itself off if one runs out, so a driver
  reset should not happen. If one does, please open an issue with the game's log and `journalctl -k -b`.
- **Anti-cheat:** don't use this in online games. It is a layer inside the game and may be taken for a cheat.

## How it works

- `src/core/`: `libamdnr_vk`, the network with everything around it, C interface in [`include/amdnr_vk.h`](include/amdnr_vk.h)
- `src/layer/`: the Vulkan layer and its menu
- `src/shaders/`: HDR, steady lighting, motion and reuse, foveation
- `tools/tune_shaders.py`, `patches/`: the network's shaders rewritten for the 8060S, with byte-identical results
- [`docs/GATES.md`](docs/GATES.md): the working log, with every measurement on the way

Tests: `cmake --build build && ctest --test-dir build` (needs the GPU and the weights).

## Credits

The network's engine and shaders are [DLSSNR-RDNA3](https://github.com/saaaaaaaaaaaaaaaaaas/DLSSNR-RDNA3) by mochizuki0323 (MIT), fetched at
`v0.1.1-z1e.5` and patched at build time. The menu is [Dear ImGui](https://github.com/ocornut/imgui) (MIT) with the Roboto font.
See [`THIRD_PARTY.md`](THIRD_PARTY.md). DLSS and the network's weights are NVIDIA's; the game pictures belong to their owners,
CD PROJEKT RED and Microsoft.

Written with [Claude Code](https://claude.com/claude-code).

## Licence

[GPL-3.0](LICENSE)
