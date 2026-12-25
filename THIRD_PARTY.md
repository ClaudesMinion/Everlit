# Third-party components

Nothing below is stored here except where it says so; `tools/setup.sh` fetches pinned versions.

| Component | Licence | Used for |
|---|---|---|
| [DLSSNR-RDNA3](https://github.com/saaaaaaaaaaaaaaaaaas/DLSSNR-RDNA3) `v0.1.1-z1e.5` | MIT | The network's engine and shaders. `patches/`, `tests/nr_bench.cpp` and parts of `src/shaders/amdnr_hdr.comp` and `src/core/` derive from it; its notice is below. It has third-party parts of its own, see its `THIRD_PARTY.md` |
| [AMD FidelityFX CAS](https://github.com/GPUOpen-Effects/FidelityFX-CAS) | MIT, Copyright (c) 2020 Advanced Micro Devices, Inc. | The method of `src/shaders/amdnr_sharpen.comp`, pass 0, written anew from it |
| [Dear ImGui](https://github.com/ocornut/imgui) 1.93.1 | MIT | The menu |
| Roboto Medium (from Dear ImGui's tree) | See Dear ImGui's `docs/FONTS.md` | The menu's font |
| [Inter](https://github.com/rsms/inter) | SIL Open Font License 1.1 | The logo's lettering, as outlines |
| [glslang](https://github.com/KhronosGroup/glslang), [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) | BSD-3-Clause and others; Apache-2.0 / MIT | Build only |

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
