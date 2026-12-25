# Brief: Auto HDR and the display's refresh rate

For Claude Code. Written 2026-12-23 against the working tree after `d960602` (Limiter page), with smoothing and Auto FG
in the tree. Do part B first: it is 20 minutes and finishes the Limiter and Auto FG work. Part A is about 90 minutes.

## Rules (unchanged)

- Never sleep or wait for the worker while holding `queue_mutex` or `d->lock`.
- Never build a network while recording a frame. A change of swapchain is the risky moment: run the freeze test at the end.
- Menu: uniform rows, no sentences on the page, explanations in `tip()`.
- No `sudo`, `ctest` and one validation-layer run before the last commit, do not push.

---

## Part B (20 min): the display's refresh rate

Today "Target" and "Custom" run to a fixed 240. They should stop at the display's refresh rate.

**`input.cpp`, `struct Wayland`:**
- In the registry listener, also bind `wl_output` (up to 4, `version = min(v, 2)`, so only geometry, mode, done and
  scale events exist). Give each a `wl_output_listener`; in `mode`, when `flags & WL_OUTPUT_MODE_CURRENT`, keep
  `refresh_mhz`. All other callbacks are empty. They arrive on our own event queue, like the seat's.
- `float refresh() const`: the highest current refresh among the outputs, in Hz; 0 when none is known.
- Destroy the outputs beside the seat.
- `struct X11`: return 0 (unknown). Not tonight.

**`input.hpp`:** `float refresh(VkSurfaceKHR s);` on `Input`.

**`menu.hpp`:** `MenuInfo::refresh` (Hz, 0 unknown), filled in `process()` beside `limit_fps`.

**`menu.cpp`:** `const float top = i.refresh > 0 ? std::round(i.refresh) : 240;`
- LSFG page: `slider("Target", &p, 30, top, ...)`; shorten the tooltip to "Frames shown per second."
- Limiter page: `slider("Custom", &p, 20, top, ...)`.
- The first time Auto is chosen for a game (no `fg_target` in its file) and the rate is known:
  `fg_target = floor((refresh - 3) / 5) * 5` (165 -> 160, 144 -> 140, 120 -> 115, 60 -> 55). That keeps it inside VRR.

**`layer.cpp`, `limit_now()`:** with the rate known, use `min(fg_target, refresh)` and `min(limit, refresh)`.
Do not rewrite the saved values.

Check: on the laptop's panel the sliders stop at its rate; with `WAYLAND_DISPLAY` unset (X11) they stop at 240.

### Small addition to smoothing (5 min)

`Smoother::step()` waits 5 s before any change, up or down. Lower faster than it raises:
- `want` below `fps` and `s.missed > 0.05`: change after 1 s.
- otherwise (including every rise): 5 s as now.

So a scene that gets easier raises the limit after 5 s once it could hold more than 8 % above it, and a scene that gets
harder gives way within a second.

---

## Part A (about 90 min): Auto HDR

An SDR game is shown in HDR10. The picture is expanded **before** everything else in `process()`, so from there on the
frame is handled exactly like a game that is HDR10 by itself: NR, the menu, Compare and frame generation need no change.

### A1. When it applies

All of these, decided in `CreateSwapchain`:
- `settings.auto_hdr` is on, the swapchain is `usable`.
- The game asked for `VK_COLOR_SPACE_SRGB_NONLINEAR_KHR` and one of `B8G8R8A8_UNORM`, `B8G8R8A8_SRGB`,
  `R8G8B8A8_UNORM`, `R8G8B8A8_SRGB`.
- The surface offers `{VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT}`
  (`vkGetPhysicalDeviceSurfaceFormatsKHR` through `gipa`, like `caps_of`). Keep the answer as `s->hdr_offered` either way.
- `caps.supportedUsageFlags` has `VK_IMAGE_USAGE_STORAGE_BIT`.
- The device has `VK_KHR_swapchain_mutable_format`: in the device setup add `n.extension(VK_KHR_SWAPCHAIN_MUTABLE_FORMAT_EXTENSION_NAME)`
  when `has()` it, and remember `d->mutable_format`.

### A2. The swapchain

The game keeps drawing 8-bit SDR through its own image views; the real images are 10-bit. Both are 32-bit formats of the
same class, so a mutable-format swapchain allows it.

```cpp
    VkFormat list[2] = {VK_FORMAT_A2B10G10R10_UNORM_PACK32, ci->imageFormat};
    VkImageFormatListCreateInfo fl{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO, mine.pNext, 2, list};
    if (expand) {
        mine.imageFormat = list[0]; mine.imageColorSpace = VK_COLOR_SPACE_HDR10_ST2084_EXT;
        mine.flags |= VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR; mine.pNext = &fl;
        mine.imageUsage |= VK_IMAGE_USAGE_STORAGE_BIT;
    }
```

- If the game's own `pNext` already holds a format list, do not expand (rare; log it).
- Creation fails with these changes: fall back to the existing attempt without them, `expand = false`.
- `Swapchain` gains `VkFormat game_format; bool expand, hdr_offered;`. With `expand`: `s->format = list[0]`,
  `s->space = HDR10_ST2084`, `s->game_format = ci->imageFormat`. Everything after reads `s->format` / `s->space` and so
  takes the HDR10 path. Log one line saying so.

### A3. The expand pass

New `src/shaders/amdnr_expand.comp`, embedded like `amdnr_keep.comp` (CMake lines 140-142), and `src/layer/expand.hpp`:
one compute pipeline per device, a descriptor set per slot (0: `sampler2D` of the game's picture, 1: `image2D rgb10_a2`
of the swapchain image), push constants `{float paper, peak, knee; uint decode;}`.

Per swapchain: one image `sdr` in `game_format`, the swapchain's extent, usage `TRANSFER_DST | SAMPLED`, with a view in
`game_format` (built like `make_kept`). Per slot: a second view `x.store` of the swapchain image, format
`A2B10G10R10`, `VkImageViewUsageCreateInfo` = `STORAGE`.

```glsl
#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D sdr;
layout(set = 0, binding = 1, rgb10_a2) uniform writeonly image2D hdr;
layout(push_constant) uniform P { float paper, peak, knee; uint decode; } p;   // nits, nits, 0..1; decode: the view is UNORM, so sRGB is undone here
vec3 linear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c)); }
// pq_encode() and to2020(): the same as in amdnr_hdr.comp (1.0 = 80 nits)
void main() {
    const ivec2 q = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(q, imageSize(hdr)))) return;
    vec3 c = texelFetch(sdr, q, 0).rgb;
    if (p.decode != 0u) c = linear(c);
    const float m = max(c.r, max(c.g, c.b));
    const float t = clamp((m - p.knee) / (1.0 - p.knee), 0.0, 1.0);
    const float gain = 1.0 + (p.peak / p.paper - 1.0) * t * t * t;      // below the knee nothing changes: white is paper white
    imageStore(hdr, q, vec4(pq_encode(max(to2020(c * gain * p.paper / 80.0), vec3(0.0))), 1.0));
}
```

- `decode = 1` for the `_UNORM` formats; 0 for `_SRGB` (the sampler decodes).
- `knee` 0.60, `AMDNR_HDR_KNEE` (0.3..0.95) overrides it for tuning. No menu control.

### A4. `process()`

- `if (!run && !menu) return false;` becomes `if (!run && !menu && !s.expand) return false;`. A frame of an expanding
  swapchain that is not converted shows wrong colours, so every frame must pass through here.
- Directly after `const auto to = ...`:

```cpp
    if (s.expand) {
        to(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        barrier(d, x.cmd, s.sdr, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        copy(d, x.cmd, x.image, s.sdr, s.extent.width, s.extent.height);      // the same bits, read as the game's format
        barrier(d, x.cmd, s.sdr, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        to(VK_IMAGE_LAYOUT_GENERAL);
        d.expand.record(x.cmd, x.expand_set, s.extent, d.settings.paper_white, d.settings.peak, decode);
    }
```

  The Compare copy, NR, the menu and the final `to(PRESENT_SRC)` follow as they are.
- If a frame of an expanding swapchain cannot be processed (`make_slots` false, the submit fails): log it, set
  `d.expand_failed = true` and ask for a new swapchain the way `take_repace()` does; `CreateSwapchain` then does not expand.
- `free_swapchain()` frees `sdr`, its view, the `store` views and the sets.

### A5. Settings and menu

`Settings`: `bool auto_hdr = false; float peak = 600;` Keys `auto_hdr`, `peak_nits` (300..2000). `paper_white` exists.

HDR page:

| Row | Control | Tooltip |
|---|---|---|
| Signal | text: `SDR`, `HDR10`, `scRGB (HDR)`, or `SDR to HDR10` while expanding | none |
| Auto HDR | `switch_row` | "Shows an SDR game in HDR." |
| Peak | `slider` 300..2000, "%.0f nits", steps of 10 | "Your display's brightest white." |
| Paper white | as now | add: "With Auto HDR: how bright the game's white is." |

- Peak is disabled while Auto HDR is off.
- Auto HDR is disabled, with one small `kWarn` line saying why, when it cannot apply:
  "HDR is off on this display" (`!hdr_offered`) or "This game is already in HDR".
- Flipping the switch needs a new swapchain: set the same flag `take_repace()` reads. Peak and Paper white apply at once.
- `MenuInfo`: `bool expanding, hdr_offered;`. Reset on this page: Auto HDR off, peak 600, paper white 203.

### A6. Tests

- `AMDNR_AUTO_HDR=1` forces the setting for tests.
- New ctest `auto_hdr`: `layer_test` with an 8-bit SDR swapchain, 200 frames, under the validation layer: no messages.
- A readback check (as `hdr_test` does): an sRGB 0.5 grey comes out at `0.214 * paper_white` nits within 2 %; pure white at `peak`.
- The freeze test: `layer_test in.rgba8 2560 1600 --from sdr --space pq --recreate 10`, and the same with `AMDNR_AUTO_HDR=1`.
- In a game: toggle Auto HDR ten times; with frame generation on; with NR off; with the menu open; Compare at half.

### A7. What may go wrong (check these first when it does)

1. **lsfg-vk above us** may not carry the mutable flag and format list to the images it hands back. If Auto HDR breaks
   only with frame generation on, turn Auto HDR off while `settings.fg` is on and say so in the warn line.
2. **Wine's Wayland driver** sets the window's colour description itself in some cases. If the swapchain fails to
   create only under Proton, the fallback in A2 keeps the game running; log the result code.
3. **Games on X11 / XWayland** are not offered HDR10 at all: the switch is disabled with "HDR is off on this display".
4. **Bright HUDs.** White interface text goes to peak. If it is too harsh, raise the knee before adding anything cleverer.

### Later, not now

Expanding after NR instead of before, so the places the network brightens are the ones that pass white. It needs the
core to read one format and write another (`AmdnrFrame` with a source format), which is why it is not in this brief.

## Commits

1. Refresh rate and the smoothing change. 2. Auto HDR. README: the HDR table and the new keys. `docs/GATES.md`: the cost
of the expand pass at 2560x1600 and what was seen in A7.
