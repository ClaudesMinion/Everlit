<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/everlit-logo.svg">
  <img src="docs/images/everlit-logo-light.svg" alt="Everlit" height="72">
</picture>

# Everlit

*Neural lighting on every frame.*

Formerly linux-amdnr-rdna3: `AMDNR=1` and old settings keep working.

Native Linux neural rendering for AMD's RDNA 3.5 graphics. It runs NVIDIA's DLSS Neural Rendering network
on a **Radeon 8060S** (Strix Halo, `gfx1151`) with Mesa's RADV driver, as a Vulkan layer. One switch in
its desktop app turns it on in every Steam and Proton game. It has its own in-game menu, supports HDR, and uses no Windows code at run time.

![The same frame with NR off and on](docs/images/before-after.jpg)

*The Witcher 3, a 1920×1080 capture enlarged to 2560×1600. Right: this project at its default settings.*

![Red Dead Redemption with NR off and on](docs/images/rdr.jpg)

*Red Dead Redemption, Cinematic style.*

![Assassin's Creed Black Flag Resynced with NR off and on](docs/images/black-flag.jpg)

*Assassin's Creed Black Flag Resynced, Standard style.*

![Gears of War: E-Day with NR off and on](docs/images/gears.jpg)

*Gears of War: E-Day, Standard style. Dark games with modern lighting change much less: a little more contrast on skin and metal.*

*These three are the owner's own screenshots at 2560×1600, NR off, run through this project at Performance the way it works in HDR10, then shown here in SDR.
Cut out at full size.*

## New: a second network, Full

![NR off, Efficient and Full in Red Dead Redemption, Gears of War: E-Day and Black Flag Resynced](docs/images/two-networks.jpg)

*Red Dead Redemption, Gears of War: E-Day and Assassin's Creed Black Flag Resynced, the owner's own screenshots. Both networks at Native, Standard style, 100 % strength,
run in HDR10 and shown here in SDR. Cut out at full size.*

**Everlit can now run NVIDIA's larger network too.** Each game can be set to **Full** in the desktop app; **Efficient**, the network Everlit has always used, stays the default.

- **A stronger look:** Full opens up dark places and changes skin and light more. In six test pictures its change was 1.2 to 1.7 times Efficient's. It is another look, not a sharper
  one, and it can mute a game's coloured lights
- **For about 1.7 times the GPU time:** 10.7 ms a frame at Balanced and 6.4 ms at Performance (2560×1600, 1/2 per frame), where Efficient takes 6.5 and 3.6 ms
- **Tuned for the 8060S as well:** 9 to 12 % faster than its original kernels, and the picture is the same to the last bit
- **Working sizes of its own**, chosen from more than 200 that were tried
- **Nothing changes with Efficient:** the same picture to the last bit, in the same time and memory

How to choose it, and both networks' times at every quality: [Two networks](#two-networks-efficient-and-full).

## Custom 8060S RDNA 3.5 NR kernels

**Everlit runs the network on custom GPU kernels, tuned for the Radeon 8060S.** They are based on
[DLSSNR-RDNA3](https://github.com/saaaaaaaaaaaaaaaaaas/DLSSNR-RDNA3) by mochizuki0323, whose shaders are the foundation of this project. (Kernels here are the
programs the GPU runs, nothing to do with the Linux kernel.)

**Efficient is 6 to 9 % faster with them, and the picture is the same to the last bit.** Every value the network makes was compared, layer by layer, at three sizes, and the finished
picture at six.

| Kernel | Before | Now | |
|---|---|---|---|
| ViT: query, key and value | 0.463 ms | 0.204 ms | **−56 %** |
| Swin, 64 channels, down | 0.864 ms | 0.680 ms | **−21 %** |
| Swin, 64 channels, up | 0.649 ms | 0.552 ms | −15 % |
| Swin, 256 channels, up | 0.548 ms | 0.473 ms | −14 % |
| Swin, 128 channels, down | 0.613 ms | 0.532 ms | −13 % |
| Swin, 256 channels, down | 0.477 ms | 0.431 ms | −10 % |
| Swin, 128 channels, up | 0.515 ms | 0.473 ms | −8 % |

*Each kernel by itself at 1344×832. Kernels overlap when the network runs, so the whole gains less than they do.*

What held them back was memory: each needed more registers than the GPU has and kept writing the rest out and reading it back, up to 393 of them. The rewritten
attention uses each result at once instead of holding it. What was tried, kept and thrown away is in [`docs/GATES.md`](docs/GATES.md).

Also added lately:

- **Less work around the network:** Everlit works straight on the game's own picture instead of copying it in and out, 0.2 ms a frame less in HDR10
- **Performance looks closer to Native:** 896×560 instead of 832×528 on screens around 2560 wide, for 0.14 ms
- **Right colours in HDR games** that had come out grey and dull
- **A desktop app**, with one switch for every Steam and Proton game
- **LSFG 4.0**, **Sharpen**, five quality levels, and Edge guard and Game motion from the game's own data
- **1/3 and 1/4 per frame in every game**, with its motion data or without
- **Grain and Subject at about half their old cost** or less, with the same picture; Protect HUD is a little faster too

> **You need your own copy of NVIDIA's `nvngx_dlssnr.dll`, version 310.9.16.** It comes with games that use DLSS
> Neural Rendering (Metro 2033 Redux has it). Setup reads the network's weights out of it once; the DLL is never
> run and not needed afterwards. Neither the DLL nor any weights are in this repository, and please don't add them.

> **Tested on one machine only:** Legion 7 15ASH11, Ryzen AI Max+ 388 / Radeon 8060S, CachyOS, Mesa 26.3.2 and 26.3.3,
> KDE Plasma on Wayland. Other RDNA 3 and 3.5 cards may work but are untested. Not affiliated with or endorsed by NVIDIA or AMD.

## What it does

- Runs on the finished picture of a Vulkan game, or a DirectX game through Proton (DXVK, VKD3D-Proton).
- Works out its own resolution from the game's, at any shape. Tested at 16:10 (1920×1200, 2560×1600) and 16:9 (1920×1080, 2560×1440).
- SDR, HDR10 and scRGB. HDR is recognised by itself, also under Proton. **Auto HDR** shows SDR games in HDR10, as bright as KDE's display settings say.
- Two networks: **Efficient**, and the stronger **Full** for games with frame rate to spare.
- The look is yours: three styles, and sliders for light, scenery detail, skin detail and colour.
- **Protect HUD** can keep the game's own map, text and bars as they were drawn.
- Settings are saved per game.

![The in-game menu](docs/images/menu.png)

| Setting | What it is for |
|---|---|
| **Quality** | The size the network works at: Native, Quality, Balanced, Performance, Ultra Performance. Ultra Performance is clearly weaker, for when time matters most |
| **Per frame** | How much of the network runs each frame: All, 1/2, 1/3 or 1/4. Its light is carried along with the motion in between. 1/2 nearly halves the cost; 1/3 and 1/4 take a little more off, and their light follows a little later. 1/3 is best from about 60 fps, 1/4 from about 120. Both can always be chosen, but look best with the game's motion data (see Game data): without it the motion is estimated from the picture, and moving edges suffer more. What you choose stays, at any frame rate |
| **Foveated** | Works a little coarser towards the edges of the screen, at full detail in the middle. For Native, and for Quality and Balanced on screens that are neither around 2560 nor 1920 wide; greyed where it has no effect |
| **Steady lighting** | Keeps the network's light from flickering, on still and moving surfaces |
| **Protect HUD** | Off by default. Keeps the game's own map, text and bars: it finds what stands still in the corners and along the top and bottom while you move. About 0.3 ms at 2560×1600. Text over a sky that does not move at all is missed, and the middle of the screen is never protected |
| **Compare** | A line across the screen: the game's own picture on its left |
| **Grain** | On the Advanced page, off by default. Fine grain over the network's change; it can hide flicker at the small sizes. The game's own text and map stay free of it. About 0.3 ms at 2560×1600 |
| **Highlights** | On the Advanced page, off by default. Bright lights keep the game's own colour, where the network makes them paler |

**A new game starts with NR off.** Turn it on with Delete or in the menu; the choice is kept for that game. The other settings
start at Performance, 100 % strength, with Per frame at 1/2, and Foveated and Steady lighting on. While NR is off the network isn't loaded.

### Look: styles and sliders

![The Witcher 3 with NR off and in the three styles](docs/images/styles-witcher.jpg)

![Tomb Raider with NR off and in the three styles](docs/images/styles-tomb-raider.jpg)

*The Witcher 3 and Tomb Raider, 1920×1080 captures at Performance. Natural with both details at 60 %, as it starts.*

<img src="docs/images/menu-look.png" alt="The Look page" width="430">

| Setting | What it is for |
|---|---|
| **Style** | **Standard**: the network's own look, and the default. **Natural**: softer contrast, sunlit places darker. **Cinematic**: muted colours, a little softer |
| **Strength** | How much of the network's change is shown. Does not change the cost |
| **Light** | How strongly the network relights the picture, 0 to 200 % |
| **Scenery detail** | Its fine texture on everything but skin, 0 to 100 %. Lower is steadier in motion: 50 % about halves the flicker, and faces keep theirs |
| **Skin detail** | The same for faces, arms and hands, which the network finds by itself |
| **Colour** | 0 % keeps the game's own colours and takes only light and detail |
| **Sharpen** | Off by default, 0 to 30 %. Sharpens only what the network adds; the game's own picture stays as it is. Fine texture shimmers a little more in motion, 21 to 23 % at the top |

![Light at 0 and 200 %, Scenery detail, Skin detail and Colour at 0 %](docs/images/look-sliders.jpg)

*Standard, with one slider moved in each picture.*

Everything starts at the network's own values. None of it costs time that could be measured, except the two graded styles: 0.2 ms at most
with the whole network in one frame.

Natural flickers a quarter more than Standard at full detail, so choosing it sets both details to 60 %, unless you have set your own. That makes it
as steady as Standard. Both at 100 % give NVIDIA's Natural.

Compared with pictures from NVIDIA's DLL on an RTX 5090, one Witcher 3 still at 1920×1080, as the share of its change that is reproduced:

| | Native | Performance |
|---|---|---|
| Standard | 96 % | 84 % |
| Natural, details at 100 % | 96 % | 83 % |
| Natural, details at 60 % | 90 % | |
| Cinematic | 97 % | 84 % |

The reference is a JPEG; its compression noise, measured on the same file's unprocessed picture, is taken off.

In HDR, Natural's grade would leave strong colours dull, so that part of it is given back. Pure green stays darker than with Standard.

### Game data (optional, still being tried)

With `EVERLIT_GAME_DATA=1` next to `EVERLIT=1`, Everlit looks for two images games make for themselves: how far away everything is, and how it moves.
Where it finds them, an **Advanced** button appears on the Look page:

- **Edge guard** (off by default) fills places that have just come into view with light from things equally far away. It helps little
- **Game motion** carries the light along with the game's own motion instead of a measured one
- **Sky**, **Distance** and **Subject** (all neutral by default) take some of the change back in the sky or far away, or add to it on what is closest. Subject takes about 0.5 ms at 2560×1600, the others about 0.2 ms

They work from 1/2 per frame on. Game motion does most and costs about 0.2 ms, Edge guard about 0.1 ms. Not every game has images it can use; "No game data" then stands in the button's place, and everything else works as usual.

#### Game data file

Finding the images takes play time, and in some games they are never found. A game with FSR 3.1 or later, or XeSS, under Direct3D 12 can hand them over directly. Its page in the
desktop app then has the switch **Game data file**, off by default:

- On, it puts one file of ours in the game's folder, under the name of the game's own FSR or XeSS file. The original stays beside it as `<name>.everlit-original.dll` and does all the work as before; ours only notes which images it was given
- Turn FSR or XeSS on in the game, and restart it
- Off, the original goes back and the folder is as it was. If an update has replaced the file since, the game's new one stays
- Not offered in games with anti-cheat. Don't use it in online games either way

It has to be built in: add `-DEVERLIT_GAME_FILE=ON` to the `cmake` call (it needs `mingw-w64`) and run `tools/install_layer.sh` again. So far it is tested with a small program of our own and with AMD's and Intel's real files, not yet in a game.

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

GPU time per frame at 2560×1600, SDR, other settings at their defaults, measured when Performance was still 832×528:

| Passes | | With Performance on |
|---|---|---|
| 1 | 3.3 ms | |
| 2 | 5.1 ms | 4.8 ms |
| 3 | 7.0 ms | 6.3 ms |

Every pass shimmers a little more in motion and makes pure green darker.

## Speed

GPU time per frame at 2560×1600 on the 8060S, everything Everlit does included:

| Quality | HDR10, All | HDR10, 1/2 | HDR10, 1/3 | SDR, All | SDR, 1/2 | SDR, 1/3 |
|---|---|---|---|---|---|---|
| Native, Foveated | 28.6 ms | 17.0 ms | 13.8 ms | 28.4 ms | 16.5 ms | 13.5 ms |
| Quality (1472×1040) | 14.9 ms | 8.7 ms | 7.5 ms | 14.8 ms | 8.4 ms | 7.3 ms |
| Balanced (1344×832) | 11.4 ms | 6.6 ms | 5.6 ms | 11.0 ms | 6.3 ms | 5.4 ms |
| Performance (896×560) | 6.2 ms | **3.7 ms** | 3.1 ms | 6.0 ms | **3.5 ms** | 3.0 ms |
| Ultra Performance (640×384) | 4.2 ms | 2.6 ms | 2.1 ms | 4.0 ms | 2.4 ms | 1.9 ms |

Native with Foveated off takes 21.1 ms in HDR10 at 1/2.

1/3 and 1/4 work in every game. They look best with the game's motion data, which is off unless you start the game with `EVERLIT_GAME_DATA=1`.

Bold: the default settings. A still test picture on mains power; a game that fills the GPU itself can make them longer.

At 1920×1200, which has sizes of its own, and how much of Native's change they reproduce in HDR10 (the 23 pictures described below, made smaller):

| Quality | HDR10, All | HDR10, 1/2 | HDR10, 1/3 | SDR, All | SDR, 1/2 | Red Dead Redemption | Gears of War: E-Day | Black Flag Resynced |
|---|---|---|---|---|---|---|---|---|
| Native, Foveated | 19.1 ms | 11.0 ms | 8.1 ms | 19.4 ms | 11.3 ms | 93 % | 88 % | 90 % |
| Quality (1344×896) | 11.4 ms | 6.4 ms | 4.7 ms | 11.4 ms | 6.6 ms | 87 % | 81 % | 82 % |
| Balanced (1152×816) | 9.3 ms | 5.3 ms | 3.9 ms | 9.4 ms | 5.3 ms | 83 % | 77 % | 79 % |
| Performance (960×576) | 6.0 ms | **3.4 ms** | 2.6 ms | 6.0 ms | **3.4 ms** | 73 % | 69 % | 71 % |
| Ultra Performance (640×384) | 3.8 ms | 2.2 ms | 1.7 ms | 3.7 ms | 2.1 ms | 56 % | 44 % | 57 % |

How much of Native's change each size reproduces in 23 still pictures from three games at 2560×1600, SDR, Standard style, with the whole network run every frame:

| Quality | Red Dead Redemption (10) | Gears of War: E-Day (5) | Black Flag Resynced (8) |
|---|---|---|---|
| Native, Foveated | 89 % | 84 % | 87 % |
| Quality | 85 % | 80 % | 84 % |
| Balanced | 78 % | 76 % | 79 % |
| Performance (the default) | 64 % | 59 % | 68 % |
| Ultra Performance | 51 % | 32 % | 57 % |

Native is not 100 % because Foveated is on.

The match counts only the change NR makes. The whole picture is much closer. Four scenes against Native without Foveated, colour difference
as CIE76 (about 2.3 is just noticeable side by side):

| | Mean difference | Pixels over 2.3 | Pixels over 5 |
|---|---|---|---|
| NR off | 2.8 | 42 % | 15 % |
| Quality | 1.1 | 8 % | 0.4 % |
| Balanced | 1.1 | 10 % | 0.7 % |
| Performance (then 832×528) | 1.5 | 17 % | 1.8 % |
| Ultra Performance | 1.8 | 24 % | 3.8 % |

What 1/2 gives up in play, measured with an earlier version at 1088×672 in one scene (walking past a wall in Red Dead Redemption) against Native running every
frame without smoothing: fine detail in the whole picture is about 98 %, where the game with NR off has 86 %. Of the lasting
fine detail the network itself adds, about half is kept, and its overall change of light and colour matches Native 81 %.
In motion that is hard to see; in still screenshots it can be noticed.

## What you need

- An RDNA 3.5 GPU with RADV (Mesa 26.3 is what was tested) and `VK_KHR_cooperative_matrix`
- `nvngx_dlssnr.dll` 310.9.16, from your own game
- Build tools. On Arch or CachyOS:

```bash
sudo pacman -S --needed git curl base-devel cmake ninja glslang vulkan-headers vulkan-icd-loader wayland wayland-protocols libxcb glfw python python-numpy qt6-base qt6-svg   # the last two: the desktop app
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

To remove the layer: first **Remove all** on the app's General page, if you have placed a Game data file in any game, then `tools/install_layer.sh --remove`. Weights and shaders stay in `~/.local/share/everlit`, settings in `~/.config/everlit`.

To update: close your games, then `git pull` and run `tools/setup.sh` with the DLL again. When the kernels have changed, as in this update, it compiles the shaders again and adds what is new, such as the Full network,
and the first start afterwards takes about a minute to show NR.

Coming from linux-amdnr-rdna3: run `tools/install_layer.sh` with no game open. It takes the old layer out and moves its settings, shaders and weights.

## Use

Open **Everlit** from the application menu and turn on **On in every Steam and Proton game**. Start a game and press **Delete** to turn NR on.

A game appears in the app's list once it has run with Everlit, the last played first. Each has a switch of its own, and a click on its name
opens its settings, the same as in the in-game menu. They apply from the game's next start. Programs that are neither Steam's nor Proton's, such as native
games from elsewhere, are added by their file name.

### Two networks: Efficient and Full

NVIDIA's file holds a second, larger network. In a game's settings in the desktop app, the last row under Picture is **Network**: **Efficient**, the default
and what everything else on this page is about, or **Full**.

<img src="docs/images/app-network.png" alt="A game's settings in the desktop app, with Network set to Full" width="620">

**Full is a stronger look, not a sharper Efficient.** It changes light, skin and dark places more, for about 1.7 times the GPU time, and it is no closer to what
Efficient aims at. It is for pictures, or for games with a lot of frame rate to spare. The in-game menu does not offer it, only names it while it runs. The choice
is read when the game starts; the first start with Full takes some seconds longer to show NR.

GPU time a frame on the Radeon 8060S, HDR10. Match: how much of **its own** Native's change a size keeps, in 23 still pictures from three games, so the two
networks' percentages can't be compared with each other.

| 2560×1600 | Efficient, All | 1/2 | 1/3 | 1/4 | Match | Full, All | 1/2 | 1/3 | 1/4 | Match |
|---|---|---|---|---|---|---|---|---|---|---|
| Native, Foveated | 28.7 ms | 16.7 ms | 12.6 ms | 10.2 ms | 86 % | 47.3 ms | 26.3 ms | 19.1 ms | 15.3 ms | 87 % |
| Quality | 15.2 ms | 8.5 ms | 6.4 ms | 5.1 ms | 82 % | 26.0 ms | 14.2 ms | 10.4 ms | 8.0 ms | 81 % |
| Balanced | 11.0 ms | 6.5 ms | 4.7 ms | 3.9 ms | 77 % | 19.7 ms | 10.7 ms | 7.9 ms | 6.0 ms | 74 % |
| Performance | 5.9 ms | 3.6 ms | 2.7 ms | 2.3 ms | 63 % | 11.6 ms | 6.4 ms | 4.7 ms | 3.8 ms | 58 % |
| Ultra Performance | 4.0 ms | 2.5 ms | 2.0 ms | 1.7 ms | 46 % | not offered: too small for it | | | | |

| 1920×1200 | Efficient, All | 1/2 | 1/3 | 1/4 | Match | Full, All | 1/2 | 1/3 | 1/4 | Match |
|---|---|---|---|---|---|---|---|---|---|---|
| Native, Foveated | 18.7 ms | 10.9 ms | 7.9 ms | 6.3 ms | 91 % | 32.4 ms | 17.6 ms | 12.7 ms | 9.9 ms | 92 % |
| Quality | 11.4 ms | 6.4 ms | 4.8 ms | 3.8 ms | 84 % | 19.6 ms | 10.7 ms | 7.5 ms | 6.0 ms | 87 % |
| Balanced | 9.5 ms | 5.3 ms | 3.9 ms | 3.2 ms | 80 % | 17.1 ms | 9.3 ms | 6.6 ms | 5.2 ms | 85 % |
| Performance | 6.0 ms | 3.4 ms | 2.5 ms | 2.1 ms | 71 % | 10.5 ms | 5.8 ms | 4.2 ms | 3.3 ms | 71 % |
| Ultra Performance | 3.9 ms | 2.2 ms | 1.6 ms | 1.4 ms | 54 % | 6.4 ms | 3.6 ms | 2.5 ms | 2.0 ms | 49 % |

Full takes 150 to 360 MB more GPU memory, depending on the size. If its row is greyed, run `tools/setup.sh` again.

### Without the app

It needs Qt 6. Without it, or for one game only:

- **Steam:** launch options `EVERLIT=1 %command%`
- **Faugus, Lutris, Heroic:** the environment variable `EVERLIT` with the value `1`

| Key | |
|---|---|
| Insert | Menu |
| Delete | NR on or off |
| `[` `]` | Menu pages |
| Arrows, Enter | Move and change |

| Controller | |
|---|---|
| Select and Start, held for half a second | Menu (or Select alone: Hotkeys page) |
| LB, RB | Menu pages |
| D-pad or left stick, A | Move and change |
| B | Back, close |

While the menu is open the game gets none of it: not the controller, nor keyboard and mouse under X11 and XWayland. With `PROTON_ENABLE_WAYLAND=1` the game
still hears keyboard and mouse; only the controller is kept from it.

The keys can be changed in the menu. **The very first start takes about a minute to show NR:** the driver compiles the
network's shaders while you see the game's own picture. After that they are kept.

`EVERLIT=0` keeps the layer out of a game, whatever the app says.

### Frame generation (optional)

The **LSFG** page controls [lsfg-vk](https://lsfg-vk.dev). It is not part of this project. **You need two things, and both have to be new enough:**

1. **lsfg-vk 2.1.0 or later**, the Linux part. On Arch and CachyOS: `paru -S lsfg-vk-bin` (from the AUR; CachyOS's own `lsfg-vk` was still 2.0.0 in
   December 2026). Elsewhere: [builds.lsfg-vk.dev](https://builds.lsfg-vk.dev), see its [installation guide](https://lsfg-vk.dev/docs/getting-started/).
   `lsfg-vk-cli healthcheck` shows which version you have.
2. **Lossless Scaling** from Steam, on its `lsfg-vk` beta: Properties, Betas, `lsfg-vk`. Steam updates only this part, never the first.

With lsfg-vk 2.0.0 frame generation still works, but without LSFG 4.0 and with HDR highlights cut off in scRGB games.

Nothing needs linking. Each time a game starts,
NR looks for both and takes over that game's lsfg-vk profile, on or off as you had it. Without a profile it starts off.
Your own lsfg-vk configuration is only read, never changed. In HDR games there is nothing to set: lsfg-vk is told which kind of HDR it gets.

| Setting | What it is for |
|---|---|
| **Model** | LSFG 4.0 is cleaner, 3.1 costs less at 2x. Both work in HDR. Shown with lsfg-vk 2.1.0 or later |
| **Multiplier** | 2x, 3x or 4x: how many frames are shown for each one the game makes |
| **Flow scale**, **Performance** | Lower, or on, costs less GPU time. Performance is for LSFG 3.1 only |

### Auto HDR

The **HDR** page can show an SDR game in HDR. Turn HDR on in the desktop first. It works with NR on or off and with frame generation.

<img src="docs/images/menu-hdr.png" alt="The HDR page" width="430">

| Setting | What it is for |
|---|---|
| **Auto HDR** | Off by default. Brightens the top of the picture and leaves the rest as it was |
| **Automatic** | On by default. Takes the display's peak from the desktop (tested with KDE Plasma) and shows the game's white as bright as other SDR programs. Made to follow when you change the brightness |
| **Peak** | With Automatic off: your display's brightest white, 300 to 2000 nits |
| **Paper white** | With Automatic off: how bright the game's normal white is. In a game with HDR of its own: tells NR the same |

The game needs Wayland: windows on X11 or XWayland are not offered HDR. Under Proton that means `PROTON_ENABLE_WAYLAND=1`. White text in
menus goes to the peak as well; if it is too bright, turn Automatic off and lower Peak. Paper white reads 203 with Automatic on whatever your brightness is:
the desktop shows a signal of 203 nits at its own white. Settings files call these `auto_hdr`, `hdr_brightness_from_desktop`, `peak_nits` and `paper_white`.

### Frame limiter

The **Limiter** page holds the game to a frame rate. It works with NR on or off. With frame generation it counts the game's own frames.

| Setting | What it is for |
|---|---|
| **Frame limit** | Off, 30, 60, 90, 120, or Custom from 20 up to your display's refresh rate |
| **Framerate smoothing** | Holds the game just below the rate it reaches by itself. Fewer stutters and dips; it can't remove all of them |

Smoothing works whether the GPU or the processor limits the game. It lowers the limit after a second of late frames and raises it after five seconds of a
lighter load. When NR is switched or its quality changed it measures again, for about two seconds. Expect it to cost about 2 to 8 % of the frame rate, most in uneven games.

Turning smoothing on sets the frame limit to Off.

## If something is wrong

- **Nothing happens:** NR starts off in a new game, press Delete. Give the first start a minute or two. Then check that the game is 64-bit and uses Vulkan or Proton, and that it is switched on in the app, or `EVERLIT=1` reaches it.
- **Flicker or shimmer:** keep Steady lighting on, then lower Scenery detail on the Look page. Object outlines still flicker a little.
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
- `tools/tune_shaders.py`, `patches/`: the custom 8060S kernels, DLSSNR-RDNA3's shaders rewritten with byte-identical results, and the grade of Natural and Cinematic, which upstream has for RDNA 4 only
- [`docs/GATES.md`](docs/GATES.md): the working log, with every measurement on the way

Tests: `cmake --build build && ctest --test-dir build` (needs the GPU and the weights).

## Credits

The network's engine and shaders are [DLSSNR-RDNA3](https://github.com/saaaaaaaaaaaaaaaaaas/DLSSNR-RDNA3) by mochizuki0323 (MIT), fetched at
`v0.1.1-z1e.5` and patched at build time. The menu is [Dear ImGui](https://github.com/ocornut/imgui) (MIT) with the Roboto font.
See [`THIRD_PARTY.md`](THIRD_PARTY.md). DLSS and the network's weights are NVIDIA's; the game pictures belong to their owners,
CD PROJEKT RED, Crystal Dynamics, Microsoft, Rockstar Games and Ubisoft.

Written with [Claude Code](https://claude.com/claude-code).

## Licence

[GPL-3.0](LICENSE)
