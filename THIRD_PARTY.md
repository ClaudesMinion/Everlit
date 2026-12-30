# Third-party components

Nothing below is stored here except where it says so; `tools/setup.sh` fetches pinned versions.

| Component | Licence | Used for |
|---|---|---|
| [DLSSNR-RDNA3](https://github.com/saaaaaaaaaaaaaaaaaas/DLSSNR-RDNA3) `v0.1.1-z1e.5` | MIT | The network's engine and shaders. `patches/`, `tests/nr_bench.cpp` and parts of `src/shaders/amdnr_hdr.comp` and `src/core/` derive from it; its notice is below. It has third-party parts of its own, see its `THIRD_PARTY.md` |
| [Dear ImGui](https://github.com/ocornut/imgui) 1.93.1 | MIT | The menu |
| Roboto Medium (from Dear ImGui's tree) | See Dear ImGui's `docs/FONTS.md` | The menu's font |
| [Inter](https://github.com/rsms/inter) | SIL Open Font License 1.1 | The logo's lettering, as outlines |
| [glslang](https://github.com/KhronosGroup/glslang), [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) | BSD-3-Clause and others; Apache-2.0 / MIT | Build only |

The AppImage carries these as well, with their licences in `usr/lib/everlit/licences/`:

| Component | Licence | Used for |
|---|---|---|
| [Qt](https://www.qt.io) 6.8.3, unchanged, as separate libraries | LGPL-3.0 | The desktop app |
| [ICU](https://icu.unicode.org) 73 | Unicode licence | Qt's text |
| libxcb and its helpers, libxkbcommon, libwayland-cursor | MIT | The app's window |
| [Python](https://www.python.org) 3.10, a small part of it, with zlib and Expat | PSF-2.0; zlib; MIT | Making the weights from your own file |
| [AppImage runtime](https://github.com/AppImage/type2-runtime) 20251108 | MIT and others | Starting the AppImage |

**Another Qt:** run the AppImage with `--appimage-extract`, replace the `libQt6*.so.6` files in `squashfs-root/usr/lib` and the plugins in `squashfs-root/usr/plugins`, and start
`squashfs-root/AppRun`. Qt's source is at [download.qt.io](https://download.qt.io/archive/qt/6.8/6.8.3/).

**The tables for the weights** (`linux/data` in DLSSNR-RDNA3) are in the AppImage because they hold only changes: clip steps, rounding corrections, calibration means, orders, and changed entries
as the exclusive-or with the originals. Without the weights from your own file they are of no use.

NVIDIA's `nvngx_dlssnr.dll` and the weights in it are NVIDIA's property. No part of them is in this repository.

## DLSSNR-RDNA3

```
MIT License

Copyright (c) 2026 mochizuki0323

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
