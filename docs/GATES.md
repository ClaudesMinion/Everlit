# Verification gate log

Each phase is done only when its gates pass. Newest entries last.

## Phase 1 — Environment & RADV (2026-12-21)

**T1a, driver: PASS.** `vulkaninfo`: AMD Radeon 8060S Graphics (RADV STRIX_HALO), Mesa 26.3.2,
Vulkan 1.4.363. Present: `VK_KHR_cooperative_matrix` rev 2, `VK_KHR_shader_integer_dot_product` rev 1,
`VK_KHR_timeline_semaphore` rev 2, `VK_KHR_dynamic_rendering` rev 1.

Toolchain: all packages in the brief installed (cmake 4.5.2 and vulkan-validation-layers 1.4.370 added
2026-12-21). `VK_LAYER_KHRONOS_validation` 1.4.370 is visible to the loader.

## Phase 2 — Weights & RDNA3 shaders (2026-12-21)

Upstream: saaaaaaaaaaaaaaaaaas/DLSSNR-RDNA3 at tag `v0.1.1-z1e.5` (`6eea0c9`). glslang 16.5.0
(upstream's pinned build, sha256-checked) and Vulkan-Headers v1.4.357 in `upstream/toolchain/`.

**T1b, shader build: PASS.**
- `build_network.py rdna3` → `build/linux/rdna3/network`: 52 network + 8 temporal + 6 runtime
  pipelines, 66 `.spv`, none empty, exit 0. `shader-constants.txt`: manifest v3, weight_layout 3.
- `build_network.py rdna3 --experimental` → `network-experimental`: 53 network + 8 temporal,
  61 `.spv`, none empty, exit 0 (runtime passes come from the default network).

**T2, weight integrity: PASS.** Source: NVIDIA DLSSNR 310.9.16 from the Metro 2033 Redux install,
sha256 `2bc19bc0…e28789f` = upstream's pinned 310.9.16 hash. `extract_model.sh` reads the
resources only (no PE loading) and checks every entry against upstream's per-entry hashes.
Output in `~/.local/share/amdnr/weights/310.9.16/` (SHA256SUMS beside them):

| File | Size | Whole-file hash matches upstream pin |
|---|---|---|
| CC_SILVER_AARDWOLD.bin | 147.8 MB | yes (install.sh, validation records) |
| CC_SMALL_FP8.bin | 113.9 MB, 255 entries | yes (`7e966e26…`) |
| CC_SMALL_FP8_EXPERIMENTAL.bin | 113.9 MB | yes (`8bf68796…`, data/experimental) |
| CC_SMALL_FP8_OPTIMIZED.bin | 114.0 MB | made by `import_small_model.py` (not in the brief) |

Notes:
- `CC_SMALL_FP8_EXPERIMENTAL` is not in the DLL. `import_small_model.py` derives it from
  CC_SMALL_FP8 plus upstream's fitted entries. It runs on the `--experimental` shaders
  (ReLU MLP, fixed attention tables), not on the default network.
- "Matching shader-constants.txt" can only be checked by the runtime, which refuses mismatched
  pairs at load. That check happens with the first GPU load in Phase 3 (T3/T4).

## Phase 3 — Core library

**Done**
- Upstream's engine is native already: `nr_runtime.cpp` + `nr_native_plan.cpp` build with g++/clang and
  `-lvulkan`, no PE code. `CMakeLists.txt` builds them as `nr_upstream_core` (static, 50 s) with the
  rdna3 host defines read from `upstream/linux/build/arch/rdna3.sh`.
- Brief features that already exist upstream: Model Resolution (= internal_scale), temporal cadence
  (`Controls` 2..4), GPU timestamps (`Runtime::last_gpu_ms` / `average_gpu_ms`), resize via
  `Runtime::share_for` + `RuntimeConfig::share`, model choice via `RuntimeConfig::network`
  (0 SILVER, 1 SMALL_FP8, 2 SMALL_OPTIMIZED, 3 SILVER_OPTIMIZED; EXPERIMENTAL = value 4 via the ini path,
  needs `dlssnr-amd/experimental/` with the --experimental shaders).
- **GPU smoke test PASS (functional):** upstream `run_frame` on the 8060S, 1080p ngx-verification input,
  CC_SMALL_FP8: exit 0, output finite, 99.9 % of pixels changed, mean 88.3 → 87.2.
  Output: `build/out-1080.png`. Cold first run spends 64 s compiling pipelines; cached after (1.4 s).
- Root layout the runtime wants: `<root>/dlssnr-amd/{shaders/, CC_*.bin}`. Shaders must be real files
  inside the root (a symlink out of it is refused: "adapter shaders must be inside NR root").
  Smoke root: `build/smoke-root/`.

**Open: performance.** `frame_ms 95.0 over 20 passes` at 1080p (wall time per submitted+waited pass,
generic shader profile, model resolution 100 %, network every frame, **laptop on battery**). The brief's T7
target is 3–4 ms; the user has measured 10–15 ms on this chip before (upstream package), so 95 ms is a
setup problem until shown otherwise. Re-measure on mains power first. Next steps:
read `last_gpu_ms` instead of wall time; try `NR_SHADER_PROFILE=z1-extreme-turbo` shaders, the
experimental model, and Model Resolution 50 %; compare with upstream's Z1E numbers
(docs/RDNA3-Z1E-*.md). If it stays far over budget, the brief's real-time goal needs rethinking
before Phase 4.

**Resume here**
1. Measure GPU time properly (above), then decide on the performance question with the user.
2. `include/amdnr_vk.h` + `src/core/amdnr_vk.cpp`: C ABI over `nr::Runtime` (HostDevice from caller
   handles; caller must enable the features in `nrvk::Context::create` / `nrvk.hpp:474`).
3. `tests/headless_test.cpp` (own Vulkan setup, --dump-ppm, 5-frame temporal) + ctest, T3 under
   `VK_LAYER_KHRONOS_validation` with sync validation.
Shell gotcha: the shell is zsh, so expand define lists with `${=D}`.

### Tuning guide → upstream mapping (from "AMDNR Tuning and Log Analysis Guide" PDF, 2026-12-21)

| Guide knob | Upstream equivalent | Notes |
|---|---|---|
| `model_id` EXPERIMENTAL | `RuntimeConfig::network = 4` (RDNA3 only) | needs `dlssnr-amd/CC_SMALL_FP8_EXPERIMENTAL.bin` and `dlssnr-amd/experimental/shaders/` (the `--experimental` build, with `fixed-attention.txt` and `temporal/`) |
| `internal_scale` | Model Resolution `scale` (`working_extent(model, scale, …)`) | find where Controls/config takes it before wrapping |
| `temporal_cadence` | `Controls::temporal.interval` (default 2), 0/1 = every frame | needs `TemporalConfig::enable` (temporal path) |
| `fp16_only_fastpath` | **build-time**: `NR_SHADER_PROFILE=z1-extreme-turbo` shader set | not a runtime toggle; the ABI flag picks a shader folder |
| `use_async_compute` | not upstream | our own work, direct-link mode only |
| PERF log `gpu_ms` / `infer` | `last_gpu_ms`, `average_gpu_ms`, `average_network_ms`; full vs reused from `temporal_counts()` | down/up split is the gpu_ms − network_ms remainder |
| Red flag: no WMMA | `nrvk` refuses to start without cooperative matrix | can't silently fall back |

**Measurement plan (mains power, `performance` platform profile, not `low-power`):** GPU ms for
(a) SMALL_FP8 generic 1.00, (b) + turbo shaders, (c) EXPERIMENTAL turbo 1.00, (d) EXPERIMENTAL
turbo 0.50, (e) (d) at cadence N=2, recording NR_FULL and NR_REUSE frames separately. Target from the guide:
worst-case NR_FULL ≤ 4 ms. The user's earlier figure on this chip: 10–15 ms.
Machine state at the 95 ms run: battery, platform_profile `low-power`.

### Performance measurements (2026-12-21, mains power, platform_profile `performance`)

Harness: `build/nr_bench` (tests/nr_bench.cpp), upstream runtime on the 1080p ngx-verification input,
RGBA16F in place, 60–120 frames after 8 warm-up. GPU ms = runtime's own timestamp average; wall ms
(submit + wait per frame) agrees within ~1 ms, so NR_FULL/NR_REUSE are split on per-frame wall times.

| Run | Shaders | Model | Network input | Cadence | Result |
|---|---|---|---|---|---|
| a | generic | SMALL_FP8 | 1920×1080 | every frame | 24.3 ms |
| b | turbo | SMALL_FP8 | 1920×1080 | every frame | 23.1 ms |
| c | turbo | EXPERIMENTAL | 1920×1080 | every frame | 21.7 ms |
| d | turbo | EXPERIMENTAL | 960×540 (0.50 of 1080p) | every frame | 6.2 ms |
| e | turbo | EXPERIMENTAL | 960×540 | N=2 | FULL 7.0 / REUSE 0.9, avg 3.9 ms |
| e3 | turbo | EXPERIMENTAL | 960×540 | N=3 | FULL 7.1 / REUSE 0.9, avg 2.8 ms |
| f | turbo | EXPERIMENTAL | 1280×720 (0.50 of 1440p) | N=2 | FULL 11.3 / REUSE 1.5, avg 6.5 ms |

- The 95 ms first run was battery + low-power; on mains it's 24 ms for the same setup.
- Scale is the big lever (≈3.5× for 0.50); turbo shaders ≈5 %, EXPERIMENTAL ≈6 %.
- f (NR_FULL 11 ms) matches the 10–15 ms the user saw earlier, so the engine performs as expected.
- **The guide's target (worst-case NR_FULL ≤ 4 ms) is not met by any preset.** The averages at
  N=2 look fine (3.9 ms at 1080p output), but the FULL/REUSE gap is ~6 ms at 1080p and ~10 ms at
  1440p: exactly the guide's micro-stutter warning.
- Cadence needs `RuntimeConfig::reuse = true` + `Controls::reuse_every = N` (not
  `temporal.interval`); `Runtime::temporal_counts()` confirms it engaged.
- Not yet measured: CC_SMALL_FP8_OPTIMIZED performance/ultra (int4 layers, need VK_KHR_pipeline_binary)
  and scales below 0.50.

### Model level × scale, every frame (2026-12-22, mains, platform_profile `performance`)

No cadence: the user reports frame skipping crashes the GPU on Linux in games (CLAUDE.md rule).
Turbo shaders, 60 frames, GPU ms = runtime timestamp average (p95 in brackets). Scale is of a 1080p
frame. OPTIMIZED levels confirmed by the runtime log (quality / performance / ultra performance).

| Scale (network input) | EXPERIMENTAL | OPTIMIZED Quality | OPTIMIZED Performance | OPTIMIZED Ultra (int4) |
|---|---|---|---|---|
| 1.00 (1920×1080) | 21.3 (21.5) | 21.0 (21.2) | 20.3 (21.0) | 20.1 (20.3) |
| 0.75 (1440×810) | 12.7 (12.8) | 12.0 (12.2) | 11.5 (11.6) | 11.6 (12.1) |
| 0.67 (1280×720) | 10.1 (10.4) | 10.1 (10.2) | 10.1 (10.2) | 9.4 (10.2) |
| 0.50 (960×540) | 6.0 (6.2) | 6.2 (6.2) | 6.1 (6.3) | 5.5 (6.5) |
| 0.40 (768×432) | 4.3 (4.4) | – | – | 4.0 (4.5) |

- The OPTIMIZED levels save at most ~6–10 % over EXPERIMENTAL; cost follows pixel count almost
  linearly (≈10 ms per megapixel).
- Guide target ≤ 4 ms per frame, every frame: needs ~0.40 scale of 1080p (≈0.33 MP network input).
  For a 1440p output, the same 0.33 MP is ≈0.30 scale.
- Ultra setup: int4 weights from `import_small_model.py --int4 --int4-package build/int4-backend`
  (generator built from upstream `nr_int4_weights.cpp`, dynamically linked), hashes = upstream pins;
  needs the `NR_INT4=1` core build (`nr_upstream_core_int4`) and VK_KHR_pipeline_binary (RADV has it).

### Where the time goes at 0.75 scale (1440×810), 2026-12-22

Upstream `nr_graph --per-layer` (built into build/prof/), CC_SMALL_FP8 small plan, turbo shaders; Ultra
differs only in the ViT's int4 layers and is within 10 % of this. Per-layer sum 13.25 ms (barriers
between every layer; the runtime's own figure is ~11.5–12.7).

| Group | Kernels | ms | Share | Bound by |
|---|---|---|---|---|
| Full-res C=3/32 | pre block, post block, fswin32nh×2, fswindsp32nh, fswinfusedup32 | 4.94 | 37 % | vector ALU: ~24 VALU per WMMA, est. ~4× above the memory floor |
| Persistent Swin C=64/128/256 | fswinpds*/fswinpup* | 4.66 | 35 % | 256 VGPRs + 227–275 scratch spill instructions each |
| ViT C=1024 | gemmproj, gemmvact, gemmvqkvnorms, vitattn, … | ~3.0 | 23 % | GEMMs; norm/activation kernels VALU-heavy (~50 VALU per WMMA) |
| Rest | split-Swin attention/ffwd, decoder input | ~0.6 | 5 % | |

- `--no-persist` (plain Swin kernels, no spills) is slower: 15.96 ms vs 13.25 ms. Persistence wins.
- Full-res VALU mix: mostly operand shuffling for WMMA (v_mov_b16, v_pack_b32_f16, v_permlanex16),
  f32→f16 conversion (v_fma_mix*, v_cvt), and clamps (v_pk_max/min, v_maxmin). Dual-issue ~7 %,
  packed f16 ~17 % of VALU.
- `--accumulation round-fp16` exists but is a reference-emulation mode, incompatible with the fast
  layouts: not a quick win.

### Tuning round 1: settings sweeps on gfx1151 (2026-12-22)

Correctness gate: upstream `check_rdna3_small.py` on this GPU. Baseline was CLOSE to upstream's golden
(65–71 dB, recorded on other RDNA3 hardware; every layer hash identical), so this machine's output
is now the local golden (upstream's originals backed up in `docs/golden-upstream-z1e.5/`).
Re-check: PASS (exact), deterministic.

Tools: `tools/sweep.py` (nr_graph --per-layer, baseline interleaved, median of 3 rounds) and
`tools/variant.py` (recompile chosen pipelines with changed defines). Generic shaders, 1440×810,
small model. Run-to-run noise ≈0.1–0.3 ms on ~14 ms.

| Variant | Change | Result |
|---|---|---|
| Persistent workgroups for 20 WGPs (caps assume 32) | NR_PERSIST_WG_64/128/256 = 320/160/80 | −0.2 % (noise) |
| ×0.75 / ×1.5 caps, C=64 at 160 | same knobs | −0.8 … +0.2 % (noise) |
| C=32 level persistent too | NR_PERSIST_LEVELS=32,64,128,256 | −0.1 % (noise) |
| 1 wave per workgroup, full-res kernels | NR_FWAVES=1 | **+17.6 %** |
| 4 waves, fswin32nh | NR_FWAVES=4 | +0.3 % (pre block allows ≤2 only) |
| FP16 activations, full-res | NR_ACT_F32=0 | +0.2 % |
| FP16 residuals, full-res | NR_RESIDUAL_F32=0 | +1.2 % |
| FP16 norms | NR_NORM_F32=0 | doesn't compile with the Q/K settings |

Conclusion: upstream's scheduling and precision choices already suit gfx1151; settings alone have
nothing left to give. Merging the C=32 layers into a persistent run (fewer full-res memory round
trips) is also neutral, which suggests the full-res kernels are limited by their own ALU work,
not memory traffic. A static instruction count isn't proof of that: real per-instruction
hardware timing (RADV thread trace + Radeon GPU Profiler) would be needed before a rewrite.

### Picture quality per millisecond (2026-12-22)

`tools/quality.py`: upstream's single-frame input per screen size, area-downscaled to the model
resolution, the real network on the 8060S (build/nr_bench, GPU ms + one single-pass output), enlarged
back offline in numpy, scored against NVIDIA's own 310.9.16 output of the same input. "Edit" = share
of NVIDIA's change to the frame we reproduce (100 % = NVIDIA's picture, 0 % = frame untouched).
`tools/pareto.py --file generic.json` prints the full front. Single test image (a portrait):
indicative, not a perceptual study.

**Turbo shaders are a bad trade.** SMALL native, generic vs turbo: 1080p edit 99.1 % vs 93.1 %
(PSNR 49.4 vs 40.5), 1440p 99.3 % vs 78.9 % (PSNR 49.6 vs 35.0), for 2–5 % less time. Use the
generic shaders. (At reduced scale the loss is hidden by the enlargement loss.)

Generic shaders, residual-bilinear enlargement (best mode; bicubic within 0.3 %, classic direct
enlargement 5–60 % worse). Edit % / GPU ms:

| Screen | Scale | SMALL | EXP | OPT Performance | OPT Ultra |
|---|---|---|---|---|---|
| 1080p | 1.00 | **99.1 / 22.8** | 98.2 / 21.2 | 98.1 / 20.4 | 97.3 / 19.2 |
| 1080p | 0.75 | 91.3 / 14.4 | 89.2 / 13.0 | 90.9 / 12.6 | 90.3 / 11.8 |
| 1080p | 0.67 | 79.8 / 11.8 | 75.7 / 10.8 | 79.9 / 10.5 | 81.4 / 9.9 |
| 1080p | 0.60 | 80.1 / 10.1 | 76.3 / 9.0 | 78.8 / 9.0 | 78.3 / 8.3 |
| 1080p | 0.50 | 77.8 / 6.8 | 77.1 / 6.5 | 76.8 / 6.2 | 75.7 / 5.8 |
| 1080p | 0.40 | 60.8 / 5.0 | 58.0 / 4.8 | 55.1 / 4.5 | 59.2 / 4.4 |
| 1440p | 1.00 | **99.3 / 37.8** | 98.5 / 35.4 | 98.3 / 34.1 | 97.4 / 33.0 |
| 1440p | 0.75 | 90.6 / 23.0 | 90.4 / 21.3 | 89.7 / 20.8 | 88.5 / 19.7 |
| 1440p | 0.67 | 84.1 / 17.6 | 87.3 / 17.1 | **89.1 / 15.9** | 89.1 / 16.1 |
| 1440p | 0.60 | 85.1 / 14.5 | 84.6 / 13.7 | 85.2 / 13.1 | 84.9 / 12.3 |
| 1440p | 0.50 | 79.2 / 11.3 | 78.0 / 10.5 | 78.9 / 10.1 | 78.6 / 9.6 |
| 1440p | 0.40 | 70.5 / 7.2 | 71.0 / 6.7 | 69.6 / 6.6 | 68.6 / 6.2 |

Findings:
- A quality cliff between native (97–99 %) and any reduced scale (≤91 %): the enlarged residual
  can't carry the fine detail NVIDIA's full-resolution run produces.
- At reduced scale the model barely matters (±1–2 %), so OPT Ultra (fastest) leads the front.
- Quality is not monotonic in scale: at 1080p, 0.75 (1440×808) gives 90 % but 0.67 (1288×720) only
  80 %; at 1440p, 0.67 (1712×968) matches 0.75. The network's response depends on the exact work
  extent (likely its window grid / ViT raster alignment), so some extents are "sweet spots".
- The offline enlargement doesn't model upstream's edge-aware mode; that's untested here.

### Tuning item 1: in-engine enlargement modes (2026-12-22)

`tests/nr_bench.cpp` BENCH_COMPOSE runs upstream's composition stage (`nr::wilsjo2::Stage`, real
`wilsjo2_resolve.comp` / `wilsjo2_classic.comp`, shaders from `linux/build/build_wilsjo2.sh` into
`build/wilsjo2-shaders`) on the network's answer, SDR passthrough as a game's SDR frame gets it.
Validation layer clean. `tools/quality.py --engine` scores every mode; data `build/quality/engine.json`.

- The offline numpy estimate holds: in-engine matched residual = offline residual-bilinear ±0.02 %.
- Composition at native changes nothing measurable (composed vs raw within ±0.05 %).
- **Edge-aware (ini Transfer 3) is the best mode everywhere**: +0.59 … +1.23 points over matched
  residual (upstream's default), mean +0.9 at 1080p, +0.8 at 1440p, every model and scale.
  Field (Transfer 2) and bilinear (0) are 0.5–2 points below matched; Classic (any scaler) is
  20–80 points below — never use it.
- It closes ~1 point of the 6–8 point gap between native and 0.75. Not the big win hoped for.
- Resolve GPU cost not yet timed (one full-res pass, 16 taps; expected well under 0.5 ms).
- Oddity: 1440p OPT Ultra 0.67 (1712×968) scores identically to OPT Performance — check whether the
  int4 path falls back at that extent.

Decision: default enlargement = edge-aware.

### Tuning item 3: fine model-resolution sweep (2026-12-22)

OPT Ultra, edge-aware, scale 0.60–0.80 in 0.01 steps, 1080p and 1440p screens (`build/quality/fine.json`,
per-run logs `log_*.txt`), plus a second image without an NVIDIA reference (`tools/crosscheck.py`,
Witcher 3 frame from upstream's docs, scored against our SMALL native output).

**The network's output depends on how the work extent fills its ViT raster.** The runtime prints
the raster's padding per run (`ViT raster …: padding rows E edge / Z zero, columns E / Z`):
- Zero-padded rows or columns (1080p native's class): normal results, consistent across both images.
- No padding at all (1208×680, 1264×712, 1688×952, 1768×992): 55–75 % on the portrait, 52–60 % on
  Witcher, for every model including plain SMALL, so it's NVIDIA's network, not the port. The likely
  cause: ViT heads that use padding tokens as attention sinks (upstream's comment in nr_graph.cpp).
  The picture isn't broken, just a weak, off-target edit.
- Edge padding only (1192×672, 1248×704; 2560×1440 native is this class): a different, warmer and
  more saturated edit. On the portrait it was close to NVIDIA (81–83 %); on Witcher it was far from
  our 1080p-native look (−9 %). Not broken, but unpredictable against a 1080p-class reference.
- OPT Ultra turns its int4 layers off where only columns are edge-padded (1712×968), running as
  Performance.

Rule for presets and the wrapper: **only use work extents whose ViT raster has zero padding**
(rows or columns). Best zero-padded sizes found, with the second image's score:

| Screen | Work extent | ms | vs NVIDIA (portrait) | Witcher vs own native |
|---|---|---|---|---|
| 1080p | 1328×744 (0.69) | 9.7 | 89.1 % | 89.2 % |
| 1080p | 1384×776 (0.72) | 11.5 | 91.7 % | 91.8 % |
| 1080p | 1456×824 (0.76) | 11.9 | **92.8 %** | 92.4 % |
| 1080p | 1440×808 (0.75, old preset) | 11.8 | 91.0 % | 92.5 % |
| 1440p | 1536×864 (0.60) | 12.4 | 85.9 % | – |
| 1440p | 1792×1008 (0.70) | 16.9 | 90.6 % | – |
| 1440p | 1920×1080 (0.75, old preset) | 19.4 | 89.2 % | – |
| 1440p | 2000×1120 (0.78) | 20.7 | **92.1 %** | – |

1440p: 1792×1008 is faster *and* better than 0.75. 1080p: 1328×744 gives 89 % at 9.7 ms (−17 % time
for −2 points versus 0.75); 1456×824 is +1.8 points for +0.1 ms.

### 16:10 screens: 1920×1200 and 2560×1600 (2026-12-22)

The laptop panel is 16:10. `tools/vitpad.py` gives a work extent's ViT padding class without the GPU
(upstream's rule on mkplan's plan; it matched the runtime's log on all 8 sizes checked). Both natives
are in the zero class (safe). Sizes to avoid: 1200p scale 0.61–0.63 and 0.76–0.80;
1600p 0.46–0.47, 0.57–0.60, 0.76–0.77 and 0.89–0.90 (`--screen WxH` prints the full map).

GPU check (`tools/crosscheck.py`, OPT Ultra, edge-aware, 120 frames): 16:10 crops of the portrait and
of the Witcher frame, scored against our SMALL native output at the screen size (no NVIDIA reference
at 16:10). Both sizes the calculator predicted as "none" collapsed (1192×744: 56 %; 1176×736: 48 % / 37 %).

| Screen | Work extent | ms | Portrait | Witcher |
|---|---|---|---|---|
| 1200p | 1920×1200 native | 20.6 | 97.7 | 97.8 |
| 1200p | 1632×1024 (0.85) | 15.2 | 92.1 | 95.4 |
| 1200p | 1440×896 (0.75) | 12.2 | 90.8 | 91.7 |
| 1200p | 1384×864 (0.72) | 11.8 | 90.2 | 92.4 |
| 1200p | 1344×840 (0.70) | 11.3 | 89.8 | 91.5 |
| 1200p | 1056×656 (0.55) | 7.7–8.1 | 82.5 | 88.0 |
| 1200p | 960×600 (0.50) | 6.6 | 78.5 | 85.7 |
| 1600p | 2560×1600 native | 36.9 | 97.0 | 98.2 |
| 1600p | 2176×1360 (0.85) | 26.6 | 94.0 | 95.8 |
| 1600p | 1920×1200 (0.75) | 20.8 | 90.9 | 93.5 |
| 1600p | 1712×1072 (0.67) | 17.0 | 88.5 | 92.4 |
| 1600p | 1408×880 (0.55) | 11.7 | 80.4 | 88.8 |
| 1600p | 1280×800 (0.50) | 10.1 | 78.2 | 86.7 |

Time jumps between 1440×896 (12.2 ms) and 1496×936 (15.2 ms) on 1200p; not yet explained (to check:
int4 on/off at 1496×936).

### Tuning item 4: downscale filter, detail strength, cost prediction (2026-12-22)

`tools/item4.py` (16:10 preset sizes, both images, against SMALL native; `build/quality/run-item4.log`):
- Downscale filter (area, triangle, bicubic, Lanczos, single-tap GPU bilinear): within 0.9 points;
  single-tap averaged best by 0.2 (noise) and is the cheapest, so the wrapper uses it.
- Detail strength (TransferStrength): keep 1.0. 0.9 gives +0.4 on average but depends on the image
  (portrait Fast sizes +2 to +4, Witcher 1200p Balanced −2); 1.1 and above are worse everywhere.

The 1200p time jump (1440×896 12.2 ms → 1496×936 15.2 ms) isn't int4 (stays on) or workgroup
caps (NR_PERSIST_WG_128/64 change nothing); it's window tiling (+8.5 % pixels, +28 % Swin windows).
**GPU time is predicted by the plan's token count**: ms = 3.644e-6 × tokens + 0.794, mean error
0.2 ms, max 0.9, on 20 measured OPT Ultra extents. `tools/vitpad.py --best WxH` lists the largest
zero-class extent per cost step; the GPU check matched its timing within 0.4 ms. Quality at those
sizes was within ±0.6 of neighbouring presets: per-size quality still has to be measured.

### 16:10 presets (OPT Ultra, generic shaders, edge-aware, every frame)

Average of portrait and Witcher, vs SMALL native at the screen size:

| Preset | 1920×1200 | 2560×1600 |
|---|---|---|
| Native | 1920×1200: 20.6 ms, 97.8 % | 2560×1600: 36.9 ms, 97.6 % |
| High | 1648×1024: 15.0 ms, 93.8 % | 2168×1344: 26.3 ms, 94.4 % |
| Balanced | 1408×888: 11.6 ms, 91.4 % | 1728×1088: 17.2 ms, 91.1 % |
| Fast | 1136×704: 8.1 ms, 85.6 % | 1408×888: 11.7 ms, 84.5 % |
| Fastest | 960×600: 6.6 ms, 82.1 % | 1280×800: 10.1 ms, 82.5 % |

No-rewrite tuning is complete. Further gains need kernel work (fusion of the full-res chain,
spill reduction; see "Where the time goes at 0.75").

## Phase 3: libamdnr_vk.so (2026-12-22)

- `include/amdnr_vk.h`: the brief's C ABI (create / resize / record_dispatch / get_last_gpu_time_ms / destroy)
  plus amdnr_device_extensions, amdnr_get_work_extent, amdnr_last_error. AmdnrConfig keeps the brief's fields;
  temporal_cadence must be 1 (refused otherwise), fp16_only_fastpath is refused (turbo fidelity loss), and
  `preset` (NATIVE / HIGH 0.85 / BALANCED 0.73 / FAST 0.59 / FASTEST 0.50 / CUSTOM) is added.
- `src/core/amdnr_vk.cpp` over the int4 core (OPT Ultra available): private RGBA16F frame (sRGB through a
  UNORM twin by plain copy), shrink by blit (one bilinear tap), network in place, edge-aware resolve
  (wilsjo2 Stage, SDR passthrough), copy back; timestamps around everything. Work extents snapped to the
  zero-padding class at no more predicted cost (the vitpad.py rule in C++). Only the 8 `amdnr_*` symbols
  are exported (`--exclude-libs,ALL`).
- `tools/assemble_root.sh`: the shader tree (generic sets, wilsjo2, Ultra's tables) at
  ~/.local/share/amdnr/root; weights are linked in from weights_dir by the library.
- `tests/headless_test.cpp`, `tests/golden_check.py`; `ctest` runs 7 tests (5 preset/format cases, golden).

**T3 PASS**: VK_LAYER_KHRONOS_validation with synchronization validation (layer loaded, "Synchronization"
in its enabled checks), all 5 cases (f16, rgba8, srgb8, bgra8; every preset): 0 errors, 0 warnings.
**T4 PASS**: 100 % output byte-identical to nr_bench_int4 on the same frame; Balanced deterministic; quality
vs SMALL native: native 97.75, high 93.30, balanced 91.01, fast 88.45, fastest 84.42 (all above gates).
Refusals checked: cadence 2, fp16 fastpath, scale 0.2.

GPU time through the library (steady state, Witcher 16:10 crop, AC + performance):

| Preset | Work | Total | in | shrink | network | resolve | out |
|---|---|---|---|---|---|---|---|
| Native | 1920×1200 | 20.2 | 0.09 | – | 20.0 | – | 0.09 |
| Balanced | 1408×888 | 12.0 | 0.09 | 0.16 | 11.2–11.5 | 0.38 | 0.05 |

(AMDNR_PROFILE=1 prints the split.) The first frames run ~1 ms slower while the clocks ramp up.
Not done yet: resize via Runtime::share_for (amdnr_resize rebuilds, seconds), A2B10G10R10 untested,
HDR frames out of scope (SDR passthrough only).

## HDR in libamdnr_vk.so (2026-12-22)

- `AmdnrFrame.colour_space`: SDR, HDR10 (PQ / BT.2020; A2B10G10R10, A2R10G10B10, float) or scRGB (float), chosen per
  frame. `amdnr_set_controls`: strength 0..1, paper white 80..500 nits (default 203). ABI version 0.2.
- `src/shaders/amdnr_hdr.comp`: frame -> linear + an SDR picture for the network (paper white, upstream's knee); the
  composition works on the linear frame; back to the frame's encoding. Negative BT.709 components (colours outside
  BT.709), which upstream's composition clips, go around it and return scaled by the luminance change.
- `tests/hdr_test.cpp` (5 ctest cases). Strength 0 returns the frame (<= 1 PQ code; scRGB 0.07). Neutral patches of
  300 .. 4000 nits keep 95-100 % of their luminance; BT.2020 primaries stay outside BT.709.
- Validation with sync validation: 0 messages over 5 HDR and 5 SDR cases. It first caught a real layout error in the
  HDR path (VUID-vkCmdDispatch-imageLayout-00344), fixed.
- Cost: Balanced 12.5-12.8 ms in HDR10 against 11.8 in SDR; Native 21.1 against 21.0 (one run of each).

**Upstream's ColourLimit is now off** (AMDNR_COLOUR_LIMIT=1 brings it back). It brightened pure blue x1.44 where the
network's own answer is x0.80. Share of SMALL native, on -> off: Witcher high 93.30 -> 94.89, balanced 91.01 -> 92.44,
fast 88.45 -> 89.72, fastest 84.42 -> 85.54; portrait unchanged. Red outliers on Witcher Balanced 128 -> 17 pixels.
Upstream added it for red edges on dark skin in HL2 and KCD2: watch for those in real games.

## Phase 4 menu decisions (user, 2026-12-22)

- Hotkeys: Insert opens the menu, Delete turns NR on or off, Backspace steps to the next quality.
- The menu always sits in the top-right corner of the screen, 10 px from the top and right edges.
- Buttons are sized from their measured text, text centred, never clipped by the pill.

## More passes (2026-12-22)

The network can run two or three times, each time on its own answer (`AmdnrConfig.passes`, default 1). The further passes run on
the small finished picture, before enlargement, so copies, motion and smoothing happen once. They keep the first pass's
colours (`amdnr_keep.comp`, 0.1 ms). Fast at 2560x1600 with half per frame, foveated and steady lighting:

| Passes | At the first pass's size | Multi-Pass Performance (832x512) |
|---|---|---|
| 1 | 6.4 ms | |
| 2 | 11.0 ms | 9.2 ms |
| 3 | 15.5 ms | 11.6 ms |

- Multi-Pass Performance keeps 83 % (Witcher) and 87 % (Tomb Raider) of what the second pass adds and 97 % of the whole change.
  Smaller sizes save little, a pass has a fixed cost of 1.5-2 ms: 640x400 saves 0.3 ms and keeps 66 / 77 %.
- The cut of half per frame can fall inside the second pass. Before that, three full-size passes took 9.4 and 21.5 ms in turn;
  now 15.4 and 15.2. The picture is the same to the bit wherever the cut is.
- Shimmer while panning (`chain_test --pan 3`) grows with the passes. The edit is held longer (0.93, one pass 0.85), which takes back
  part of it for at most 3 % of the detail in motion.
- Pure green gets darker with every pass (x0.74, then x0.55), in HDR10 and scRGB alike.

## Cheaper at 1600p, and the work sizes measured again (2026-12-23)

All GPU ms, 8060S, mains, performance profile. "Match" is the share of the native run's change that is reproduced, over 16 pictures;
in brackets 16 other pictures that were not used to choose.

**Work sizes.** The match jumps with the exact size, so a larger one is often worse. `measured_extent()` holds the sizes that won.
Every frame, 2560x1600, old -> new:

| Preset | Time | Match |
|---|---|---|
| Fast, Foveated | 8.9 -> 8.1 | 49.5 [67.9] -> 59.3 [71.1] % |
| Fast | 12.3 -> 11.0 | 67.3 [81.4] -> 72.2 [80.5] % |
| Balanced, Foveated | 15.8 -> 17.6 | 69.3 [80.3] -> 82.7 [87.9] % |
| High | 27.2 -> 25.6 | 91.5 [94.1] -> 92.5 [93.2] % |

2560x1440: Fast 12.6 -> 11.2, 72.8 -> 81.0 %; High 24.5 -> 23.2, 83.3 -> 92.8 %. Native 2560x1440 has no zero padding and answers
warmer than its neighbours, so 1440p was scored against 2352x1328.

**The frame in the game's own format.** RGBA16F at 2560x1600 is 32 MB, as much as the last-level cache. At 4 bytes a pixel, copy in,
copy out and shrink fell from 0.19 / 0.25 / 0.31 to 0.05 / 0.04 / 0.09. The match stayed within 0.7 points.

**No copy of the last edit.** `edit` and `shown` change places each frame. Byte-identical to copying after 31 moving frames, with a run
over one frame and over two.

**A run over three frames** (`spread = 3`, menu: A third). Against two frames, Fast + Foveated + Steady, moving picture, two scenes:
mean 4.84 -> 4.30; match with the reference within -0.4 .. +1.6 points; frame-to-frame jitter 14-26 % higher at keep 0.85, so keep is 0.87 there, where
it is 9-11 % higher on the slow pan. The light is up to one frame older. Two frames stays the default.

**Tried and dropped:** the network's own history (its patches 15 % calmer, +0.33 ms, no more detail), a 9-point enlargement (no gain),
averaging shifted shrinks (about +1 point).

The 3-pass HDR test's upper brightness limit is now 1.15 per pass instead of 1.15 in all: at 1024x640 three passes brighten a dark, pure
blue patch by 23 %. One and two passes stay within the old limit.

Checks: ctest 24 of 24; validation layer with synchronization validation, 0 messages in 7 runs (two and three frames, settings changed in
the middle of a run, two contexts, HDR10, scRGB, native, the layer with a swapchain recreated).

**Froze Red Dead Redemption at load, fixed the same day.** The game opens in SDR and goes over to HDR while the first network is being
built. The finished SDR network was still used on the HDR frame, `amdnr_record_dispatch` built it anew inside the present call, and
that call holds the layer's queue lock. The next network's build, on the worker thread, held the engine's build lock and waited for the
queue lock: a deadlock (seen in the core dump, both stacks). Now the layer runs a network only on the format it was made for, and the
library refuses another format and never builds while recording. Every earlier test began in the format it ended in. The case is now
`layer_test in.rgba8 2560 1600 --from sdr --space pq --recreate 10 --frames 500`, with the layer on and NR on in its settings: the old
code froze there once its build was held up by 100 ms, and paused for 860 ms without that; the new code's longest frame is 30 ms.

In the game with the fix (HDR10, 2560x1600, about 5 minutes): through the switch and four changes of quality, no failed wait, no GPU
error. The user played on Fast, Foveated, Steady and A third: no complaints, and the flicker on siding and beams is gone.

### Looked for more the same day, nothing kept (2026-12-23)

2560x1600; "match" as above, tuning set [unseen set].

- **Foveation squeezed harder** at a fixed network size (1088x672, so equal cost; picture 1088x672 .. 1600x1000): the middle rises from 66 to
  70 % on the tuning set but goes from 84 to 83 % on the unseen one, the whole frame stays at 57-61 [69-74] %. Against the same network size without
  foveation (57.5 [72.6] %) today's shape is worth +6.5 [+4.5] points in the middle and about nothing over the whole frame.
- **Weaker strength at small sizes:** about 30 of the 42 points missing at Fast, Foveated are broad light (32-pixel means), 12 detail. A strength of 0.7-0.85
  scores higher, but mostly by averaging: on the unseen set the change is as strong as native's (1.00-1.03).
- **Compose, texels read once per 8 x 8 group:** byte-identical, no faster. It takes 0.38 ms, and that is arithmetic.
- **Carrying the edit** takes 0.57 ms, 1.03 ms on frames that fade: motion search 0.07-0.17, holding patch levels (8 taps) 0.17-0.33, the rest
  the fetches. Left alone: those taps are what keeps siding and beams still.
- **Upstream z1e.8's exact variants** (wave ID shared; that plus striped LDS), three alternating rounds: byte-identical, under 1 % either way. Its
  "compact" attention is what this build has already.

### The score in two: missing and wrong (2026-12-23)

`size_test` now splits what the match lacks. Per pixel, with a = the share of native's change that is there: *missing* is (1 - a)^2 of it while a < 1,
everything else is *wrong* (too much, another colour, the other way). match + missing + wrong = 100. Missing makes the effect milder; wrong can show.
2560x1600, tuning set [unseen set], in %; middle = the central 40 x 40 %, rest = all outside it.

| picture, network | match | missing | wrong | middle: match, wrong | rest: match |
|---|---|---|---|---|---|
| 1344x832, 1088x672 (Fast, Foveated) | 58.6 [71.2] | 12.7 [13.2] | 28.7 [15.6] | 65.7 [84.4], 20.9 [7.9] | 56.7 [67.2] |
| 1344x832, 1136x704 | 57.4 [71.1] | 11.0 [11.2] | 31.5 [17.6] | 63.5 [84.1], 25.2 [9.5] | 55.9 [67.2] |
| 1344x832, 1152x720 | 49.8 [67.6] | 8.7 [9.0] | 41.5 [23.4] | 57.6 [79.7], 33.6 [15.1] | 47.8 [63.8] |
| 1344x832, 1232x768 | 54.4 [71.7] | 8.5 [8.2] | 37.1 [20.2] | 57.3 [79.4], 34.0 [15.5] | 53.6 [69.3] |
| 1344x832, 1248x784 | 65.5 [77.5] | 9.2 [8.9] | 25.4 [13.6] | 66.5 [85.4], 23.3 [9.1] | 65.2 [75.0] |
| 1344x832 (Fast) | 72.1 [80.7] | 10.1 [10.3] | 17.8 [9.1] | 73.3 [86.4], 15.0 [6.2] | 71.8 [78.9] |

- **A milder squeeze is dropped:** sizes between today's and plain Fast's are wrong more often, in the middle too, or cost nearly what plain Fast does.
- Plain Fast with A third against Foveated with Half, panning 3 and 12 px a frame: 5.3 against 4.7 ms, slowest 5 % 5.4 against 4.8; the
  carried edit matches more (83-91 against 75-84 %), patches move no more, fine shimmer +7 and -5 % at 3 px, +9 % at 12 px.
- 1216x736 and 1216x768 (no zero padding) collapse to 12 % and below, as item 3 says; the presets cannot pick them, AMDNR_WORK_SIZE can.

## A muzzle flash no longer leaves its colour behind (2026-12-23)

Seen in a recorded play session (Gears of War: E-Day, HDR10): yellow-green traces on dark walls after blue shots, with Half and A third.
An edit made for a frame lit by the flash was laid on the same wall without it; the match went by luminance, in which blue weighs 7 %, and
the holding of the last frame's edit kept the mistake for many frames. Now the colour of the light is kept per 8-pixel block and compared
between the frame an answer was made for, the last frame and this one: what does not fit is held back, what fitted before stays.

Bench: `chain_test --flash x,y` (two bursts of shots over a recorded frame), wrong colour against the full network, Fast, not foveated.

| scene, setting | between shots, before / after | clearly wrong pixels | 3-6 frames after the burst |
| --- | --- | --- | --- |
| g1 All | 0.36 / 0.31 | 0 | 0.35 / 0.30 |
| g1 Half | 0.65 / 0.48 | | 0.73 / 0.47 |
| g1 A third | 0.64 / 0.49 | | 0.92 / 0.48 |
| g2 All | 0.66 / 0.37 | 0.43 / 0.00 % | 0.62 / 0.36 |
| g2 Half | 1.57 / 0.83 | 4.89 / 0.12 % | 1.96 / 0.72 |
| g2 A third | 1.56 / 0.84 | 5.52 / 0.12 % | 2.63 / 0.77 |

Not cured: the shots themselves. A flash of one or two frames is gone before its answer exists, so on Half and A third it shows with the
edit of the wall without it (g2: 1.60 and 1.42 against 0.53 on All).

The first version cost 0.4 ms: eight samples per block around each block pulled nearly all of six full-size images through memory. The mean
edit per block is now kept in small tables (the last frame's falls out of the pass that writes it, an answer's is made once). Fast + Foveated,
2560x1600, panning: Half 5.51 -> 5.49 ms, A third 4.99 -> 5.05 ms. Edit kept: within 0.2 points everywhere, still and panning at 3 and 12
pixels a frame. Patch wobble: the same on one picture, up to 0.004 more on the other (0.026 -> 0.030, pan 12, Half + Foveated).

Second round, after a play session with the fix (12:20, Fast + Half + Foveated on, then NR off, same wall): the blobs are gone, but after a shot
the wall stayed up to 14 % short of blue and took about a third of a second to come back (NR off: 2-3 frames). A stricter limit cured it but
doubled the wobble of a pan (0.030 -> 0.062), moving texture passing for light. Now the mean over 7x7 blocks decides, held to more (0.65-0.9):
settled colour error g2 Half 0.72 -> 0.42, A third 0.77 -> 0.48, All 0.31; patch wobble within 0.001 of the first round's; time the same (5.47, 5.02 ms).

How much NR changes a picture (Fast + Foveated, one frame, mean CIE76 difference / share of pixels over 2.3): six Gears frames with NR off in the
recording (SDR copy) 0.85-1.55 / 4-18 %; Tomb Raider bridge 3.97 / 83 %; Witcher 3 faces 3.37 / 38 %. Native changes the Gears frames no more (0.80-1.10).

The menu now writes Half and A third as 1/2 and 1/3; the setting is the same.

## Limiter, Framerate smoothing, Auto FG (2026-12-23)

`layer_test` in a window at 2560x1600, 165 Hz VRR. No game has been played with it yet.

Limiter, NR on (Fast + Half + Foveated), 300 frames, 1st to 99th percentile: off 5.37-8.95 ms, 60 fps 16.66-16.67, 90 fps 11.11-11.11; 60 with NR off the
same. SDR -> HDR (`--recreate 10 --frames 500`) and back with a limit of 60: no freeze, longest frame 16.7 ms.

With lsfg-vk the pacer must run once per real frame, so our layer has to come first (it does as installed: the user's folder before /usr/share).
Both manifests in one folder came out the other way round, and 40 fps at 2x then took 50 ms a frame: keep them in separate folders in tests.
2x, 3x and 4x at 40 fps: 25.00 ms.

Step 0, a live change of multiplier (2x 3x 2x 4x 2x): with time to spare at 40 fps no frame longer than 25.1 ms; with the GPU full (Balanced, All)
the longest was 49.0 ms. Under 50, so the dwell stays 4 s.

**Auto FG is shelved (owner, 2026-12-25)**: a change of multiplier can take one frame of 49 ms. The code stays, `kAutoFg` in `profile.hpp` is false: no Auto and no Target in the menu
or the app, and a game saved on Auto runs at its fixed multiplier. As it was measured:
Auto FG: Fast for 120 stays at 2x (60 fps, 16.67 ms); Balanced + All for 160 goes 2x, 3x, 4x (24-28 ms); Native + All 4x and short of the target; 20 ms
of CPU work for 120 goes to 3x and an even 25.0 ms. `pacer_test`: no steady load from 4 to 40 ms makes it change more than twice in two minutes.

### Smoothing held GTA 6 far too low (2026-12-24, replaces the rule below for smoothing; Auto FG keeps it)

In play: 32 fps with the GPU at 98 %, mean about 31 ms, slowest 5 % at 39.8 ms. Smoothing took 23, then stayed between 20 and 27: the held GPU
lowers its clock (2126 to 1500-1860 MHz) and still reads 82 % busy, so it never looks idle enough. The recording shows no steadier picture for it.
Now the limit comes from the mean frame + 2 % and 4 % of spare GPU time, rounded; a drop needs two half seconds in a row 10 % too slow.
`pacer_test`, frames as uneven as logged: 31.7 fps free gives 30.3 (was 24.9), 39.6 gives 37.3 (31.0), 62.1 gives 57.5 (46.9). The change from one
frame to the next falls from 4.9, 4.0 and 2.5 ms to 2.6, 1.8 and 1.1; the old rule reached 0.2 and less, and paid a fifth of the frames.

### What smoothing decides

The limit is the smaller of two: GPU time with 8 % spare, and the slowest 5 % of the last 120 frames plus a margin. So a game the CPU limits is held
below its CPU rate and never needs a busy GPU. Down after 1 s of late frames, up after 5 s of a lighter load. AMDNR_PACE_LOG=1 writes a line every 5 s.

Margin, simulated on four kinds of noise (late frames % / fps under the uncapped mean %): even 0.6 / 5.1 with +2 %, 0.0 / 7.8 with +5 %; wandering
3.8 / 8.9 and 1.0 / 11.5; spiky 3.9 / 10.8 and 3.1 / 13.4; the mean + 5 % instead leaves 14-21 % late. A flat 5 % would put a game with its own limit of
30 at 28, so the margin goes from 2 to 5 % with how uneven the frames are.

A held game can hide what limits it (frames queue up during the sleep, the screen, its own frame limit). A rise that is late again within 3 s goes back
to the limit before it, and the next try waits 15 s, then twice as long each time up to 4 minutes. A real slowdown clears the wait.

`gpu_busy_percent` takes 0.07 ms to read, at times 1.8. Read on the presenting thread it made 3.2 % of an even, CPU-limited game's frames late
(0.3 ms of sleep to hide it in); on a thread of its own 0.0 %.

Real runs with `layer_test`, NR off, five minutes:

| Game | Uncapped | Limit | Late |
|---|---|---|---|
| CPU 10 ms, even (30 s, alone) | 98.2 | 95, one decision | 0.0 % |
| CPU 10 ms, uneven, 2 % of frames 40 % longer | 97.0 | 83, one decision | 2.2 % |
| own limit of 30, 90 % CPU, 2 % of frames 40 % longer | 32.8 | 29, one decision | 2.1 % |
| the same on a fixed grid, nothing else running (190 s) | | 29, tries 32 for a second or two | |

A heavy moment of 100 frames: 150 -> 76 -> 149 fps. With the final waiting times (15 s first), 55 s with both side by side: even 95 and 0.0 % late;
own limit of 30 on a grid 29, tries at 5 and about 30 s, back at 29 each time. layer_test waits for the GPU every frame, so "GPU busy near 92 %" is also only shown there, not in a game.

## The project becomes Everlit (2026-12-24)

Layer `VK_LAYER_EVERLIT_neural`, `libVkLayer_everlit.so`, `~/.config/everlit`, `~/.local/share/everlit`, `EVERLIT=1` and `EVERLIT_*`. The old switches
are still read where the new ones aren't set, and the old folders while the installer hasn't moved them. The C library keeps its names. Entries above
stay as they were written.

## The display's refresh rate, and Auto HDR (2026-12-24)

Target and Custom stop at the display's rate (165 here), read on a Wayland connection of our own when a swapchain is made; 240 when unknown.

Auto HDR differs from its brief in one thing. The brief gives the game 8-bit views of the real 10-bit images (a mutable-format swapchain). Then a clear or
a copy by the game writes bits of the wrong format, and frame generation above has to carry the flags along. Here the game gets 8-bit images of our own,
and each is drawn into the real HDR10 image. That costs one extra image per swapchain image and 0.047 ms at 2560x1600.

| Check | Result |
|---|---|
| Colours (`auto_hdr_colours`), paper white 203, peak 600 | half grey 44.0 nits, white 598; worst 1.7 % off the formula (10-bit steps) |
| `auto_hdr`: UNORM, sRGB, a game without the colour space extension, 200 frames each | no validation message, synchronization included |
| SDR to HDR10 with NR on, Auto HDR off and on | no freeze, longest frame 243 and 226 ms (the change itself, display asleep) |
| Switched ten times: alone, with NR (both under validation), with lsfg-vk 2x | ten new swapchains, no message |
| D3D11 (DXVK) under GE-Proton11-17, Wayland | shown in HDR10; X11: not offered, as expected |

DXVK makes its swapchain with flags for present id, wait and timing (0x2C0). They are passed on; refusing them had kept Auto HDR off in every DXVK game.
All of this ran with the display asleep: the picture itself has not been judged by eye, nor in a real game.

## Faster and Fastest (2026-12-24)

Fastest, Foveated had landed on Fast's network size and cost the same. Two fixed sizes replace it, neither foveated: **Faster** 832x528 (16:9: 960x544),
the new default, and **Fastest** 640x384. GPU ms at 2560x1600, SDR, mains, performance profile; match with Native on two sets of 16 pictures:

| | All | 1/2 | 1/3 | Match | Worst picture | Pixels far off |
|---|---|---|---|---|---|---|
| Fast, Foveated (1088x672) | 8.5 | 5.0 | 4.5 | 62 / 51 % | -22 / -76 % | 2.1 / 1.4 % |
| Faster (832x528) | 5.6 | 3.3 | 2.9 | 63 / 51 % | 19 / 11 % | 1.2 / 1.1 % |
| Fastest (640x384) | 4.0 | 2.5 | 2.1 | 47 / 29 % | -24 / -54 % | 2.7 / 2.3 % |
| 576x384 | 3.9 | 2.4 | 2.1 | 46 / 26 % | -6 / -41 % | 2.4 / 2.6 % |
| 512x320 | 3.5 | 2.2 | 1.8 | 33 / 12 % | -62 / -99 % | 3.6 / 3.2 % |

2560x1440, one set: Fast 65 %, 960x544 66 % (5.9 ms), 640x384 49 % (3.8 ms). 1920x1200, one set: 832x528 73 %, 640x384 58 %.
Shimmer on a sliding picture (`chain_test --pan`, 1/2): Faster about like Fast, Fastest about twice as much. Golden gates: Faster 80, Fastest 67.

## Balanced comes down (2026-12-24)

There was nothing between Fast (8.5 ms) and Balanced (19.2 ms). 25 sizes in between, then these on both sets, 2560x1600, whole network each frame:

| Picture, network | ms | Match with Native | Worst picture |
|---|---|---|---|
| 1280x800 | 10.0 | 75 / 62 % | 36 / 19 % |
| **1344x832** | 10.8 | 81 / 72 % | 50 / 49 % |
| 1552x960, 1344x832 (foveated) | 11.0 | 77 / 68 % (middle 84 / 76) | 29 / 8 % |
| 1552x960 | 14.2 | 82 % (first set) | 56 % |
| 1856x1168, 1728x1088 (Balanced before) | 17.8 | 86 / 81 % | 68 / 55 % |

Balanced is now 1344x832, not foveated, on 16:10 and 16:9 screens 2560 to 2880 wide: 11.3 ms on All, 6.5 on 1/2, 5.8 on 1/3. 2560x1440, one set: 84 %, as
good as 1408x800 and a little cheaper. It is what Fast is at 2560x1600 with Foveated off. Smaller screens keep the size they had (1920x1200: 8.8 ms).
Shimmer on a sliding picture is about 15 % below Fast's.

## High comes down to 15.5 ms (2026-12-24)

High cost 23.1 ms, and the Balanced it replaced matched almost as well for 19.2. 17 sizes around 15 ms, then the best on both sets, 2560x1600:

| Picture, network | ms | Match with Native | Worst picture |
|---|---|---|---|
| 1600x896 | 13.3 | 84 / 76 % | 56 / 54 % |
| 1600x960 | 14.1 | 83 / 77 % | 65 / 59 % |
| **1472x1040** | 14.7 | 84 / 78 % | 61 / 60 % |
| 1552x960 | 14.1 | 82 / 76 % | 56 / 51 % |
| 1856x1168, 1552x960 (foveated) | 14.5 | 77 % (first set; middle 85) | 24 % |
| 2112x1328, 1856x1168 (High before) | 21.0 | 86 / 82 % | 66 / 54 % |

High is now 1472x1040, not foveated, on the same screens as Balanced: 15.5 ms on All, 8.8 on 1/2, 8.0 on 1/3. 2560x1440, one set: 87 %. Its shape is not the
screen's; it still matched best at both. Shimmer on a sliding picture is about 23 % below Balanced's. Whole-picture colour differences are in the README;
High before: mean 0.9, 5 % over 2.3, 0.3 % over 5.

## The Look page (2026-12-24)

`amdnr_set_look`: style, light (local tone), detail (local structure), skin, colour. At the defaults the output is byte-identical to the build before
(Native; Faster at 1/2, sliding). `look_test` writes pictures at any look.

**The grade of Natural and Cinematic.** Upstream compiles it for RDNA 4 only; `patches/rdna3-style-grade.patch` puts it in the tuned post block as a shader of
its own, the other 22 unchanged. Match with the RTX 5090 pictures in upstream's `renodx-style-stack` (JPEG noise of the same file, 4.18 codes squared, taken off):

| | Native | Faster |
|---|---|---|
| Standard | 95.5 % | 83.7 % |
| Natural | 96.1 % | 82.7 % |
| Cinematic | 97.3 % | 83.9 % |
| Standard, CC_SMALL_FP8 (about 25 % slower) | 96.6 % | 85.1 % |

The lighter network is not what separates us from NVIDIA's picture, the size is. GPU time at 1920x1080, Faster, All: 5.4 ms Standard, 5.6 Natural, 5.65
Cinematic, 5.5 to 5.7 with any slider moved.

**Limits.** Above 100 % detail takes the light away again (broad change on two street pictures 4.2 at 100 %, 2.7 at 150 %), so it and skin end there.

**Natural's flicker** comes from the network's Natural mode, not from the grade. Mean shimmer, sliding (`chain_test --pan 3`), two street pictures: Standard
0.197 / 0.190; Natural without the grade 0.305 / 0.286; with it 0.247 / 0.248; at 70 % detail 0.205 / 0.210; at **60 %** 0.190 / 0.196 (match with the RTX 5090
90.2 %). Holding the last frame longer (0.93) only gave 0.235.

**Natural in HDR.** The grade dims strong colours by about a quarter on top of what the network takes. `ungrade()` in `amdnr_hdr.comp` gives that back by the
colour's strength, never above the game's own. Luminance left of pure 150 nit red / green / blue: 0.76 / 0.50 / 0.60 before, 0.98 / 0.68 / 0.87 now (Standard
0.95 / 0.78 / 0.83). Green's rest is the network's.

**HDR brightness from the desktop** (`display_light()`, wp_color_management_v1 on a connection of its own). The protocol anchors a PQ signal's 203 nits to the
output's reference white, so paper white is 203 and the peak is max / reference x 203; the desktop's SDR white as paper white would count twice. Here: peak
1100, white 199, so 1122. Changing the brightness while a game runs is not tested yet.

28 of 28 tests, no validation errors with synchronization checks (settings changed mid-run, 2 passes, native, Natural, Auto HDR).

## HUD protection (2026-12-24)

`amdnr_set_hud`, "Protect HUD" on the Picture page, off by default. `amdnr_hud.comp`: a pixel that stands exactly still (one code) on an edge, while over 4 % of
the picture around it changes, scores; enough of it makes it HUD, and the game's own pixels go back there after the network. Proof needed: 20 frames in the
corners and along the top, 30 at the bottom, never in the middle. A tile with HUD on all four sides within a fortieth of the height in tiles is a map's inside.

**Cost** at 2560x1600, Faster, 1/2 per frame: 3.20 ms off, 3.41 on. The first version took 0.92 ms more: the sums around a tile ran on one lane of its
workgroup. They have a pass of their own now, and the frame before is kept in 32 bits a pixel, colours only beside HUD.

**Share of the network's change taken back** (`tests/hud_check.py`, a drawn HUD over films and sliding stills, 1080p, SDR, PQ and scRGB, frame 210): text and
bars 92 to 95 %, text on glass 96 to 100 %, the inside of a map 88 to 92 %. The world more than 24 pixels from the HUD: 0.000 % of its pixels.

**Limits.** Nothing behind the HUD moves (a sky that stands still): not found, 0 % for text there. A number that changes several times a second: 5 to 80 %.
See-through panels keep the network's change, only their text is protected. A real game's HUD is not tested yet.

## Scenery detail and skin detail (2026-12-24)

The menu's Detail and Skin detail (Auto) became two sliders of their own; the network's `local structure` and `skin structure` are what they were, a skin value
equal to the detail gives the same picture to the byte as "as detail" did, and a saved -1 loads as the detail beside it.

**Not used: upstream's SkinProtection** (skin by colour, `skin_weight`). It takes 38 to 49 % of our four test pictures for skin, a street's pavement and a wooden
bridge with it. The network's own sense of skin follows faces and arms.

Shimmer, sliding street, Faster (scenery / skin): 100/100 0.187, 50/100 0.104, 100/50 0.187, 50/50 0.103. No difference in time.

## Game data probe, stage 1 (2026-12-25)

`EVERLIT_GAME_DATA=1`: which of the images a game makes are its depth and its motion? `src/layer/probe.cpp` follows the layout of those that could be (barriers, render
passes, dynamic rendering, in submit order), reads one depth and one motion candidate a frame at present into a 208-wide grid and compares them with the picture and with
the carry step's block motion. Nothing is shown. Unset, none of its functions is handed out. The network's own images never count.

**Lines.** Depth: its steps lie on the picture's edges at least 0.20 more often than chance has it (0 chance, 1 always); an image in a colour format must also be made
of planes (0.40), or the picture's own brightness passes (0.48 on the first line, 0.18 on the second; real linear depth 0.42 and 0.89). Motion: 0.55 of the moving,
textured cells agree with ours (real 0.97, vectors at random 0.17). Locked after 60 good readings, dropped after three bad ones in a row (changed since: "Game data: when to let go"). **Set on the test window only;
no game has been measured yet.**

**Test** (`tests/probe.sh`, a camera through boxes, beside it the picture's brightness, noise, random and constant vectors): right pair locked with D32, D32S8, D16 and
linear R32F, at full and half size, vectors in parts of the frame, of half of it and in pixels, every sign, state through both barriers, render pass and dynamic rendering;
a depth cleared before present reads as flat; wrong ones alone never lock; both dropped when they turn to noise. No validation errors with synchronization checks.
Two faults it found: a frame without a depth candidate was scored as image 0, and an image made anew every frame held up the others' turn.

**Cost** in that window: 15.93 ms a frame off, 15.92 on. Unset, the picture is the installed build's to the byte.

`EVERLIT_GAME_DATA_LOG=<file>`: a line a second (alone, without the probe: only frame times). `EVERLIT_GAME_DATA_DUMP=<folder>`: ten sets of picture, depth, motion.

| Game | Depth candidates | Depth locked? | Alive at present? | Size | Motion candidates | Motion locked? | Share of screen covered | Stable over 5 min? | CPU cost |
|---|---|---|---|---|---|---|---|---|---|
| Red Dead Redemption (2026-12-25, 4 min 39 s, HDR10, 2560x1600, the rules before "Game data: when to let go") | 11 | wrongly: a flat full-size buffer. The real one (D32FS8, two in turn, planes 0.36 to 0.63) was shut out at 44 s, before play | yes | 1707x1067 | 5 | yes, the right one (RG16F, pixels, score 0.67 to 0.88), but used only from 55 to 74 s | 98 % | no: let go at 74 and 88 s, then shut out though right to the end | 70 to 200 ms of a worker thread a second: 7 to 20 % of one core |
| to be played: GTA 6, Gears, RDR again | | | | | | | | | |

### Game data: when to let go (2026-12-25)

The owner's RDR run lost its game data and never got it back. The image was right all along; the rules were wrong. Three misses in a row dropped it, and around the second
loss its checks averaged about 0.53 against a line of 0.55: under the line, not wrong (the wrong images in that game score 0.07 to 0.14). The second loss within an hour then
shut it out for the rest of the run. New rules, two of them the owner's (three answers, two speeds):

- **A check has three answers.** Pass, miss, or can't tell. A still camera, a black or empty picture, a flat depth and a missing motion of our own to compare with say
  nothing and count for nothing. (No vectors at all while the picture moves is a miss: they are wrong for that picture.)
- **Two speeds.** No better than chance (depth under 0.07, motion under 0.25): gone after three checks, about half a second. Only under the line: gone when three quarters of
  the checks of two seconds missed. The locked image is checked every tenth frame, at low frame rates every 160 ms.
- **It comes back.** An image that held for 100 good checks and then failed is let in again after 10 good ones. One that fails sooner needs three times as many each time and
  is shut out for the run after the fourth. This goes by image, so shutting one out leaves the others free.
- **A depth format is no longer taken on trust.** It has to be made of planes too (0.20): in RDR a flat mask with the picture's outlines scored 0.98 and was locked as depth.
- An image with nothing to show for ten seconds makes way for another that has proved itself.
- The log says when and why an image was let go (`let go t= ... wrong | under the line | unreadable`) and marks one that is shut out.

**Tests.** `trust_test` (the rules alone, at 30, 75 and 100 fps). `probe.sh`, six new cases under the validation layer: a pause, a loading screen, a second of half wrong
motion (all kept, in use to the end), half wrong motion that stays (let go), noise that ends (locked again), a mask as depth (never locked). The build before fails three
of them: loading screen, a second of doubt, mask. `ctest` 43 of 43. **Not yet played.**

## Sharpening, a trial (2026-12-25)

**Chosen by the owner from the stills: only Detail.** Picture, the whole-frame CAS pass measured below, is taken out again. The slider is called **Sharpen** (at first "AMD CAS", but what it
does is an unsharp mask on the network's change, not AMD's CAS) and goes to 30 %. `amdnr_set_sharpen(ctx, amount)`, `sharpen` in a game's file, 0 % by default.

The trial: **Picture**: contrast adaptive (CAS) on
the finished frame, before the HUD goes back over it. **Detail**: only the network's change of light, at its own size (it needs the carry step's path, so Steady lighting off
with All per frame takes that path too). At 0 % the frames are the earlier build's to the byte. No validation errors with synchronization checks (switched mid-run, 2 passes, PQ).

| 2560x1600 | Off | Picture 50 % | Detail 50 % |
|---|---|---|---|
| Performance size (832x528) | 5.69 ms | +0.40 | +0.02 |
| Native | 29.8 ms | +0.41 | +0.74 |

(The whole network every frame, so without 1/2 per frame.)

Faster, 1080p, Tomb Raider's bridge / The Witcher's tavern. No original RDR or Gears stills are on this machine.

| | Off | Picture 50 % | Picture 100 % | Detail 50 % | Detail 100 % |
|---|---|---|---|---|---|
| Change of the still, codes | 0 | 0.96 | 3.90 | 0.30 | 0.53 |
| Shimmer, sliding 3 px a frame | 0.217 / 0.163 | 0.254 / 0.183 | 0.343 / 0.244 | 0.297 / 0.226 | 0.375 / 0.284 |
| Sky 1 to 3 px from a dark tree, codes brighter than further out | +12.9 | +19.7 | +31.0 | +9.8 | +7.2 |
| the same at Light 200 % | +17.0 | +23.7 | | +13.1 | |

**The top of the slider.** Shimmer of the finished setting at 1080p, Performance, 1/2 per frame, the same two pictures, and its rise against off:

| Sharpen | 3 px a frame | rise | 12 px a frame | rise |
|---|---|---|---|---|
| Off | 0.217 / 0.163 | | 0.087 / 0.068 | |
| 10 % | 0.232 / 0.175 | +7 / +7 % | 0.089 / 0.071 | +2 / +4 % |
| 20 % | 0.247 / 0.187 | +14 / +15 % | 0.092 / 0.074 | +6 / +9 % |
| **30 %** | 0.263 / 0.200 | +21 / +23 % | 0.095 / 0.077 | +9 / +13 % |
| 40 % | 0.280 / 0.213 | +29 / +31 % | 0.098 / 0.080 | +13 / +18 % |
| 50 % | 0.297 / 0.226 | +37 / +39 % | 0.101 / 0.083 | +16 / +22 % |
| 100 % | 0.375 / 0.284 | +73 / +74 % | 0.115 / 0.098 | +32 / +44 % |

30 % is the last step within a quarter of off. A saved higher value runs at 30 %. The owner has still to confirm it by eye in motion.

**A halo is there before any sharpening** (+12.9 in the first 3 px, +7.0 to 6 px, +0.8 beyond 12): Picture adds to it, Detail takes from it. **Detail makes fine texture
crawl more**, and for a third of Picture's visible effect.

- **HDR sparkle: found and fixed.** Picture at 100 % took bright edges up to 0.30 PQ past their brightest neighbour (the top from 0.76 to 0.98, thousands of nits), as HDR has no
  white to stop at. In HDR it now stays within its neighbours: 0.000 past them. Detail: 0.009 at most.
- **Protect HUD** with either at 100 %: 94 to 96 % of the change on text and bars taken back, SDR and HDR10; `hud_check.py --gate` passes (`HUD_TEST_SHARPEN=1`).
- **Auto HDR**: the layer expands the game's frame first, then the library works on it, sharpening last.

## Highlight colours (2026-12-25)

`tools/highlights.py`: pixels whose brightest channel is above 90 %, network on against off. Drawn lights (flame, neon, a sun) over the tavern, because the stills have few.

| | Hue, mean / worst 1 % | Saturation | 
|---|---|---|
| Bridge, SDR | 3.3 / 20.3 degrees | -0.016 of 0.085 |
| Drawn lights, SDR | 3.5 / 17.9 | -0.017 of 0.157 |
| Drawn lights, Auto HDR 1000 nits | 3.2 / 18.3 | -0.022 of 0.157 |
| Drawn lights, SDR, with the guard | 0.5 / 6.0 | -0.001 |
| Drawn lights, Auto HDR, with the guard | 0.1 / 1.0 | 0.000 |

The network pales everything about this much, not bright things more, and Auto HDR adds nothing to it. But a flame's (255, 208, 85) becomes (255, 209, 117), which can be seen. A
guard is there and **off**: `EVERLIT_KEEP_LIGHTS=1` fades the colour part of the change between 80 and 97 % brightness and keeps its light (`ColourLimit`'s second bit in
`amdnr_hdr.comp`). To be judged in a game: it would change the picture at default settings.

## Leaving out blocks: drop (2026-12-25)

`CC_SMALL_FP8` has 31 blocks, lmxxf's "Original" network 71: a smaller network, not the same one at a smaller size (1 to 2 blocks where the large one has 4 to 8; both have
8 ViT blocks). In the large network's numbering **42, 43 and 46 are not ViT blocks** but the 3rd, 4th and 7th of the 8 C512 decoder blocks (its ViT is 31 to 38). Ours has
two of those, 20 and 21. So both were tried: by position in the ViT stage (13, 14, 17) and by kind (20, 21). In a separate copy, nothing of it is in the library. 2560x1600,
whole network every frame, steady path. "Match" is the share of the full network's change **at the same size** that is kept, over 6 pictures cut from Tomb Raider / 6 from
The Witcher, Gears and RDR (enlarged). The two sets of 16 from 2026-12-24 no longer exist, so these numbers do not compare with that table.

| Left out | Performance size, saved of 5.45 ms | Match | Native, saved of 39.7 ms | Match |
|---|---|---|---|---|
| 13 | 0.1 | 73 / 82 % | 1.0 | 83 / 65 % |
| 14 | 0.1 | 91 / 85 % | 0.8 | 85 / 63 % |
| 17 | 0.2 | 85 / 82 % | 0.8 | 84 / 81 % |
| 13, 14, 17 | 0.5 | 45 / 52 % | 2.3 | 58 / 44 % |
| 20, 21 | 0.1 | 72 / 69 % | 0.8 | 75 / 70 % |
| 12 to 18 | 1.2 | -26 / -26 % | | |

The other single blocks at the Performance size: 11, 12 and 18 break the picture (-53 to 39 %), 15 and 16 cost 9 to 15 %, each for 0.1 to 0.2 ms.

In the further passes only (Performance size, full strength; "match" is the share of what the further passes add):

| Left out in passes 2 and 3 | 2 passes, 10.7 ms | Match | 3 passes, 16.3 ms | Match |
|---|---|---|---|---|
| 13, 14, 17 | -0.5 | 28 / 49 % | -1.2 | 33 / 44 % |
| 20, 21 | -0.1 | 68 / 67 % | none | 66 / 66 % |
| 12 to 18 (one must stay) | -1.3 | -45 / -37 % | -2.4 | -41 / -48 % |

**Drop.** None is nearly free: the best single block costs 9 to 15 % of the change for 2 % of the time. A smaller size saves more for less, and so does Multi-Pass Performance.

## Health probe (2026-12-25)

`tests/health.hpp`: broken values, values over 1.5, the largest and the mean of the network's change; `BENCH_HEALTH=1 nr_bench`, `layer_test --health`, tests `health_*`. Not in
games. Today: 0 broken and 0 over 1.5 on six pictures at 832x528 to 1920x1200 (one of them pure noise), largest 0.33, mean 0.008 to 0.029; in the window SDR 0.39, HDR10 0.15,
scRGB 0.47. A test fails on any broken value or more than 0.01 % over 1.5.

## GPU memory of a network (2026-12-25)

MB, counted at every allocation, 2560x1600; the test's own copies are left out.

| | Weights | Working buffers | Network's images, noise | Our images | All |
|---|---|---|---|---|---|
| Performance | 372 | 126 | 20 | 79 | 597 |
| Performance, 3 passes | 1117 | 378 | 27 | 131 | 1653 |
| Native | 374 | 920 | 48 | 409 | 1751 |
| Native, 3 passes | 1122 | 2760 | 110 | 817 | 4809 |

- **Noise**: a table is part of it, but 3.8 MB (Native 33 MB): lmxxf's 200 MB does not apply. Computing it each frame costs time to save next to nothing.
- **Sharing buffers between blocks**: the engine does it already, 43 MB instead of 201 (Native 320 instead of 1610), before the FP16 copy, which triples both.
- **What would save memory**: the passes run one after the other with the same weights, yet each holds its own. One set of weights saves 745 MB with 3 passes, one set of
  working buffers another 252 MB (Native 1840), and the output would stay the same to the bit. The engine can already hand working buffers to another network; weights need a
  small change in how a network is built. With one pass nothing is saved.
- **Done (2026-12-25): one set of weights for passes of one size**, with what the engine had for it already (`RuntimeConfig::share`, `own_act`). MB the driver holds for `chain_test
  --memory 1`, the test's own copies included, before and after:

  | 2560x1600 | 1 pass | 2 passes | 3 passes |
  |---|---|---|---|
  | Performance | 659 | 1146 | 1633, now 1258 |
  | Native | 1569 | 2897, now 2519 | 4225, now 3470 |

  At Performance the first pass has a size of its own and keeps its copy: 375 MB saved, not the 745 expected above. Lending across sizes would rewrite shared records twice a frame, with
  a spread pass stopped halfway. Working buffers stay one set a pass for the same reason. Frames identical to the byte at every quality with 2 and 3 passes, with Multi-Pass
  Performance, All and 1/3; GPU time unchanged at Performance (7.7 ms), within 2 % at Native; synchronization validation 0, with every setting and the size changed while running.

## Five quality levels (2026-12-25)

Native, Quality (was High), Balanced, Performance (was Faster, the default), Ultra Performance (was Fastest). Fast is no longer offered; the engine's presets are as they were, and the
work sizes identical to the build before on four screens, with Foveated on and off. Old files open at the matching level (Fast at Performance) and are rewritten on the next change.

## Edge guard and Game motion (2026-12-25)

Stages 2 and 3 of the probe: the game's depth and motion guide how the network's light is carried between its runs (`-DGUIDE=1` of `amdnr_reuse.comp`, `amdnr_guide.comp`).
Off without `EVERLIT_GAME_DATA=1`; without data the output is the same to the bit, and the shader without `GUIDE` compiles to the same code as before. `guide_test`: a made-up
scene with known depth and motion, Performance, 1920x1200, mean error against a whole run every frame (all / edges / places just uncovered):

| 1/3 per frame, fast | Error | Reuse passes |
|---|---|---|
| Off | 1.501 / 2.439 / 3.558 | 0.45 ms |
| Edge guard | 1.481 / 2.329 / 2.819 | 0.75 ms |
| Game motion | 1.276 / 2.268 / 2.388 | 0.64 ms |
| Both | 1.255 / 2.209 / 1.918 | 0.85 ms |

Wrong vectors stay within 5 % of Off (the picture is checked against them). Only a made-up scene so far: real games are to be judged by play.

## 1/3 and 1/4 per frame: from which frame rate (2026-12-25)

1/4 is new. GPU time a frame at Performance, 1920x1200, without / with game data: 1/2 2.93 / 3.31 ms, 1/3 2.16 / 2.55, 1/4 1.77 / 2.18.
The rule: 1/3 and 1/4 have to come close to 1/2 **at the same frame rate, both with game data**. The scene of `guide_test` at a camera's normal pace and at three times
that, 24 frames each; how much larger the error over the whole picture is than that of 1/2, normal / fast:

| fps | 1/3 | 1/4 |
|---|---|---|
| 30 | 8 / 26 % | 12 / 30 % |
| 40 | 7 / 22 % | 11 / 33 % |
| 50 | 7 / 15 % | 14 / 32 % |
| **60** | **4 / 10 %** | 11 / 21 % |
| 90 | 3 / 8 % | 6 / 12 % |
| **120** | 3 / 7 % | **4 / 11 %** |
| 165 | 5 / 3 % | 6 / 10 % |

As first built, 1/3 and 1/4 opened from 60 and 120 fps and closed below. **The frame rate rule was taken out the same day**: it changed the schedule during play. The numbers are
guidance for whoever chooses ("Best from about 60 fps" in the tooltip). What stays, by the owner's decision (2026-12-25): without the
game's motion data both are greyed and a saved one runs as 1/2. With it, what is chosen runs at any frame rate until the owner changes it. When the data is lost 1/2 runs at once; a
lost image has to prove itself again from the start before it counts (`shares()` in `layer.cpp`, `probe.cpp`).

- 1/3 without game data against `9edcc78`: identical to the byte (Performance, Balanced, 2 passes, Steady off; sliding picture, 5 frames each).
- `probe_test --caps 30,90,30`: one schedule from where the data is found to the last frame, with 1/3 and with 1/4. Without game data: 1/2 throughout, the saved choice kept.

## Desktop app and "on everywhere" (2026-12-25)

`everlit` (Qt 6, left out where it is missing): one switch for every Steam and Proton game, the games that have run, and each one's settings, through the same files as the menu.
`Settings::wanted_here()` decides per program: the launch option first, then the game's own file, then the switch. Tests: `profile`, `app` (every control, without a screen),
`everywhere` (real windows: who gets the layer, a new game's file, settings made beforehand). Frame generation 3x set beforehand runs at 3x from the first start. Installing and
removing tried in an empty home folder.

## LSFG 4.0 (2026-12-25)

lsfg-vk 2.1.0 (`lsfg-vk-bin`), Everlit's own file for it now also carries `model`, `color_space` and `transfer_function`.

- **Order**: game, Everlit, lsfg-vk. It gets what Everlit presents, so HDR10 where Auto HDR converts an SDR game. The keys come from that swapchain and follow each new one:
  SDR `srgb/srgb`, HDR10 `hdr10/pq`, scRGB `scrgb/linear`. A change is taken in at the first frame and costs one more new swapchain, as a change in the menu does.
- **Version**: older versions refuse a file with unknown keys, so whether the library knows `lsfg-4.0` is read from the library itself, first where the loader looks and then from the
  one that was loaded. With 2.0.0 the file and the scRGB warning are as before, and the page says where to get 2.1.0.
- **No silent fallback**: only the model `default` falls back to 3.1. Asked for 4.0 without its shaders lsfg-vk fails, so Everlit looks for them in `lsfg-vk.dll` (resources 101
  to 163) and otherwise asks for 3.1 and says so on the page. What the file asks for is therefore what runs. Tried with a DLL without them.
- **Generated frames**, captured below lsfg-vk (`tests/shown_layer.cpp`), still picture, brightest value in real and generated frames alike: HDR10 203 nits, scRGB 203 (2.0.0 cut it at
  80), Auto HDR 1122, SDR 255; LSFG 3.1 the same in all three HDR cases. The scRGB warning shows only on older versions.
- Switched 4.0, 3.1, 4.0 in the menu while running: followed at once, Performance off with 4.0 and back as it was with 3.1.

Cost, `lsfg-vk-cli benchmark`, 2560x1600, flow scale 80 %, ms a real frame:

| | 2x | 3x |
|---|---|---|
| LSFG 4.0 | 1.62 | 1.93 |
| LSFG 3.1 | 1.12 | 1.93 |
| LSFG 3.1, Performance | 0.71 | 1.21 |

Default 4.0 (decided 2026-12-25).

Picture, 2x, flow scale 80 %, 1920x1200: every second frame of a clip hidden and compared with what each model made of it (a picture panning one way, a cut-out figure the other,
a still HUD; 24 and 52 pixels a frame). PSNR in dB, higher is closer. With NR on the truth is the full clip with NR on every frame, and real frames alone reach 47 to 48 against it.

| | normal, NR off | fast, NR off | normal, NR on | fast, NR on |
|---|---|---|---|---|
| LSFG 4.0 | 39.7 | 36.9 | 38.8 | 36.6 |
| LSFG 3.1 | 37.2 | 32.4 | 36.7 | 33.6 |
| LSFG 3.1, Performance | 34.9 | 32.6 | 34.8 | 33.0 |

The off and on columns are over different frames of the clip (18 and 13): compare within a column. In the fast turn 3.1 breaks up still HUD text, 4.0 keeps it readable.

- The full `ctest` (42) passes. SDR to HDR10 with 500 frames at 2560x1600, NR and frame generation on, both models and Auto HDR: no freeze, longest frame 39 ms.
- Synchronization validation with lsfg-vk loaded (HDR change, Auto HDR, model switch): no synchronization errors. The only messages are `VkInstanceCreateInfo` and `VkPresentInfoKHR`
  `pNext-pNext`, about private structures lsfg-vk adds itself (types 1280507905 and 1280507907, "LSF").
- The real 2.0.0 package put in place of 2.1.0: no Model row, the old file, and a note in the menu and the app saying where to get 2.1.0.

## The fixed test pictures (2026-12-25)

`tools/bench.py`: two sets in `~/.local/share/everlit/bench/`, their names and SHA-256 in `tests/bench_set.txt`; `match` gives the table for the five quality levels and refuses when a
picture is missing, changed or not in the list (tried). The sets are still to be filled with stills from the owner's games, NR off. Until then the README's match figures stay those of
2026-12-24, whose pictures no longer exist.

## HDR games shown as SDR: fixed (2026-12-25)

Seen by the owner in Red Dead Redemption (Wayland, HDR on in the game): grey blacks, dull whites. The game's swapchain was 10-bit but labelled sRGB, so its HDR10 picture was shown
undecoded, and the network and lsfg-vk took it for SDR too. Cause: since Auto HDR (2026-12-24) the layer hid every HDR format from a game that did not ask for
`VK_EXT_swapchain_colorspace`. RADV offers them to everyone (90 formats, with Everlit 9), and Wine does not ask. The hiding is gone; a game sees what it sees without Everlit.
The test had demanded the hiding. `auto_hdr` now has HDR10 and scRGB without the extension, by themselves and as Wine asks for them: the old layer fails all three, the new one passes,
validation and synchronization 0.

## Kernel project, session 1: the map (2026-12-25)

`docs/BRIEF-kernel-balanced-at-3.5ms.md`. Ultra as shipped, mains, performance profile, GPU idle, Mesa 26.3.3, a barrier and a timestamp after each dispatch. Median of three
rounds (9.702 to 9.786, 4.863 to 4.922). `tools/kernel_map.py`.

| Group | 1344x832 | | 832x528 | |
|---|---|---|---|---|
| Full-resolution blocks | 3.32 ms | 34 % | 1.37 ms | 28 % |
| Persistent Swin | 3.65 | 37 % | 1.67 | 34 % |
| ViT and its neighbours (`gemm*`, `vitattn`) | 2.29 | 24 % | 1.58 | 32 % |
| Split Swin, decoder | 0.47 | 5 % | 0.27 | 5 % |
| Sum | **9.72** | | **4.89** | |

Single `gemm*`, `attn` and `ffwd3` times are not exact: some of those dispatches overlap on purpose, so only their sums count.

**The floor.** The matrix operations alone: counted from the machine code where a kernel has no loops (the six full-resolution ones), from the weights' shapes elsewhere. This GPU
does 6.65 million 16x16x16 ones a millisecond (`wmma_rate`, 54 TFLOPS, by which it ran at about 2.64 GHz). The network runs at the power limit (102 W) and 2.22 GHz on average,
so 5.55 million. Memory is left out: it can overlap, which makes this the kindest floor.

| 1344x832 | now | floor | to win at most | of its time already matrix work |
|---|---|---|---|---|
| pre block | 1.084 ms | 0.630 | 0.45 | 58 % |
| post block | 1.022 | 0.563 | 0.46 | 55 % |
| fswinpds64 | 0.864 | 0.363 | **0.50** | 42 % |
| fswinpup64 | 0.643 | 0.363 | 0.28 | 56 % |
| fswinpds128 | 0.610 | 0.320 | 0.29 | 52 % |
| fswinpup256 | 0.552 | 0.348 | 0.20 | 63 % |
| fswinpup128 | 0.508 | 0.320 | 0.19 | 63 % |
| fswinpds256 | 0.470 | 0.348 | 0.12 | 74 % |
| the other four full-resolution ones | 1.210 | 0.709 | 0.50 | 59 % |
| ViT, together | 2.16 | 1.03 | **1.13** | 48 % |
| Whole network | 9.72 | 5.59 | **4.13 (42 %)** | |

**Gate 1.** 42 % is above the gate's 25 %, so work may go on. **But the goal needs 47 % and is out of reach by this route**: Balanced would not reach 3.5 ms at 1/3 even with no
instruction left but the matrix ones. Half the gap, already a lot, is about 21 %: Balanced near 4.8 ms at 1/3 and 5.3 at 1/2.

The estimate of 22 December that the full-resolution blocks sit four times above their floor was wrong: it counted memory only. The matrix work itself is more than half.

**The loop.** `tools/kernel_try.py`: settings on top of a kernel's own, a hash of every value the network makes compared layer by layer, then times. About ten seconds a try,
0.5 % noise. It passes a harmless change and names the first layer of a wrong one.

| Pre and post block, 1344x832 | pre | post | bytes | |
|---|---|---|---|---|
| NR_ACT_ALT=0 | -0.6 % | -0.3 % | same | noise, dropped |
| NR_ACT_ALT=1 | +0.1 | -0.2 | same | dropped |
| without NR_OP_DWSEL | -0.3 | -0.2 | same | dropped |
| NR_EXPAND_GROUP=2 | 0.0 | +0.2 | same | dropped |
| without NR_PROB_LATE_SHUFFLE | -0.2 | -0.1 | same | dropped |
| without NR_XH_ACC | +0.3 | +0.2 | same | dropped |
| NR_ACT_PAT=5 (pre only) | +0.6 | | same | dropped |
| no e4m3 rounding at all (pre only) | -4.8 | | **different** | not allowed; shows the most that rounding in fewer instructions could give |

Kept: nothing. No source has been rewritten yet; settings have nothing left to give, as on 22 December. Next by the map: `fswinpds64` (least of its time is matrix work, 104
spilled registers) and the ViT, before the full-resolution blocks the brief puts first.

## Kernel project, session 2: the persistent Swin kernels (2026-12-25)

Started on `fswinpds64`; its source is shared, so the other five got the same change. Mains, performance profile, GPU idle.

**Where the time went.** Clock marks at each stage (upstream's `NR_PROF` hook) and the instruction count: matrix and helper instructions together explain about 0.46 of
its 0.86 ms, the rest is stalls. Waiting at barriers is about 1 % each, and the number of workgroups (160 to 1024) changes nothing. What did it was registers: 104 to 112
spilled to memory in each of the six.

| 1344x832, median of 3 interleaved rounds, a barrier after each dispatch | before | after | |
|---|---|---|---|
| fswinpds64 | 0.864 ms | 0.680 | **-21.3 %** |
| fswinpup64 | 0.649 | 0.552 | -14.9 % |
| fswinpds128 | 0.613 | 0.532 | -13.2 % |
| fswinpup128 | 0.515 | 0.473 | -8.2 % |
| fswinpds256 | 0.477 | 0.431 | -9.6 % |
| fswinpup256 | 0.548 | 0.473 | -13.7 % |
| Whole network | 9.76 | 9.26 | **-5.1 %** |

Frame by frame through the runtime, as in a game (kernels overlap; two runs of 350 frames each, median):

| | before | after | | slowest 5 % start at, before / after |
|---|---|---|---|---|
| 1344x832 | 10.20 ms | 9.83 | -3.7 % | 10.50 / 10.10 ms |
| 832x528 | 5.27 | 5.02 | -4.8 % | 5.37 / 5.30 |
| 1440x810 | 11.16 | 10.71 | -4.0 % | 11.44 / 11.02 |

Kept, each with the same bytes in all 106 values and the picture (1344x832, 1088x672, 832x528); steps on `fswinpds64`:

| | so far | |
|---|---|---|
| NR_MLP_STREAM=1 | -16 % | upstream's. Rejected on 22 December for frames over 2 ms late, 1 in 5; not seen again at any of the three sizes |
| NR_PV_STREAM=1 (new, `patches/rdna3-8060s.patch`) | -19 % | P.V follows each query tile's probabilities at once: same products, same order into each sum, 32 live registers for 128 |
| NR_EXPAND_GROUP=2 for 4 | -20 % | no spill left |
| without NR_EXPAND_KLOOP, the two C=64 kernels | -21 % | the loop can be unrolled now that there is room |

Dropped: both rows of each projection in one pass (+0.1 %, noise), other loops kept rolled (-1.8 to +2.3 % alone, nothing on top), NR_EXP_NOHI_HEAD (+2 % slower),
NR_ACT_PAT=0 and NR_QK_TOGETHER=1 on top (within noise). Left alone: the position bias, at most 2.3 % of `fswinpds64` and it needs another layout from the host.

The finished 1920x1080 picture through the library (`tests/tuned_check.py`): identical at all six presets. Median, before and after: Native 18.63 / 17.68 ms,
High 13.02 / 12.34, Balanced 10.85 / 10.37, Fast 7.38 / 7.03, Faster 5.85 / 5.54, Fastest 3.71 / 3.53. Installed, not yet played. Next by the map: the ViT.

## Kernel project, session 3: the ViT (2026-12-25)

Installed 2026-12-25 with session 2, not yet played.

**Kept: `NR_I4_PD=2` in `gemmvqkvnorms4`** (upstream's 4 needs more registers than there are). It read four int4 steps ahead: 256 registers of operands beside
96 of sums, 393 spilled. The kernel alone: 0.463 to 0.204 ms (-56 %, partly work that overlapped). Same bytes in all 106 values at three sizes, same finished picture at six presets.

| Whole network, kernels overlapping, against session 2 | change | |
|---|---|---|
| 1344x832 | **-1.9 %** (+-0.2, 5 rounds) | 9.38 to 9.21 ms |
| 832x528 | **-2.9 %** (+-0.4, 4 rounds) | 4.75 to 4.62 ms |

Frame by frame through the runtime (two runs of 350): no late frames at 1344x832, 832x528 and 1440x810. 1920x1080 presets, median before session 2 and now, from two
runs of `tuned_check.py`: Native 18.63 / 17.21 ms, High 13.02 / 12.18, Balanced 10.85 / 10.12, Fast 7.38 / 6.90, Faster 5.85 / 5.37, Fastest 3.71 / 3.38.

**What is left in the ViT is little.** A timeline of its waves in an ordinary frame (`NR_PROF`), 1344x832, per block after the change:

| Step | us | its matrix work at the GPU's peak rate |
|---|---|---|
| vact4c | 76 | about 61 to 73: near its floor |
| proj4s, then vqkvnorms4 | 102 | about 101: at its floor |
| vitattn | 33 | about 22 with the exponentials |
| projs | 30 | about 18 |

**Session 1's floor for the ViT (1.03 of 2.16 ms) looks wrong**: by this timeline an int4 matrix operation takes about as long as an f16 one, not half. The ViT then has
perhaps 0.2 ms left at best, not 1.13, and the whole network's kindest floor is nearer 6.5 ms than 5.6.

Dropped: `attn` with NR_APIPE=1 (0.0 % on the whole network); NR_I4_PD and NR_PIPE on proj4s, vact4c, projs, projc, vact4 (within noise or slower).

`tools/kernel_whole.py`: the whole network with its kernels overlapping. A kernel's own time can shrink without the network gaining; this decides.

## Kernel project, session 4: the full-resolution blocks (2026-12-25)

**Kept: nothing.** 1344x832, session 3's kernels as the baseline (9.57 ms in all, the six blocks 3.54), a barrier after each dispatch.

What could be won at most, from throwaway builds that give a wrong picture and were never kept (2 rounds):

| Left out | the six blocks | six persistent Swin kernels | whole network |
|---|---|---|---|
| all e4m3 rounding | -7 to -13 % (1 round) | -4 to -16 % | |
| all lane swaps between accumulator and operand | -3 to -5 % | -1 to -3 % | |
| both | -6 to -16 % (0.44 ms) | -5 to -18 % (0.39 ms) | about 0.8 ms, 8 to 9 % |

That is with these helpers free. Any real rewrite still has to round and swap, so it can win only a part of it. The rest is matrix work (55 to 59 % by session 1's count), loads and
the exponentials. No kernel here spills registers, so there is no easy win like those of sessions 2 and 3.

| Tried | time | bytes | |
|---|---|---|---|
| the 448 limit after the rounding, on the packed pair (same result for every f32 >= 0 on the CPU) | 0 to +3 %; Swin 0 to +1 % | same | dropped |
| NR_VOMERGE=1 on fswin32nh, fswindsp32nh | -5.8, -4.1 % | **different** | not allowed |
| NR_OP_DWSEL=1 on fswindsp32nh | -0.8, then +0.2 % over 5 rounds | same | noise, dropped |
| the same on fswinfusedup32 | -0.4 % | same | noise, dropped |
| NR_MLP_STREAM=1; NR_EXPAND_GROUP=1, 2, 8; NR_EXPAND_KLOOP=1; NR_QK_TOGETHER=0; NR_PACKED_DENSE=3; NR_ACT_ALT=1; NR_ACT_HS=2; NR_ACT_PAT=1 | within 0.7 % either way, 1 round | not checked | noise, dropped |

**Gate: stop.** The project gave 6 to 9 % at the 1080p presets, bit for bit. What is left is perhaps 1 to 2 % for a lot of work (an estimate, not measured).

## Outside the network, step 1: the map (2026-12-25)

`docs/BRIEF-outside-the-network.md`. Nothing in the project was changed: a private copy of `amdnr_vk.cpp` with a timestamp after every step, frame by frame through the runtime,
2560x1600, a sliding still picture with a patch moving the other way, session 3's kernels, Steady on, mains, performance profile, GPU idle. Three interleaved rounds of 100 frames, the
median; microseconds per frame, the two frames of a run averaged. The marks cost nothing measurable (3.33 ms a frame with, 3.41 without, one run each). Everything outside at Performance, 1/2, SDR: 948 to
956 in the three rounds. Performance is 832x528. Neither size here is foveated, so foveation was not timed, nor was scRGB.

| Step (1/2 per frame) | size | Perf. SDR | Perf. HDR10 | 1280x800 SDR | 1280x800 HDR10 | MB moved (Perf. SDR, estimate) | those from memory, 234 GB/s |
|---|---|---|---|---|---|---|---|
| **enlargement** | screen | **409** | 474 | 431 | 493 | 40 | 170 |
| **per-pixel carry** | working | **236** | 244 | 536 | 560 | 28 | 120 |
| HDR decode | screen | - | 170 | - | 180 | 33 | 140 |
| motion search, all four | working | 65 | 65 | 125 | 125 | about 1 | 4 |
| shrink | both | 64 | 80 | 82 | 80 | 20 | 85 |
| copy in | screen | 51 | 50 | 47 | 47 | 33 | 140 |
| copy out | screen | 46 | 46 | 45 | 45 | 33 | 140 |
| brightness pyramid | working | 20 | 20 | 40 | 40 | 4 | 17 |
| Steady lighting | working | 19 | 19 | 47 | 46 | 7 | 30 |
| copies for the network | working | 17 | 12 | 34 | 26 | 7 | 30 |
| edit means | working | 11 | 11 | 77 | 77 | 2 | 8 |
| edit from the answer | working | 9 | 9 | 21 | 21 | 7 | 30 |
| patch levels | working | 6 | 6 | 9 | 9 | under 1 | 2 |
| **Outside, in all** | | **953** | **1220** | **1494** | **1752** | | |
| network | | 2474 | 2452 | 4499 | 4493 | | |
| Outside, every frame (All) | | 906 | 1150 | 1463 | 1684 | | |

**The memory floor says little on this chip.** 234 GB/s is a 512 MB buffer copy. Copies of the frame run three times faster than that, and most small steps are at or under it: the
cache and compression hold them. The better floor for the two big steps is the step itself with parts left out (wrong pictures, never kept), Performance SDR:

| Enlargement, 412 to 414 | us | Carry, 238 | us |
|---|---|---|---|
| without reading the 32 samples | 251 | without the last frame's edit | 198 |
| without the 16-tap part | 108 | without the sharp filter | 199 |
| without the colour step | 355 | without the samples that the sharp filter replaces | 193 |
| reads and writes the frame, nothing else | 98 | without the uncovered-places part | 219 |

**Options.** Off, none of them has a pass: Sharpen, Protect HUD, Steady, the highlight guard and game data add nothing. On, at Performance 1/2 SDR: Protect HUD about +220 (learn 152, put
back 30, the shrink after it +34), Sharpen 29, the highlight guard about 13, game data about +600 (making it ready 242, carry +198, enlargement +95, the rest search and means).

**The brief's candidates against the map**

| | at most | |
|---|---|---|
| 1. copies | 97 | only if the enlargement reads and writes the game's own image. The layer has to ask for that usage, and that may slow the game's own drawing: to be measured |
| 2. the older run's search | 0 | needed at the default. With EVERLIT_FADE=0 it runs for nothing (22), and without fading a frame is 36 cheaper |
| 3. samples thrown away | 45 | at both sizes to be confirmed; less where neighbouring blocks move differently |
| 4. steps that are off | 0 | already free |
| 5. merging small passes | a few | they are 10 to 20 each |
| 6. patch levels | 6 | the 0.17 to 0.33 ms in the brief is no longer true |
| 7. tap positions from a table | 2 | not worth it |
| 7. twelve taps, nine | 73, 112 | not identical |
| 8. narrower images | not measured | not identical; reading the samples is about 160 of the enlargement |
| HDR only: cheaper curves in the enlargement | 33 | the decode pass has the same curve |

**Gate: go on, narrowly.** Identical: at most 0.14 ms (copies 97, samples 45). With nine taps about 0.25 ms. That is over the gate's 0.2, but **the goal of 0.3 ms is not
covered by what was measured**; only narrower images, unmeasured, could close the gap. These are ceilings, so real gains will be smaller.

### Outside the network, step 2: the four savings (2026-12-25)

2560x1600, Performance, 1/2 per frame, us a frame, three interleaved rounds. "Identical" = the hash of every finished frame, old library against new.

| Change | Before -> after | Picture | |
|---|---|---|---|
| Skip the light samples that are thrown away | carry 239 -> 245 to 254 | identical, 30 of 30 settings | dropped: not faster |
| Straight on the game's image, no copy in and out | outside 955 -> 867 SDR, 1241 -> 1021 HDR10; with Protect HUD 1408 -> 1237 HDR10 | identical, 60 of 60 | kept, `2b988e6` |
| HDR decode folded into the shrink | decode + shrink 137 -> 306, outside 1024 -> 1183 | identical, 45 of 45 | dropped: slower, sixteen decodes a pixel instead of one |
| A table for the HDR10 curve | outside 1013 -> 990 | not identical | dropped |
| Protect HUD learns half of its tiles a frame, in turns | outside 1215 -> 1208 HDR10, 1009 -> 988 SDR | another mask | dropped: too little; `hud_check.py --gate` not run |
| Game data: a group shares its depth reads | depth 109 -> 109 | identical, 2 of 2 | dropped: not faster |
| Game data in one pass at the network's size, the enlargement reads the depth itself | outside 1453 -> 1406 SDR, 1611 -> 1562 HDR10 | identical, 12 of 12 | kept, `bbe076f` |

- Before the copies went: a game drawing into images with storage usage is as fast as without (within 0.2 %, three formats, two runs each).
- Protect HUD's learning: 118 us, of which 31 stay with the tile pass off and 57 are the pixels' work, so there was never much to win.
- Game data: `guide_test --gate` and `game_data` pass; four ways under validation with synchronization, 0 messages.
- Left out by the owner: the enlargement with 9 samples (0.11 ms), for the halo it risks.

## Performance goes to 896x560 (2026-12-25)

**Old size 832x528, new size 896x560**, on 16:10 screens 2560 to 2880 wide. Elsewhere it stays 832x528 (16:9: 960x544): not measured there. Quality stays 1472x1040, Balanced
1344x832, Ultra Performance 640x384. Chosen by the owner from the pictures.

HDR10, 2560x1600, 1/2 per frame, whole frame. Stills with NR off from three games, turned into HDR10 (RDR 10, Gears of War: E-Day 5, Assassin's Creed Black Flag Resynced 8); match
with Native without Foveated, Standard. Flicker: how much the network's change jumps along the picture's own motion, in clips of the three games, against 832x528.

| Size | ms | RDR | Gears | Black Flag | Flicker, RDR / Gears / Black Flag |
|---|---|---|---|---|---|
| 832x528 | 3.54 | 62 % | 52 % | 61 % | - |
| **896x560** | 3.68 | 66 % | 54 % | 64 % | +2 / +2 / +2 % |
| 1144x704 | 5.04 | 73 % | 59 % | 68 % | +11 / +9 / +8 % |
| 1344x832 (Balanced) | 6.54 | 81 % | 71 % | 76 % | -6 / -6 / -14 % |
| 1472x1040 (Quality) | 8.59 | 86 % | 76 % | 81 % | +6 / -6 / -10 % |
| 1664x1040 | 9.76 | 88 % | 80 % | 83 % | +1 / -11 / -14 % |
| 1728x1088 | 10.11 | 89 % | 79 % | 84 % | +3 / -9 / -12 % |
| Native | 21.1 | 100 % | 100 % | 100 % | |

- Halo beside dark edges, HDR10 codes, 832x528 to 896x560: RDR 8.0 to 7.9, Black Flag 11.6 to 12.6 (Native 6.0 and 14.0).
- 1144x704 flickers most in all three games: nothing at 5 ms. 1664x1040 for Quality: 2 to 4 points for 1.2 ms, not visible in the stills, left alone by the owner.
- `tools/setup.sh` kept old shaders on an update. It now compares `kernels.id` and compiles again when the patches or their settings changed. A build from nothing gave the
  installed kernels: 524 files, all the same.
- `ctest` 43 of 43.

README, times of all five levels: four rounds each, median, both colour spaces. Match by `tools/bench.py match` on the 23 stills (SDR, whole network every frame):

| Quality | Red Dead Redemption (10) | Gears of War: E-Day (5) | Black Flag Resynced (8) |
|---|---|---|---|
| Native, Foveated | 89 % | 84 % | 87 % |
| Quality | 85 % | 80 % | 84 % |
| Balanced | 78 % | 76 % | 79 % |
| Performance (the default) | 64 % | 59 % | 68 % |
| Ultra Performance | 51 % | 32 % | 57 % |

## Ultra Performance: is there a better size? No (2026-12-25)

HDR10, 2560x1600, 1/2 per frame, the 23 stills and the clips of three games as above. Times from one run, 9 or 10 rounds, spread 0.3 to 0.5 ms; 640x384 took 2.64 in the README's run.

| Size | ms | Match, Standard: RDR / Gears / Black Flag | Match, Cinematic | Flicker against 640x384 |
|---|---|---|---|---|
| **640x384 (stays)** | 2.85 | 50 / 29 / 52 % | 55 / 70 / 51 % | - |
| 640x408 | 3.01 | 32 / 30 / 41 % | 53 / 68 / 50 % | +19 / +17 / +29 % |
| 720x456 | 3.37 | 45 / 31 / 48 % | 58 / 71 / 54 % | +18 / +9 / +20 % |
| 768x480 | 3.37 | 48 / 31 / 51 % | 62 / 74 / 60 % | +13 / +7 / +18 % |
| 792x496 | 3.46 | 46 / 29 / 46 % | 65 / 74 / 62 % | +20 / +15 / +25 % |

Nothing between it and Performance (896x560, 3.68 ms) is better in Standard, and all flicker more. 640x384 itself flickers 8 to 13 % more than 896x560.

## Multi-pass for less: what does a second pass add that one pass cannot? (2026-12-26)

`docs/BRIEF-multi-pass-for-less.md`. A measurement, Everlit is unchanged. **Verdict: the third case. The Look controls reproduce little of it; the further passes do work of their own.**

23 stills (RDR 10, Gears of War: E-Day 5, Black Flag Resynced 8), 2560x1600, whole network each frame, Steady lighting off. Further passes at full strength with Keep colours. One pass
at 252 settings of Light (50 to 200 %), Scenery and Skin detail (60 to 200 %), each at every Strength from 0 to 250 %, worked out from the finished pictures; then 48 finer ones around
the best at Performance. One setting for all pictures. Share = 1 - |stand-in - target|^2 / |one pass - target|^2, in the picture's codes. Performance / Balanced:

| Target | Sliders as they are (Strength and details end at 100 %) | HDR10 | SDR | With Strength above 100 % | HDR10 | SDR |
|---|---|---|---|---|---|---|
| 2 passes | Light 150 to 175 %, skin 60 to 100 % | 13 / 18 % | 11 / 13 % | 160 to 165 % | 50 / 52 % | 50 / 51 % |
| 3 passes | Light 175 to 200 %, skin 60 to 80 % | 11 / 14 % | 8 / 9 % | 195 to 235 % | 42 / 44 % | 46 / 47 % |
| 2, Multi-Pass Performance | Light 150 to 175 %, skin 60 to 100 % | 12 / 17 % | 10 / 12 % | 145 to 160 % | 47 / 47 % | 45 / 47 % |
| 3, Multi-Pass Performance | Light 175 to 200 %, skin 60 to 80 % | 13 / 14 % | 11 / 9 % | 175 to 205 % | 42 / 40 % | 44 / 43 % |

- **The measure is fair**: with one pass at 150 % Strength as the target the search returns 150 %, everything else at 100 %, share 100 %, in all four runs.
- Everlit's Strength ends at 100 %; the brief took it to go to 200 %. The right half of the table would need that changed.
- **Broad light (means of 32x32 blocks) and fine detail do not differ much.** Strength above 100 %, 2 passes: HDR10 53 / 41 %, SDR 47 / 52 % at Performance. Today's sliders: broad 17 to
  29 %, fine below 0 (they make the detail worse). So it is not "light yes, detail no" either.
- A setting picked for each picture by itself would reach 54 to 59 % for 2 passes: the limit is the controls, not the one setting for all.
- Crops (face, foliage, armour): two and three passes draw pores, wrinkles and cloth; Strength 160 % darkens the face and greys the sky instead.

| Shimmer, `--pan 3`, 1/2, SDR, Performance | RDR face | Black Flag jungle | Gears face |
|---|---|---|---|
| One pass | 0.175 | 0.256 | 0.133 |
| Stand-in, today's sliders | 0.182 | 0.267 | 0.144 |
| 2 passes / with Multi-Pass Performance | 0.321 / 0.264 | 0.445 / 0.368 | 0.227 / 0.200 |
| 3 passes / with Multi-Pass Performance | 0.496 / 0.374 | 0.654 / 0.509 | 0.351 / 0.300 |

Balanced behaves the same (one pass 0.144 / 0.278 / 0.119, two 0.254 / 0.502 / 0.215, three 0.379 / 0.754 / 0.307).

| Luminance left, HDR10 patches | Red 150 nits | Green 150 | Blue 150 | Dark blue 30 |
|---|---|---|---|---|
| One pass | 0.82 | 0.77 | 0.92 | 1.07 |
| Stand-in, today's sliders | 0.84 | 0.74 | 0.87 | 1.03 |
| Strength 160 % | 0.73 | 0.66 | 0.89 | 1.14 |
| 2 passes | 0.66 | 0.60 | 0.87 | 1.25 |
| 3 passes | 0.56 | 0.50 | 0.84 | 1.38 |

Today's sliders avoid both side effects, Strength 160 % has about half of them.

| GPU ms, 1/2 per frame, SDR, still picture | 1 pass (the stand-in's too) | 2 | 3 | 2, Multi-Pass Performance | 3, Multi-Pass Performance |
|---|---|---|---|---|---|
| Performance | 3.1 | 5.1 | 7.2 | 4.7 | 6.2 |
| Balanced | 5.9 | 9.5 | 13.3 | 8.0 | 10.2 |

**Which of the two ideas:** renewing the further passes less often. Further passes on the middle only would lose too much: in three pictures the middle half of the area holds 50, 49 and
64 % of what the second pass adds, about its share of the area. Renewed at half the rate, two passes should cost about 4.1 ms at Performance and 7.7 at Balanced (one pass plus half of
the second, worked out, not measured): 1.0 and 1.8 ms less than now, but only 0.6 and 0.3 less than Multi-Pass Performance gives already. The risk is ghosting in the carried layer, on
top of shimmer that is 1.7 to 1.8 times one pass's. Nothing built.

## Text and menus: the game's own pixels on its lettering (2026-12-26)

RDR's pause menu came out with changed text, tinted boxes and lifted black. "Protect HUD" cannot learn a menu: nothing moves in it. `amdnr_text.comp` finds lettering in the frame itself,
so from the first one on, with nothing remembered. `amdnr_set_hud`: 1 what stands still while the picture moves (as before), 2 lettering, 3 both. The **Protect HUD** switch is now both;
still off by default, and off it adds no pass.

- **A letter** is a thin stroke of one exact colour with the same kind of edge on both sides (within 1/200 of the height). Gaps in leaves look the same but have the colour of the open sky
  within 5 tiles: left out. **A menu** is a place of exact flat colours with sharp steps between them, or plain black. Where a menu covers most of the screen (from 45 %, wholly at 60 %)
  the whole picture stays the game's. The network runs on all the same, so the load does not step.

HDR10, Performance 896x560, 1/2, Standard, 2560x1600. Change by NR in codes of 1023, mean:

| | Off | On |
|---|---|---|
| RDR pause menu, text and boxes / the black around | 27.9 / 36.3 | 0.0 / 0.0 |
| Six lines of lettering drawn over 23 stills (RDR, Gears, Black Flag) | 3.1 to 7.3 | 0.3 to 1.4 |

- **What it takes from the scene**: 0.00 to 0.33 % of the pixels in 21 of the 23 stills, 0.7 % in the Gears cavern, 1.4 % in RDR's tree against the light (sky between leaves). What RDR loses of
  NR's change (2 to 18 %) is its minimap, 99 to 100 % of it in eight of its ten stills; the tree 85 %, the platform has no map.
- **Shimmer** (`--pan 3`): RDR face 0.175 with and without, with lettering 0.244 -> 0.201; Gears cavern with lettering 0.088 -> 0.058; the tree **0.267 -> 0.310**, the one scene that gets worse.
- **Time**: +0.13 ms in play (Protect HUD's learning alone +0.13, both +0.30). In the menu, where every pixel is flat, +0.50.
- 1080p letters are thinner: with the rule of 1600p only 41 % of the change was taken back, with 4 like neighbours in place of 6 below 1300 lines 89 %.

| Tried | Result | |
|---|---|---|
| Every pixel asked | +0.38 ms | dropped: every second pixel each way finds the same letters for 0.14 |
| Menu parts only, not the whole screen | the red artwork in the corner came out patchy | dropped for the whole-screen rule |
| Strokes of a tile must be of one colour | lettering 52 to 63 % at 1080p, more shimmer on text and tree alike | dropped |

`tests/text_check.py` (SDR, HDR10, scRGB; the first frame): subtitles 89 to 90 % taken back, menu 100 %, bare picture 0.00 to 0.05 % touched. Synchronization validation 0 messages in modes 2
and 3, SDR and HDR10; ctest 46 of 46. Only one real menu was at hand; menus over a moving or blurred game picture are untested, there only the letters and flat boxes are kept.

### Leaves against the sky (2026-12-26)

The gaps deep in a tree were taken for letters: the open sky they show was further off than the 5 tiles that were asked. Now the frame's plain tiles are counted by colour (32 steps each
way), and strokes of a colour that over half a percent of the frame has in plain tiles are sky. A tile is judged by its bright strokes: the gaps, not the branches; the letters, not their outline.
Letters of the sky's own colour (white on a bright sky) would go with them, so those have to prove themselves: in place for 8 frames **while the picture moves**. All other lettering, and
menus, are kept from the first frame as before.

RDR's tree against the light, HDR10 for the pixels, `--pan` for the shimmer:

| | NR alone | Before | Now |
|---|---|---|---|
| Scene touched, outside the minimap | - | 1.08 % | 0.04 % |
| Shimmer, 3 pixels a frame | 0.267 | 0.310 (+16 %) | 0.277 (+4 %) |
| Shimmer, 1 pixel a frame | 0.317 | - | 0.327 (+3 %) |

Six lines of lettering that stand still over a scene sliding 4 pixels a frame, half of them on bright sky (hud_test, HDR10), share of NR's change taken back:

| | First frames | After 20 frames of motion | Stopped again |
|---|---|---|---|
| Tree against the light | 18 % | 77 % | 68 % |
| Grass at sunset | 3 % | 88 % | 89 % |
| Platform | 39 % | 69 % | 71 % |

- **What it costs**: white letters on a sky of the same colour are kept only after 8 frames of motion, and not at all while the camera has not moved. On the 23 stills (no motion) four scenes
  with bright sky keep 1.8 to 3.5 codes of change on their lettering, up to 1.5 on the other nineteen; before it was 0.3 to 1.4 on all.
- Time: +0.17 ms (was +0.13), Protect HUD as a whole +0.30 as before. Synchronization validation 0 messages.
- Dropped: 16 colour steps (took white lettering on bright skies for sky more often); letting a tile through when its strokes are of one exact colour (RDR's sky is too, in patches: shimmer
  0.334); counting stillness at rest (3.6 % of the tree caught as soon as the camera stops).
- `tests/text_check.py` has a drawn tree now; ctest 46 of 46.

### Black bars (2026-12-26)

NR lifts black bars: 47 to 84 codes of 1023, 0.14 to 0.26 nits at the most in their middle, up to 1.0 nit beside the picture. The text protection above kept plain black in tiles of 16
pixels, so the tile the picture's edge falls in was half kept. Now a black pixel in or beside a tile of plain black stays black, to the last one, and the picture beside it is not touched.
The network still runs on the whole screen; running it on the picture only (part 1 of the brief) would step the load whenever bars come and go.

Bars drawn over three stills (RDR face, Gears firelight, Black Flag sky), film 264 px, thin 80 px, pillars 213 px, HDR10, Performance, Protect HUD on: **0.000 nits in all nine**, middle and
edge (before: specks of 0.12 to 0.21, and 0.24 to 0.65 at the edge). Lettering, menu and the 23 stills as before, the tree's shimmer 0.267 -> 0.278. Protect HUD as a whole +0.32 ms (was
+0.30, within the spread of the runs). Synchronization validation 0 messages. `tests/text_check.py` has bars whose edges fall inside a tile. Bars that are not exactly black (dithered, or with
grain over them) are not recognised. ctest 46 of 46.

## The three networks compared at Native, HDR10 (2026-12-26, measured only, nothing changed)

Question: does a network other than Ultra give a better Native picture? Shipped library with a network switch added in a scratch copy.
The big network is `CC_SILVER_AARDWOLD` (NVIDIA 310.8.0), the small one `CC_SMALL_FP8` (310.9.16); neither has our kernel tuning.

Match with NVIDIA's own RTX 5090 output (one portrait, SDR, every frame, not foveated), 1080p / 1440p:

| Network | against NVIDIA's small | against NVIDIA's big |
|---|---|---|
| Ultra (shipped) | 97.3 / 97.4 % | 82.0 / 80.0 % |
| Small, untrimmed | 99.1 / 99.3 % | 83.5 / 80.2 % |
| Big | 67.6 / 78.1 % | 98.8 / 99.1 % |

GPU time, 2560x1600 HDR10, mean of two rounds:

| Network | Native, All | Native, 1/2 | Native, Foveated, 1/2 | Performance, 1/2 |
|---|---|---|---|---|
| Ultra (shipped) | 37.5 ms | 20.9 ms | 16.8 ms | 3.7 ms |
| Small, untrimmed | 48.1 ms | 26.8 ms | 20.5 ms | 4.5 ms |
| Big | 84.9 ms | 44.4 ms | 32.8 ms | 7.1 ms |

23 stills, Native, HDR10, not foveated: Ultra reproduces 95.6 % of the small network's change (Red Dead Redemption 97.0, Black Flag 95.6,
Gears 92.9; lowest 87.5, gears_red_ruins). The big network changes the picture more (mean 13.4 codes of 1023 against 10.5; broad light and
colour 15.1 against 11.1, fine detail 9.8 against 8.6) and is a different look, not a closer one: 61.8 % match with the small network.
At 896x560 it keeps 50 % of its own Native change (Ultra 63 %).

### The big network at Performance and Ultra Performance (2026-12-26, measured only)

2560x1600, HDR10, Standard, Steady on. Each network's match is with its own Native, not foveated, on the 23 stills with the whole network every frame.
Flicker: how much the change jumps along the picture's own motion, 1/2 per frame, six clips of 22 frames (RDR cabin, walk; Gears red, fire; Black Flag storm, swim).

| | Performance: shipped | Performance: big | Ultra Performance: shipped | Ultra Performance: big |
|---|---|---|---|---|
| GPU time, 1/2 | 3.61 ms | 7.05 ms | 2.54 ms | 4.86 ms |
| GPU time, All | 6.03 ms | 12.76 ms | 4.05 ms | 8.69 ms |
| Match with own Native, mean | 63 % | 50 % | 46 % | 31 % |
| RDR / Gears / Black Flag | 66 / 54 / 64 % | 49 / 45 / 55 % | 50 / 29 / 52 % | 33 / 23 / 35 % |
| Worst still | 36 % | -16 % | 11 % | -62 % |
| Flicker per pixel, big against shipped | - | +47 % | - | +53 % |
| Broad light / colour flicker | - | +58 / +59 % | - | +71 / +67 % |
| Flicker as a share of its own change | 10.3 % | 9.9 % | 11.7 % | 10.8 % |

It flickers more because it changes more, not because it is less steady for its strength. Synchronization validation: 0 messages at both sizes, 1/2 and All (8 frames each).
For the big network's 7 ms the shipped one runs Balanced (1344x832, 6.54 ms), which reaches 81 / 71 / 76 % of its Native.

## Game data file, step 5.1: the way across (2026-12-26, a spike; no game run)

**Found: vkd3d-proton's interop interface.** `ID3D12Resource::GetDevice`, `QueryInterface` for `ID3D12DXVKInteropDevice`, `GetVulkanResourceInfo`: the VkImage it gives is the one a layer
sees in `vkCreateImage`, to the bit. Shown with a small Direct3D 12 program of our own (a D32 depth, an RG16F motion image, two more sharing one place in memory) under proton-cachyos 11.0 and
GE-Proton11-17, each in a fresh prefix. Wine hands VkImage through as it is; devices, queues and command buffers it wraps, so those must never be compared.

- **Names set on a resource** reach the layer only with `VKD3D_CONFIG=debug_utils`: not usable by default. **Matching by format and frame** was not needed.
- **The facts of each frame** (scale, jitter, near and far, the cut flag, which images): a block in memory the file allocates, its address handed over once inside a tiny shader module the
  layer recognises. 60 of 60 frames arrived in both Protons. An environment variable set by a Windows DLL does not reach the layer.
- **Open for 5.2 and 5.3:** the test waited for the GPU each frame. A real game records ahead, so each record has to be tied to the frame that uses it; images can be destroyed; their layout
  still has to be followed as the probe does.
- **Direct3D 11 through DXVK:** the same idea through `IDXGIVkInteropSurface`, read in its source only. DXVK may move an image, so it has to be asked every frame.

**The gate is not met.** It names Red Dead Redemption, and that game has no FSR or XeSS DLL to stand in for: only NVIDIA's, with FSR 3 apparently built into the exe. Another game has to be the test.
The spike's sources and logs: `~/.local/share/everlit/bench/scripts/spike51`.

## Game data that holds, step 1.1: Show (2026-12-26)

`EVERLIT_SHOW_GAME_DATA=1`, and a **Show** button in the Look page's Advanced view that works while held: the locked depth in grey (near is bright, seven doublings of distance) and the
locked motion in colour (its way as the hue, its speed as the brightness, half of it at 8 pixels) over the lower half of the screen. `EVERLIT_SHOW_GAME_DATA=#12,#31` shows those of the log's
numbers instead. Nothing is saved. The Performance page has the line `Game data: depth, motion` and how it stands (`none`, `learning`, `known`, `in use`; `resting` comes with 1.4).

Seen in the test window: the real pair is the scene, near end right, with D32, D16 at half size and vectors in pixels; the picture's brightness and random vectors are plainly not. Gone after the
button is let go. Synchronization validation 0 messages, ctest 46 of 46. Not seen yet: a game, and HDR (the conversion is written, the test window is SDR).

## Game data that holds, step 1.2: does it explain the picture? (2026-12-26, test window only)

**Motion, kept.** The last picture, at half size, is moved by the candidate's vectors and compared with this one, beside the same by our own estimate and by none. The score is the share of places
that somebody can explain where the candidate does, and as well as ours. The unit and signs come out of it. It decides now; the old test (agreement with our estimate) stays beside it in the log
as `agrees` until the games have been played, then goes.

| camera | right vectors, old | right vectors, new | wrong ones, new (two images) |
| --- | --- | --- | --- |
| x4 | 0.92 | 0.89 | not noted |
| x10 | 0.72 | 0.86 | not noted |
| x25 | **0.31** (line 0.55) | **0.82** (line 0.60) | not noted |

In the runs before, whose camera flew out of the scene at speed: right 0.90 to 0.95, wrong 0.02 to 0.28 as wired in, up to 0.41 in the first version.

**Depth and motion together, kept in another form than the brief's.** What turning the camera leaves of the motion must go with 1 / distance, by one shift of the camera for the whole picture
(`parallax`): right 0.61 to 0.94, the picture's brightness 0.14 to 0.22, noise 0.00. It passes a depth whose edges cannot be told in a fast scene; the planes test stays required beside it.

**Dropped: the last depth moved by the vectors against this one.** The picture's brightness passed it (0.85 to 0.93) as real depth did, and better than real depth in fast scenes (0.34).
**Not built: which side covers the other.** So which end is near still comes from the bottom of the screen against the top, as before.

Known weak place: an open field with only ground and sky. Its depth has no edges to go by; such a check now counts as doubtful, not as wrong. The camera of `probe_test --speed` had to be kept
among its boxes for this reason.

`probe.sh` 17 of 17 with a new case `fast` (camera x10), `trust_test` with nine new checks, synchronization validation 0 messages. Not measured yet: a real game, and the cost at a game's frame rate (1.5).

## Game data that holds, step 1.3: learn once, then know (2026-12-26, test window only)

A game with no verdict is **learned**: every image is checked, none is used. Decided for depth and motion each by itself after 1500 checks that could tell, 3 minutes of play (only time in which
checks could tell counts, so menus and loading screens do not) and 3 cuts. The image has to be right in at least half of its checks. What is kept, in the game's file: format, size as a share of the
screen, how it is used, its place among its like, and which end is near or how the vectors are written (`depth_image`, `motion_image`, or `none`); `game_data_found` has the scores, the day and the
number of the tests. An older version's entry is not a verdict: that game is learned anew.

**Known:** used from the next cut after the verdict, and from the first frame of every later start. No search any more, only the image and its like. Learned anew once in a run where no such image
turns up in 30 s of play, or it is wrong from the start, or it fails and cannot prove itself again. **Search again** in the Look page's Advanced view clears the verdict; the corner of that page
says `Learning` meanwhile. `EVERLIT_GAME_DATA_LEARN=checks,seconds,cuts` for tests.

Seen: the right two chosen, right in 100 % of their checks and the three wrong ones in 0 %; in use from the first second at the next start; a wrong verdict and one that finds nothing replaced by the
right one. `probe.sh` 21 of 21 (new: `learning`, `learned`, `wrong_known`, `no_such`), `trust_test` with eight more checks, synchronization validation 0 messages.
While learning the network is handed nothing, and nothing handed over is the picture without game data to the bit (`guide_test`). Comparing two whole runs says nothing: two with game data off
differ too, as the network starts at another frame each time.

Open: a game whose depth and vectors stay empty throughout tells nothing, so it goes on learning and never gets the word `none`. The three minutes have not been tried in a game.

ctest on this step: 45 of 46, then `guide_fourth` 3 of 3 by itself on the same build. It failed once with six tests sharing the GPU. That gate has no room: at 1/4 per frame Edge guard may be 1 % further from
every frame's own work over the whole picture, and is (0.924 against 0.915, limit 0.924) while the edges get better. In the failing run all figures were about 0.005 lower; why load should move them is not known.
Nothing it tests was changed here, and the gate is left as it is.

## Game data that holds, step 1.4: health and weight (2026-12-26, test window only)

The known image is checked twice a second, and only on a frame in which the game drew it: in a menu that stops the 3D picture there is nothing to check and nothing changes. The checks lead a **weight**
that scales Edge guard and Game motion and takes 2 s from end to end. Under the line leads it to one half, which is above the 0.3 that 1/3 and 1/4 per frame need.

- **Hard failure:** three checks over a full second no better than chance, or the image destroyed and not made anew within 5 s. Off on that frame, counted, `resting`. Back after 3 s of good
  checks, at a cut or over 5 s. Never shut out for the run.
- **An image made anew at once** (a change of resolution) is no failure; it proves itself the same way.
- **More than 2 failures an hour** (depth or motion, whichever has more; a session under an hour counts as one) are noted in the game's file as `game_data_note = "often lost"`; in the next session
  too, and both verdicts become `unreliable` until Search again. A session without trouble clears the note.

| in the test window | weight |
| --- | --- |
| half of the vectors wrong for 5 s | motion 1 to 0.5, no failure |
| noise for 100 frames | 0 within about a second, 1 again about 10 s later |
| a menu over the game for 180 frames | 1 throughout |
| two motion images in turn | 1 throughout |
| both images made anew | 0, then 1 again after about 9 s |

Two faults found on the way. Before the network's own estimate is there (the first frames), every image of vectors explained the picture perfectly for want of anything to compare with: such checks now
tell nothing. And with two motion images in turn the picture before was never kept at the right moment, so motion would not have been checked at all.

## Game data that holds, step 1.5: what the probe costs (2026-12-26, the test window at 100 fps, mains, performance profile)

| | worker thread, ms a second | of one core |
| --- | --- | --- |
| off | 0 | 0 |
| learning, as first built | 590 to 710 | 65 % |
| **learning, twenty readings a second** | 112 to 142 | 13 % |
| **known** | 2.5 to 3.1 | **0.28 %** (limit 1 %) |

The new tests cost more than the old ones and ran on every frame; twenty a second still make over 3000 in the three minutes a verdict takes at least. A known image is not put through the old
test, and the test of depth and motion together is left out while its edges speak for it. The window's own frame time is the same in all three (10.0 ms, held by its limit; p99 11.4 to 13.8 ms
without a trend). **Still to be measured:** a game's frame time with the probe off, learning and knowing (GTA 6, which its processor holds back).

## Clips of real game data, Part 4 (2026-12-26, the tool; no game recorded yet)

`EVERLIT_GAME_DATA_CLIP=<folder>`: on F9 (`EVERLIT_GAME_DATA_CLIP_KEY`) the next 90 frames in a row of the picture as the game left it, the depth and motion in use and the frame times, at no more than half
the screen's size, never a mixture of two values. A thread of its own writes them and packs them after the last one. zstd is asked for only then, so the layer needs no library a game's container may lack; without
it the clip stays unpacked. It takes about 0.5 GB of memory while it runs. The Performance page says `recording a clip`. It needs a known image: a game that is still learning gives none.
A clip of the test window at 1920x1200: 274 MB, 90 of 90 frames with both, 0 validation messages.

`clip_test <folder>` replays one through the library: how much of what moved the vectors explain (89 to 90 % in the test window), then 1/2, 1/3 and 1/4 without game data, with Edge guard, Game motion and both,
against the network run on every frame, everywhere and at steps in depth, and flicker along the game's motion. About 10 s for a whole clip. Not in it yet: the probe's own checks, Protect HUD, Sky and Distance.
New in ctest: `game_data_clip` (recorded, then replayed). ctest 47 of 47.

## 1/3 and 1/4 without game data, Part 2b (2026-12-26, measured only; nothing built)

**The five recorded clips** (30 to 40 fps, 2560x1600 as HDR10, 22 frames each, Steady on, one busy stretch a clip). Codes of 1023; error against the network on every frame at the same size:

| | everywhere | still | moving edges | uncovered | flicker | match with Native |
| --- | --- | --- | --- | --- | --- | --- |
| Performance, every frame | 0 | 0 | 0 | 0 | 0.59 | |
| Performance 1/2 | 1.41 | 1.38 | 1.06 | 3.51 | 0.64 | 41.7 % |
| Performance 1/3 | 1.86 | 1.72 | 1.43 | 4.13 | 0.70 | 39.6 % |
| Performance 1/4 | 2.16 | 2.03 | 1.71 | 4.49 | 0.77 | 38.6 % |
| Balanced 1/2 | | | | | 0.57 | 58.2 % |
| Balanced 1/3 | | | | | 0.67 | 55.8 % |
| Balanced 1/4 | | | | | 0.78 | 53.0 % |

**`guide_test`'s scene, the same path at every rate** (1280x800). Error at moving edges, and flicker, against the mark, 1/2 at 60 fps:

| | 60 fps | 90 | 120 | 165 |
| --- | --- | --- | --- | --- |
| normal camera, 1/2 | mark | -5 %, -9 % | -5 %, -15 % | -7 %, -21 % |
| 1/3 | +6 %, 0 % | **0 %, -11 %** | -2 %, -17 % | -6 %, -24 % |
| 1/4 | +15 %, +8 % | +4 %, -9 % | **0 %, -16 %** | -3 %, -23 % |
| camera twice as fast, 1/2 | mark | -5 %, -18 % | -8 %, -26 % | -10 %, -32 % |
| 1/3 | +12 %, +37 % | +3 %, -8 % | **-3 %, -23 %** | -6 %, -33 % |
| 1/4 | +19 %, +61 % | +12 %, +12 % | +5 %, -14 % | **-1 %, -29 %** |

So 1/3 is no worse than 1/2 at 60 fps from 90 fps, 120 with a fast camera; 1/4 from 120, 165 with a fast camera. At 30 fps (1920x1200, another path) both are clearly worse than 1/2.

**The same GPU time at 120 fps** (2560x1600, SDR, mains, performance profile), against Native on every frame:

| | GPU | error | edges | flicker |
| --- | --- | --- | --- | --- |
| Performance 1/2 | 3.08 ms | 1.805 | 3.809 | 0.142 |
| Performance 1/4 | 2.00 ms | 1.836 | 3.866 | 0.142 |
| **Balanced 1/4** | 3.38 ms | 1.458 | 3.245 | 0.116 |
| Balanced 1/3 | 4.12 ms | 1.441 | 3.191 | 0.111 |
| Quality 1/4 | 4.48 ms | 1.452 | 3.336 | 0.136 |

Balanced 1/4 is 0.30 ms over Performance 1/2, so it misses the 0.2 ms allowed by 0.1; no preset at 1/3 or 1/4 lies inside it. For that it has 19 % less error, 15 % less at edges and 18 % less flicker.
At the clips' 30 to 40 fps it matches Native 11 points better, with 22 % more flicker. Recommendation: keep 1/4, for 120 fps and up. The owner decides.
`guide_test` now prints flicker along the true motion and the mean GPU time.

## Game data in RDR, Part 2, first session (2026-12-26, 2560x1600, **SDR**, 75 to 115 fps, FSR at 1707x1067)

| | |
| --- | --- |
| candidates | depth 11, motion 5 |
| motion | **found**: RG16F 0.667, in pixels; 0.89, passed 99 % of 634; the other four 0.08 to 0.12, under 1 % |
| depth, first round | found after 4 min 51 s: D32FS8 0.667, 0.47, passed 84 % of 523; the wrong ones 0 % |
| depth, after "Search again" | **turned down, wrongly**: the same image passed 46 %, under the 50 % asked for |
| motion in use | 4 min 30 s: weight 1.00 but for three dips, 0 hard failures |
| worker thread | learning 98 ms a second on average, known 0.7 to 2 ms (0.2 % of a core) |
| clip | 90 of 90 frames, 446 MB, no frame over 16.3 ms; motion only, and little of it |

The clip through `clip_test`, error against every frame: 1/2 0.571 to **0.416** with Game motion, 1/3 0.534 to 0.423, 1/4 0.508 to 0.429; flicker 0.055 to 0.049, 0.051 to 0.048, 0.048 to 0.047.
The owner played at 1/2, 1/3 and 1/4 with the game's motion and saw nothing wrong at 1/4.

**Why depth was turned down.** For about a minute the camera stood, most likely with a menu open. The scene's depth is still drawn then, the picture's edges are the menu's, and every check failed. How well it
went with the camera's motion (0.55 to 0.70, the wrong ones 0.02 to 0.05) was not heard while nothing moved. Now edges that do not fit count only while the picture moves (enough of it for the motion check to judge by, or by the camera's); where the game's motion is known
and tells of none, our own estimate has no say in it. Depth and motion are read from the same frame for that: read apart, a known depth still failed under a menu, 11 times in 12 at 30 fps, now 0 in 12. `probe_test --over`: before, the right image passed 28 % and "none" was written down, and a known one failed hard; now it is found, and keeps its weight.
"None" by an older version's tests is looked into again; what was found stays.

The page: "No game data" only when both are settled; `Learning  ·  depth 12%  ·  motion 11%  ·  scene changes 0 of 3`; Search again asks once more before it forgets, and is not there while something is still learned.
Open: motion's weight fell to 0 for 5 and for 13 seconds, by a wrong check or two with few places to tell by, and came back by itself.

## Game data in RDR, Part 2, second session (2026-12-26, 2560x1600, SDR again, 1/2 and 1/3 per frame)

| | |
| --- | --- |
| depth | **found** after 3 min 43 s: D32FS8 0.667; 0.54, passed **99 %** of 375 (84 and 46 % before the fix); the wrong ones 0 % |
| motion | found after 3 min 51 s: 0.89, 99 % of 662; the wrong ones 1 % or less |
| in use | from the cut at 5:08: depth 90 s, motion 87 s, 0 hard failures; depth's weight down to 0.60 and 0.50 for 2 to 3 s |
| worker thread, known | median 10.0 ms a second, **at the limit of 1 % of a core** (motion alone in the first session: 1 to 2 ms) |
| clips | four, 90 of 90 frames with both, 704 to 808 MB; depth and motion look right in all: riders, trees, fences, a telegraph wire |

The four clips through `clip_test`, means; error against every frame; GPU time roughly, two ran at once:

| | everywhere | at steps in depth | flicker | GPU |
| --- | --- | --- | --- | --- |
| 1/2, no game data | 1.273 | 1.397 | 0.166 | 2.77 ms |
| 1/2, Edge guard | 1.269 | 1.395 | 0.167 | 2.97 ms |
| 1/2, Game motion | 1.226 | **1.272** | 0.166 | 2.93 ms |
| 1/2, both | 1.222 | 1.271 | 0.166 | 3.04 ms |
| 1/3, no game data | 1.330 | 1.443 | 0.168 | 2.01 ms |
| 1/3, both | 1.308 | 1.388 | 0.171 | 2.30 ms |
| 1/4, no game data | 1.419 | 1.518 | 0.173 | 1.63 ms |
| 1/4, both | 1.409 | 1.488 | 0.176 | 1.93 ms |

Game motion takes 9 % off the error at edges at 1/2. **Edge guard does next to nothing in RDR** (0.1 %).

**The owner saw 83 fps fall to about 70 when it came into use**, 2.2 ms a frame. The log: motion alone, first session, the same scene: 11.45 ms before, 11.44 after. Both, second session: 11.9 to 13.7 ms, but at a
cut, so another scene. Depth is the suspect, not proven; the network's own part is about 0.3 ms. Depth was made ready in every frame even with Edge guard at 0: now an image that is not wanted is left alone, so the
switches are a true comparison, and the log holds our GPU time and both switches each second. **Open until it is compared standing in one place.**

**Found and fixed:** motion was known from the first session and yet learned again: RDR makes its images only after the title screen, 16 s were taken for "no such image" (time was counted twice, too). It is still
learned anew after 30 s, for another setting of the game may have changed it, but as soon as the known image turns up it is used, and it stays in the file meanwhile. `probe.sh`: `late`.

## Game data in RDR, Part 2, third session (2026-12-26, 2560x1600, **HDR10**, Performance, 1/2)

Known from the start this time: both in use the second the scene came on, nothing learned, 0 hard failures in 6 min 28 s. The worker thread took 9 ms a second (0.9 % of a core).

What it costs, standing in one place, menu closed. The scene itself went up and down between 12.3 and 14.1 ms every ten seconds or so:

| | frame | our GPU time |
| --- | --- | --- |
| Edge guard and Game motion on (27 s) | 13.28 ms | 3.85 ms |
| Edge guard off (13 s) | 13.10 ms | 3.64 ms |
| both off (17 s) | 12.99 ms | 3.48 ms |
| both on again (34 s) | 13.03 ms | 3.88 ms |

**0.38 ms with both, 0.21 of it Edge guard's**; in the frame time it is lost in the scene's own changes. The fall from 83 to 70 fps in the second session did not come back; it had come at a cut to another scene, the likely cause. Not covered
by it: the probe itself, which watched in all four.

## Every quality level at every rate (2026-12-26, 2560x1600, HDR10, Foveated on, mains, performance profile)

Match with Native: the 23 stills of the test set, the network on every frame. GPU ms: the mean of 48 frames, Steady on, no game data.

| | match | All | 1/2 | 1/3 | 1/4 |
| --- | --- | --- | --- | --- | --- |
| Native | 100 % | 28.5 | 17.0 | 12.7 | 10.4 |
| Quality | 83.5 % | 15.1 | 8.8 | 6.5 | 5.3 |
| Balanced | 81.7 % | 11.4 | 6.7 | 4.9 | 4.1 |
| Performance | 68.4 % | 6.1 | 3.7 | 2.9 | 2.4 |
| Ultra Performance | 51.1 % | 4.1 | 2.7 | 2.1 | 1.8 |

The owner saw shadows get darker at the small sizes. So they do, in the darkest parts (under 1 nit, 12 % of these pictures): against Native, Quality -0.7 %, Balanced -0.1 %, Performance -1.9 %, Ultra
Performance **-5.0 %** light; from 1 to 5 nits Ultra Performance -1.0 %, the others under half a percent. Fine detail there is not lost: contrast in 8x8 places is 7 % higher at Ultra Performance, 2 % at Performance.

## Game data in Gears of War: E-Day, Part 2, first session (2026-12-26, 2560x1600, **HDR10**, 30 fps, Performance, 1/2)

| | |
| --- | --- |
| candidates | depth up to 26 at once, 31 kinds in all; motion 3 |
| motion | **found** after 4 min 23 s: RG16F 0.670; 0.86, passed 93 % of 760 |
| depth | **turned down, wrongly**: D32FS8 0.672 passed 81 %, the best of all, but of 70 checks, and 75 were asked for |
| motion in use | 3 min 50 s, 0 hard failures; the weight often 0.5 to 0.9 for a second or two, once 0 for 10 s |
| worker thread | learning 54 ms a second, known 0.9 ms (0.1 % of a core) |

An image had to have a twentieth of all checks. Where 31 share them each gets about 60. Now it is that or half of the average, whichever is less, never under 20. `trust_test` has the case. "None" is looked into again
(probe 4). Darkness and 30 fps did not keep either from being recognised.
The owner held Show: motion was displayed and right.

## Game data in Gears of War: E-Day, Part 2, second session (2026-12-26, HDR10, about 42 fps, Performance, 1/2): **works**

| | |
| --- | --- |
| motion | known from the start, not learned again |
| depth | **found** after 3 min 29 s with the new rule: R32F 0.670, near is high, passed 79 % of 75 checks (the next best 70 %) |
| in use | from 4 min 29 s, at a scene cut; 253 s until the game closed |
| weight of depth | full 75 s, 0.5 to 1 161 s, under 0.5 17 s (0 for 4 s), mean 0.70 |
| weight of motion | full 231 s, 0.5 to 1 18 s, under 0.5 4 s (never 0), mean 0.97 |
| worker thread, both known | 18 ms a second (1.8 % of a core) |

Depth is at 0.5 so often because its checks come out borderline (`kDoubt`), not wrong. In the clips it is the right image: people, rubble, bars and cables are cut out cleanly where the picture is almost black.

Three clips (70, 81 and 90 frames; the first two ended early, "the disk is behind", every frame kept is whole). `clip_test`, mean of the three, error everywhere / at edges / flicker:

| | no game data | Edge guard | Game motion | both |
| --- | --- | --- | --- | --- |
| 1/2 | 0.574 / 0.716 / 0.124 | 0.576 / 0.682 / 0.126 | 0.485 / 0.631 / 0.119 | 0.488 / **0.621** / 0.120 |
| 1/3 | 0.587 / 0.752 / 0.138 | 0.590 / 0.715 / 0.144 | 0.539 / 0.696 / 0.123 | 0.543 / **0.680** / 0.125 |
| 1/4 | 0.599 / 0.791 / 0.147 | 0.600 / 0.750 / 0.155 | 0.564 / 0.745 / 0.128 | 0.568 / **0.721** / 0.131 |

Edge guard helps at edges here, which it hardly did in RDR; alone it adds a little flicker. The game's vectors explain 82 and 88 % of the places that moved in the two clips with a moving camera (4 % of only 1040 places in the first, where the camera stands still).
Open: the owner's word on the depth side of Show.

## Depth at half strength in Gears: looser checks for a known image, **dropped** (2026-12-26)

Why it happens: the depth in use is a copy (R32F), which must be 40 % planes where a real depth buffer needs 20 %; in the fight clip it is 39.5 % on average, and smoke and blur leave few edges (score 0.07, 0.20 asked for).
In the other two clips every check passes. Log contrast instead of plain brightness changed nothing.

Tried in a replay of `score_depth` on 7 clips (4 RDR, 3 Gears), for an image already known only: planes 30 %, edges measured against those around them, line 0.12. Checks at full strength:

| | now | tried |
| --- | --- | --- |
| right depth, all clips | 70 % | 96 % |
| right depth, the fight | 9 % | 98 % |
| mirrored / shifted by a tenth, the fight | 7 / 9 % | 20 / 27 % |

But the picture does not gain (error everywhere / at edges / flicker, Game motion on):

| | depth off | half | full |
| --- | --- | --- | --- |
| the fight, 1/2 | 0.550 / 0.527 / 0.142 | 0.550 / 0.527 / 0.142 | 0.560 / 0.535 / 0.145 |
| the fight, 1/3 | 0.653 / 0.627 / 0.152 | 0.653 / 0.626 / 0.152 | 0.666 / 0.636 / 0.160 |
| walking and turning, 1/2 | 0.506 / 0.851 / 0.144 | 0.504 / 0.832 / 0.143 | 0.506 / 0.816 / 0.144 |
| walking and turning, 1/3 | 0.554 / 0.914 / 0.148 | 0.552 / 0.888 / 0.147 | 0.555 / 0.860 / 0.148 |

Where the checks are in doubt, full strength is a little worse than half; where it helps, they pass already. One such clip only. No code changed. To be looked at again if something in Part 3 (Sky, Distance) needs the
depth itself to be steady, for then a weight that comes and goes would be seen.

## Learning sooner: depth looked for where the motion is (2026-12-26, the owner's idea)

In RDR and Gears the right depth has exactly the size of the right motion image (1707x1067, 1716x1072), and the motion is ahead early: in RDR 0.88 against 0.23 after a minute, with the verdict at 3 min 51 s.

- Once a motion image is known, or leads (passes 60 % of 20 checks or more), three depth readings of four go to images of its size: in Gears 4 kinds instead of 24. The others share the fourth.
- A verdict after a third of the wait (60 s of play) where one is plainly it. Motion: passes 90 % of 100 checks. Depth: the motion known, of its size, 70 % of 60. No other kind (for depth: of that size) above 35 %.
- As before: three cuts, and where it is not plain the whole wait. Two motions as good as each other, as in Gears' first session, wait.

`trust_test` has ten cases for it; 47/47. The lines come from RDR and Gears alone; not tried in a game yet. Black Flag is the first the rule has not seen; the log says `early` at such a verdict.

## Game data in Black Flag Resynced, first session (2026-12-26, 30 fps, Performance, 1/2): nothing found, and why

Depth "none" after 183 s and 1912 checks; motion still learning after 10 minutes. The game had made about 700 images by then, and both lists were full at 32 all along (Gears and RDR never filled them).

- The list let the **oldest** go, used or not. Now the one unused for longest goes, and it holds 96.
- Images no longer drawn were read as often as the others: a blank one had 48 checks, the four D32FS8 at 0.669 had 4 to 17. Now what was not used for 60 frames is read last.
- "None" was said while one image had passed 3 of its 6 checks. Now one that passes half of 3 checks or more and was asked too seldom keeps the learning open, up to three times the checks.
- The log has `live=` (used lately) and `pushed=` (out of the full list). "None" is looked into again (probe 5).

New in `probe.sh`: `many`, 150 more images of each kind, drawn once and left: before, both lists 32 and nothing found, as in the game; now both are found. `trust_test` has four cases more. 47/47.
Not known: whether the motion can be read. RG16F 0.669 covers 94 % of the picture and scores 0.10. The next session dumps images: `EVERLIT_GAME_DATA_DUMP` with `EVERLIT_GAME_DATA_SURVEY=<second>`,
from which on whatever is read is written, found or not (20 sets of 4 frames in a row, 8 s apart); alone, the dump takes only what already passes. 47/47 with it.

## Game data in Black Flag Resynced, second session (2026-12-26, SDR, 30 fps, Performance, 1/2): **works**

| | |
| --- | --- |
| candidates | lists full at 96; 9 to 32 of each in use at once; 256 depth images pushed out in the session |
| depth | **found** after 3 min 31 s: D32FS8 0.669, near is high, passed 71 % of 120 |
| motion | **found** after 3 min 34 s: RG16F 0.669, passed 91 % of 285 |
| both of one size | 1712x1072, as in RDR and Gears |
| early verdict | no: other images passed more than 35 % too, so the whole wait |
| hard failures | 1, depth, 32 s after it was found (25 good of 69 checks), back at t=281; cause not known |
| weight of depth, t=277 to 537 | mean 0.87, full 172 of 255 s |
| weight of motion | 0 until a cut at about 313 s (just learned, it waits for one); after that nearly always full |
| worker thread, both known | 8 ms a second (0.8 % of a core) |

Looked at in five clips: both are the right images, down to rigging, a ship's wheel and birds in flight. Five clips of 90 whole frames (`ACBlackFlag.exe_20261226_*`): three at sea, two in Havana.
`clip_test`, mean of the five, error everywhere / at edges / flicker:

| | no game data | Edge guard | Game motion | both |
| --- | --- | --- | --- | --- |
| 1/2 | 1.928 / 2.391 / 0.379 | 1.933 / 2.418 / 0.416 | **1.737 / 2.047 / 0.380** | 1.745 / 2.082 / 0.418 |
| 1/3 | 2.036 / 2.508 / 0.434 | 2.038 / 2.514 / 0.459 | **1.888 / 2.250 / 0.397** | 1.888 / 2.256 / 0.425 |
| 1/4 | 2.165 / 2.646 / 0.498 | 2.168 / 2.649 / 0.521 | **2.008 / 2.393 / 0.414** | 2.008 / 2.395 / 0.441 |

Edge guard adds about a tenth of flicker here and gains nothing; at edges it helps a little at sea and harms in Havana. The vectors explain 83 and 89 % of what moved in Havana, 31 to 62 % at sea: the water.
Of three games Edge guard helps in one (Gears). Whether it stays on by default is the owner's to say. Open: the owner's word on Show; a session in HDR.

## Edge guard: where its flicker came from, and off by default (2026-12-26): **fixed, kept as an option**

Twelve clips with depth (RDR 4, Gears 3, Black Flag 5), Performance, 32 frames each, Game motion on in every row. Parts switched off one at a time.

- **The flicker** came from the weights by object in the carry step: where most of what a place reads was another object's, its answer was
  doubted and the blurred light of the surroundings came in, in one frame and not in the next. Edges already restless in the game's own
  picture got no more of it than steady ones, so it is not the game's anti-aliasing shining through.
- **The enlargement** by depth changed nothing that could be measured, in the clips (1280x800) or on the made-up scene at 2560x1600, and cost 0.12 ms.
- Both are taken out. What is left: places that have just come into view are filled from what is as far away, and the sharp reading keeps to one object.

Error against Native at edges / flicker at edges:

| | | without | before | now |
| --- | --- | --- | --- | --- |
| 1/2 | RDR | 2.437 / 0.224 | 2.439 / 0.221 | 2.439 / 0.221 |
| | Gears | 1.236 / 0.160 | 1.234 / 0.159 | 1.229 / 0.154 |
| | Black Flag | 3.591 / 0.467 | 3.610 / 0.531 | 3.585 / 0.455 |
| 1/4 | RDR | 2.513 / 0.220 | 2.512 / 0.217 | 2.512 / 0.217 |
| | Gears | 1.246 / 0.162 | 1.239 / 0.161 | 1.234 / 0.157 |
| | Black Flag | 3.768 / 0.479 | 3.770 / 0.527 | 3.756 / 0.467 |

GPU time of a whole frame, `guide_test`, 2560x1600, Performance, 1/2, alone on the GPU, mean of three:
no game data 3.15 ms, Game motion 3.38, with Edge guard before 3.61, now 3.48. So it costs 0.10 ms instead of 0.23.

Made-up scene, places just uncovered: 2 to 5 % less error, 9 % when moving fast. At edges 0.1 to 1.4 %.
**Verdict (owner):** too little for its cost. Off by default, the slider stays; Game motion stays on. Depth is still looked for: Part 3's Sky and Distance need it.

**Checks.** All 47 tests pass, `guide_fast_third` and `guide_fourth` only when nothing else uses the GPU: beside the window and HUD tests, two runs of the same
frames at 1/3 or 1/4 can come out 1 to 3 codes of 255 apart in up to 6 % of the values. The version before does the same, so it is not this change; at 1/2 it was
not seen. Which pass it comes from is not known. **Open.** Run the `guide_*` tests on an idle GPU.

## Game data, step 3.1: the HUD from motion (2026-12-27): **kept**

Where the game's vector says the scene moves by more than 1.5 pixels, the pixel stands still, and what stood there is not where it should have gone, that is HUD: one
such frame counts as 22 of standing still (`amdnr_hud.comp`, GUIDE). Everything else of the learned mask stays: where HUDs sit, no scene where nothing around
moves, the inside of a map (its rim is now looked for past the lines it draws). Without motion the frames are the same to the bit (`hud_test`, four frames).

| Gate | |
| --- | --- |
| there within 3 frames of the camera moving | **lettering yes**: 92 % of the network's change taken back at frame 3 (learned: 0 %; 77 to 90 % after 2 to 7 s). **A flat bar no**: it shows no edge to tell by and is learned in a second, as before |
| at least the learned mask after 2 s | yes: bars 97.6 against 96.6 %, a map's inside 100 against 94 %, changing numbers 43 against 23 % |
| no more of the scene | none more than 24 pixels from the HUD, as before; within them 9 % of the pixels against 5 % |
| costs less than the 0.13 ms of learning | **0.00 ms more** than learning alone (0.21 ms for all of Protect HUD, 2560x1600, three rounds) |

Six real clips, share of what the learned mask knows at the end that is there at frame 4 / 10 / 30 (learned: 0 / 0 / 0 to 78 %): Gears' subtitles 99.7 / 100 / 100 %; Havana 56 / 59 / 99 %; at sea
3 / 2 / 53 %; RDR's ring 14 / 15 / 15 %, 100 % at 60. In another RDR clip it finds the round map within 3 frames, which the learned mask never does in it. In the fight in Gears the camera stands still at first: 80 % at frame 60 against 5 %.
`clip_test --hud 1`; tests `hud_motion_rgba8`, `hud_motion_pq`. Validation with synchronization checks clean, all 49 tests pass. For the owner's eyes: Protect HUD on, in Gears and RDR.

## Game data, step 3.2: Steady lighting that follows the surface (2026-12-27): **dropped**

Built: the light kept of each 16x16 cell was looked up where its surface was in the last answer, along the game's vectors, instead of at the same place. Twelve clips, 1/2, Performance, Game motion on, 45 frames each;
error against every frame everywhere / at edges / flicker:

| | RDR | Gears | Black Flag |
| --- | --- | --- | --- |
| as it is | 1.011 / 1.180 / 0.1685 | 0.427 / 0.584 / 0.0803 | 1.643 / 1.973 / 0.336 |
| along the vectors | 1.016 / 1.186 / 0.1678 | 0.431 / 0.585 / 0.0800 | 1.646 / 1.967 / 0.336 |
| held longer instead: 0.90 for 0.85 | 1.052 / 1.247 / 0.1665 | 0.419 / 0.598 / 0.0753 | 1.733 / 2.080 / 0.334 |
| 0.94 | 1.123 / 1.350 / 0.1737 | 0.414 / 0.628 / 0.0743 | 1.881 / 2.240 / 0.344 |

Flicker falls by 0.4 % or less, which is nothing. The carry step already holds the light along the same vectors, pixel by pixel, and 1/2 flickers about a quarter as much as a run on every frame does (0.17 against 0.98 in RDR): there is
nothing left here for a coarser step. Holding longer steadies Gears by 6 to 8 % and makes edges lag by 2 to 14 %. No code stays.

## Game data, step 3.3: Sky and Distance (2026-12-27): **kept**

Two rows in the Look page's Advanced view, there only with depth in use, both 100 % by default. Below 100 % the enlargement is another pipeline (`amdnr_hdr.comp`, PASS 3) that takes part of the network's change back by
the game's depth; what the carry step hands on stays whole, so nothing adds up from frame to frame. The sky is the far end of the depth buffer. **Distance**: games count depth from different near planes, so the
place where it begins follows the game: 3.5 doublings of distance beyond the nearest 2 % of what is on screen (averaged over 60 checks), full 3.5 doublings later. That is the farthest third of the range in the clips, not of the picture. Soft
between the network's pixels, both sides of an edge counted.

| Gate | |
| --- | --- |
| at 100 % the same frames | yes, to the bit (two clips, every setting); the old pipeline runs |
| at 50 % the far field flickers less | yes, to 0.51 to 0.64 of what it was in seven of the eight clips that have a far field (0.72 in the one with least of it); the change there falls to 0.50 to 0.61 (0.72) |
| near field untouched | flicker the same to 0.1 %. 0.0001 to 0.39 % of the near places differ, all beside something far |

0.05 to 0.06 ms at 1280x800 with both at 50 %; at 2560x1600 see step 3.5. Through the layer too (`probe_test`): Sky at 0 % leaves the sky as the game drew it, with Edge guard at 0. Four clips have nothing far enough: the sliders do nothing there.
`clip_test --far 1`; validation with synchronization checks clean. For the owner's eyes: both sliders, in Black Flag and RDR.

## Game data, step 3.4: resolution built up over time (2026-12-27): **dropped**

The network's grid shifted by half a pixel of its own from run to run (2 shifts: along both axes; 4: all halves), each answer's change moved back and merged, by the plain mean and weighted by how near a sample's centre is.
First the best case there can be: a picture that stands still, where the runs line up exactly. HDR10, match with Native in %, nothing carried:

| | one run | 2 shifts, mean / weighted | 4 shifts, mean / weighted | next size up |
| --- | --- | --- | --- | --- |
| 23 stills, 2560x1600, Performance 896x560 | 68.4 | 70.0 / 69.0 | **70.6** / 69.8 | 81.7 |
| 26 frames of the 13 clips, 1280x800, 448x280 | 68.4 | 69.8 / 69.1 | **70.2** / 69.6 | 84.8 |

2.2 and 1.8 points of the 5 the gate asks for, and between 4.4 points worse and 8.4 better from picture to picture. Weighting by the samples' places, which is what would bring out finer detail, does worse than the plain mean: the runs do not
hold finer detail in turn, they only disagree with each other a little, and the mean takes the edge off that. Motion can only take away from this (vectors that are not exact, uncovered places, cuts), so moving pictures, flicker and cuts were
not measured, nor `guide_test`'s scene. The next size up gives 13 to 16 points. No code stays.

## Game data, step 3.5: what it costs now (2026-12-27): **goal met, nothing changed**

2560x1600 HDR10, Performance, 1/2 per frame, a timestamp after every step, three interleaved rounds, mains, performance profile, GPU idle. Without game data 3.59 ms a frame. All games so far make depth and motion at about 1707x1067,
so that is the row that counts; at the full screen's size reading them costs twice as much. Microseconds on top of no game data:

| | whole frame | making it ready | search | means | carry | enlargement |
| --- | --- | --- | --- | --- | --- | --- |
| Game motion (the default), images of 1707x1067 | **+195** | 37 | +43 | +7 | +121 | 0 |
| the same, images of 2560x1600 | +230 to 247 | 84 | +47 | +27 | +111 | 0 |
| with Edge guard, 1707x1067 | +268 | 74 | +47 | +23 | +153 | 0 |
| with Sky and Distance at 50 %, 1707x1067 | +295 | 74 | +47 | +23 | +114 | +51 |
| everything and Protect HUD, 2560x1600 | +686 (Protect HUD alone +238) | 178 | +42 | +28 | +160 | +46 |

The brief's 0.55 ms had yesterday's Edge guard in the enlargement (0.10) and a dearer carry, both gone since. **Under 0.3 ms in each of the usual settings**; Edge guard with Sky and Distance together, at render size, was not measured.

Floors, parts left out (wrong pictures, 2560x1600 images): making it ready without reading anything 10 of 84; the carry without the sharp reading along the vectors -20; the carry without the vectors at all 245, so 110 to 160 is what following them
costs. The reading is the game's own images coming from memory: one gather of depth in place of four changes nothing (175 against 177). The three users of 3.1 to 3.3 share one reading: Sky, Distance and Edge guard take the layer the carry made. Only
Protect HUD reads the motion image once more, at the screen's size (+7).

**Step 3.6, motion from depth alone: not started.** It waits for a game with depth and no motion (Spec Ops: The Line).

## Motion faded out during loading screens (2026-12-27): **fixed**

`probe.sh`'s `load` failed now and then: motion back at 0.63 of its weight, not 1, a second after the loading screen. Also in 9994a0c (1 run of 5), so not from Part 3. **Cause:** a check that falls on the very frame the picture cuts to black finds that
the game's motion does not explain it, which nothing does, and says "wrong" once (score 0; 6 runs of 20). All checks after it see black and cannot tell, which left the weight being led to 0 for as long as the screen lasted. **Fix**
(`probe_score.hpp`, `Health::check`): one check that did not pass, followed by one that cannot tell, is taken back. Two in a row are believed as before, and a second of plainly wrong ones still stops the image at once.

After: 20 runs of 20 at 1.00 by the next second, the 6 that had the bad check dipping to 0.85. Three new rules in `trust_test`; `game_data` passes, all 27 cases.

## Picture ideas, 1: shadows keep their light at small sizes (2026-12-27): **dropped, gate missed**

23 stills, HDR10, 2560x1600, whole network on every frame. The game's pixels under 1 nit, their light against Native's: Quality -0.75 %, Balanced -0.13 %, Performance -1.91 %, Ultra Performance -4.98 %, as logged on 2026-12-26.

**Where it comes from: the network.** The same stills shrunk by hand and given to the network at its own size, mean over the stills with enough dark, against Native:

| | light of the shrunk picture | the network's answer to it | what the enlargement adds | whole |
| --- | --- | --- | --- | --- |
| Quality | +0.1 | -3.9 | +3.7 | -0.5 |
| Balanced | +0.1 | -5.0 | +4.4 | -1.3 |
| Performance | -0.1 | -6.5 | +2.6 | -4.2 |
| Ultra Performance | -0.1 | -5.5 | -0.5 | -6.0 |

(percent.) The shrink loses nothing, and shrinking in light instead of in the encoded picture changes the answer by half a percent either way. The network sees less detail and lights the dark less.

**A curve for each level**, fitted on two games and checked on the third; shift under 1 nit before and after, percent:

| checked on | Quality | Balanced | Performance | Ultra Performance |
| --- | --- | --- | --- | --- |
| RDR, by darkness | -0.6 to +0.3 | -1.3 to -1.4 | -2.8 to -1.1 | -8.3 to -4.4 |
| Gears, by darkness | -0.6 to +0.3 | +0.5 to +2.0 | -1.2 to **+3.3** | -3.7 to **+7.2** |
| Black Flag, by darkness | -2.6 to -2.1 | -2.4 to -2.5 | -5.9 to -4.5 | -7.8 to -3.6 |
| RDR, by darkness and by how far the network moved the place | -0.6 to +1.0 | -1.3 to -0.8 | -2.8 to **-0.4** | -8.3 to -1.2 |
| Gears, the same | -0.6 to +0.1 | +0.5 to +1.3 | -1.2 to +1.1 | -3.7 to +1.2 |
| Black Flag, the same | -2.6 to -2.9 | -2.4 to -2.7 | -5.9 to -3.3 | -7.8 to -1.1 |

The gate is 0.5 on every level. The games do not agree: what RDR and Black Flag need is too much for Gears. The second form brings Ultra Performance to about 1 % in all three, does little at Quality and Balanced, and leaves Black Flag at -3.3 % at
Performance. It was only worked out on finished frames, not built, and its effect on local contrast was not measured. No code stays.

## Picture ideas, 2: less halo beside dark edges (2026-12-27): **dropped, gate missed**

Tried in the enlargement: the change kept between the lowest and highest of its four nearest places at the network's size; taken from the pixel's own side of an edge only (a four times stricter weight by brightness, and the nearest one
alone where none fits); both. Halo in HDR10 codes, 23 stills:

| | RDR, Performance | Black Flag, Performance | RDR, Ultra | Black Flag, Ultra | match, Performance / Ultra | contrast in 8x8 places |
| --- | --- | --- | --- | --- | --- | --- |
| **Native** | **6.4** | **12.5** | | | | |
| now | 7.9 | 12.6 | 7.5 | 11.5 | 68.4 / 51.1 | |
| kept between neighbours | 7.9 | 12.4 | 7.6 | 11.0 | 68.3 / 50.8 | -0.1 / -0.3 % |
| own side only | 7.9 | 12.8 | 7.6 | 11.8 | 68.1 / 50.7 | +2.0 / +2.3 % |
| both | 7.9 | 12.8 | 7.6 | 11.8 | 67.6 / 50.1 | +1.9 / +2.1 % |

**The halo is the network's own.** Native, which is not enlarged at all, has 6.4 and 12.5; the enlargement adds 1.5 in RDR and nothing in Black Flag. No enlargement can take a third off, and none of these takes off anything that matters.
Lowering it means taking away from the network's own light beside edges, which moves the picture away from Native. Flicker and time were not measured. No code stays.

## Picture ideas, 3: no banding (2026-12-27): **checked, nothing to fix, nothing built**

23 stills in 8 bits, Performance. A step: a one-code change with flat pixels on both sides, running on for at least 7 of 9 rows or columns.

- **8-bit output:** 381 000 steps in the game's pictures, 337 000 after the network. It does not add any; its fine texture hides some. 15 of 23 pictures have fewer than before.
- **Auto HDR:** a step keeps its size below 60 % light, where nearly all of them are: 0.9 to 1.3 HDR10 codes in the skies, 3 to 4 in dark scenes, the same as in SDR. Above, the stretch makes it up to eight times larger (0.8 to 6.1 codes), which
  concerned one picture, with 272 such pixels (a beach).
- **Looked at:** the three with the most steps (RDR's skies) show no bands, even with contrast raised. The largest steps (RDR's shed, two of Gears) are the game's own, on dark wood and armour, and show only with contrast raised many times over.

What this cannot say: the stills are SDR captures of HDR games. A game made in SDR with a smooth, very bright sky could still show steps under Auto HDR; none was at hand.

## Picture ideas, 4: Subject (2026-12-27): **built, 100 % by default; one figure missed at outlines; the owner decides whether the row stays**

A row in the Look page's Advanced view, with the game's depth in use: up to half again of the network's change on what is nearest. All of it up to 2.5 doublings of distance before the place where Distance begins, none from one doubling before it. Same pass and same depth as Distance.

`clip_test <clip> --near 1`, 40 frames of RDR, Gears and Black Flag, Performance, HDR10 and scRGB. Change and flicker at 150 %, against 100 %:

| places | RDR change, flicker | Gears | Black Flag |
|---|---|---|---|
| near | 1.498, 1.495 | 1.418, 1.273 | 1.499, 1.502 |
| near, at an outline | 1.460, **1.535** | 1.390, 1.350 | 1.475, **1.624** |
| behind, beside a near outline | 1.028, 1.261 | 1.024, 1.247 | 1.053, 1.572 |

- **At 100 %:** 40 of 40 frames the same to the bit, in all three.
- **Far field:** untouched (0 pixels, but for those within seven pixels of something near).
- **Flicker on near parts:** no faster than the change, on 94 to 98 % of them. **Missed at outlines** in RDR (5 % faster) and Black Flag (10 %): the game's depth moves with its jitter there, and the gain with it.
- **Halo:** the background beside a near outline changes 2 to 5 % more, the near side 39 to 48 %.
- **Tried:** the gain by the nearest depth alone. RDR's outlines then pass (1.495, 1.497), Black Flag's do not (1.498, 1.617), and the background beside them flickers more (1.26 to 1.60 in RDR). Not kept.
- **Cost:** 0.1 ms or less, the depth's preparation included. Validation with synchronization: 0 errors.

## Picture ideas, 5: HDR calibration screen (2026-12-27): **built, kept**

**Calibrate** on the HDR page, shown only while the picture goes out in HDR. Over the whole game: a white box on black for Peak, a white page of text beside 18 % grey for Paper white; the slider in hand picks the picture. Done puts the values where the page's own sliders put them and turns Automatic off; the menu key leaves without them.

`ctest -R calibrate` works it by keys over a still picture and reads the frames back below the layer, validation with synchronization on, 0 errors:

- **Codes exact:** box 600, 610, 620 nits on 0, page 203 and 208 nits, grey 18 % of it. The code is worked out on the CPU: the GPU's `pow` put 208 nits one code too low. In scRGB: 203.0 and 36.5 nits.
- **Leaving:** on the frame Done is pressed the game's picture is back, the same to the bit where the values are the same.
- **Until Done:** nothing is processed differently, on 165 frames. With Auto HDR the display is told of the box's brightness while it is shown, or the desktop would dim it.
- **A game with HDR of its own:** only paper white is asked for; its peak is the game's.

Not checked: whether the box really stops getting brighter at the panel's peak. That takes the owner's eyes, and depends on the desktop clipping there.

## Picture ideas, 6: highlight guard stills (2026-12-27): **made; off as before, the owner decides**

`EVERLIT_KEEP_LIGHTS=1` off and on, Performance, Steady, 1/2 a frame. In the test set's bright pictures it gives lights their colour back, not their brightness. Colour strength of the bright places, in %: game, guard off, guard on.

| picture | HDR10 | SDR | what changed |
|---|---|---|---|
| rdr_tree_backlit | 11.7, 11.2, 11.7 | 22.0, 20.5, 22.0 | the pale sky is a touch bluer |
| rdr_horseback_sunset | 25.8, 21.7, 26.2 | 55.2, 52.1, 55.2 | the sunset's yellow is as deep as the game's |
| acbf_beach_cave | 8.0, 6.3, 7.2 | 9.8, 6.7, 9.8 | the sand and the wood in the sun are warmer, less white |
| gears_firelight | 26.1, 23.2, 25.9 | 52.0, 47.6, 51.5 | the shine of the fire on the pipes is more orange |
| acbf_jungle_falls_far | 50.4, 45.7, 51.0 | 57.4, 51.0, 57.4 | the blue sky is as blue as the game's |

Most in any pixel: 12 of 255 in HDR10 (PQ codes over 4), 49 in SDR. The brightness of those places moves by 0.1 points or less, in the SDR jungle by 1.1. No muzzle flash is in the set.

## Picture ideas, 7: grain (2026-12-27): **a trial behind `EVERLIT_GRAIN` (0 to 1), off; the owner decides by eye**

In the enlargement pass, on the signal (PQ in HDR, as encoded in SDR), on the light only, a new pattern each frame. Its spread at 100 % is half of what the network changed there, at most 0.03 of the signal's range.

8 of the 23 stills, Performance, Steady, 1/2 a frame, HDR10 and SDR:

- **At 0:** every frame the same to the bit as without the switch.
- **Follows the change (at 100 %):** 1.0 to 1.5 of 255 where the network changed 2 to 4, 3.3 to 4.1 where it changed 6 to 10, 7.7 at most. At 50 %: half of it.
- **Where it changed nothing:** 1 code at most, which is rounding. **True black:** none.
- **Mean brightness:** moves by 0.02 of 255 or less.
- **Validation with synchronization:** 0 errors, HDR10 and scRGB.

Not covered: the game's HUD stays free of grain only with Protect HUD on, or where the network leaves it alone. In scRGB only validated, not measured.

Recordings for the owner, SDR as the clips are: 10 seconds of RDR and of Gears' fire, Performance and Ultra Performance, at 0, 25, 50 and 100 %. If they are liked: a Grain slider on the Look page, 0 % by default. If not: the switch goes.

## Picture ideas: the owner's decisions (2026-12-28): **all three kept pending his review on a large screen, nothing on by default**

`NOTE-picture-decisions.md`. **Grain** (0 %) and **Highlights** (off) are rows at the end of the Look page and in the desktop app, `grain` and `keep_lights` in a game's file, `amdnr_set_finish` in the
library. **Subject** (100 %) stays in the Advanced view. `EVERLIT_GRAIN` is gone; `EVERLIT_KEEP_LIGHTS` 0 or 1 goes over the setting. All pages of the menu are 77 px higher at 1200 rows, for the two rows.

- **At their defaults the frames are the same to the bit** (70 frames of each clip; HDR10 and scRGB stills), and the default shader has no trial code left in it: grain and the HUD's marks are two variants of their own.
- **HUD left alone by Subject and Grain.** With Protect HUD off, its finder (standing still, lettering, the game's motion) runs unseen while either is on and marks the HUD (`amdnr_hud.comp`, MARKS). A tile that has
  had some of it for a dozen frames counts whole, with the tile beside it: the inside of a map, the gaps between words, a key's box. With Protect HUD on the game's own pixels are there anyway.

Difference of Subject at 150 % to 100 %, on the HUD, codes of 1023:

| | before the change's own mark | tiles too, frame 40 | once settled |
|---|---|---|---|
| RDR minimap | whole map changed | 19 at most, 33 % of it | **0** (frame 44) |
| RDR "Ride horse" | gaps and box changed | 0 | **0** |
| Gears subtitle | its backing changed | 0 | **0** |
| Black Flag "Cancel Follow" / top bar | gaps changed | 15 at most, 4.5 % of it / 32, 16.5 % (frame 44) | **0** (frame 90) |

- **Not from the first frame:** lettering is exact at once, the rest takes about a second to be known. A subtitle that has just come up has the change between its letters for a dozen frames.
- **The scene keeps it:** change on near parts at 150 % x1.45 (RDR, whose map lies on the nearest rider), 1.41 (Gears), 1.50 (Black Flag), over 44 frames. Flicker there x1.63, 1.23, 1.51: RDR's is above its change (1.50 before), as the map's place is learned in those frames.
- **Tried:** tiles from their first frame on. Paving in Havana was taken for HUD for a moment and left dark squares in the change. Dropped for the dozen frames.
- **Cost:** 0.1 to 0.35 ms for Subject, 0.23 to 0.28 ms for Grain, the finder in both. **Wrong, corrected 2026-12-29:** at 2560x1600 they were 0.98 and 0.77 ms ("Grain and Subject for less").
- **Found on the way:** with depth in use, very strong colours were cut at BT.709's edge even where nothing was taken or added (35 of 1023 in RDR's red menu; Sky and Distance too). Fixed: far places changed 0.77 -> 0.0000 %.

**Grain in scRGB, measured as HDR10 was** (8 stills, both in PQ codes of 255):

| | HDR10 | scRGB |
|---|---|---|
| spread at 100 % (50 %), over the 8 | 0.85 to 2.82 (0.43 to 1.41) | 0.94 to 2.72 (0.47 to 1.36) |
| where the network changed 2 to 4 / 6 to 10 / 16 to 30 | 1.4 to 1.5 / 3.5 to 3.9 / 2.7 to 7.7 | 1.4 to 1.5 / 3.5 to 3.8 / 2.7 to 7.6 |
| mean brightness, most | 0.002 | 0.003 |
| unchanged places / true black, most | 0.25 (one code) / 0 | 0.19 / 0.01 |

Validation with synchronization: 0 messages in HDR10 and SDR, with and without Protect HUD, Subject and Grain and Highlights on. For the owner's eyes: all three, on the large screen.

**The suite, 49 tests in three parts at once:** `guide_fast_third` and `guide_fourth` failed ("no data: DIFFERENT"), and so they did with the version before. The carry step starts over after 250 ms without a frame,
and a loaded machine made this test wait longer than that between two. With the limit at 25 ms it fails alone too, at 60 s it passes with three at once: `guide_test` and `clip_test` set it now, as `chain_test` did. All pass.

**Dropped by the owner:** the network on the picture only where a film's black bars are (part 1 of `BRIEF-hud-bars-auto-quality.md`). It would make the load step when bars come and go.

## Controller, A: the menu by a pad (2026-12-28): **built and tested by simulated pads; checked by hand in RDR by the owner (the pad is kept from the game while the menu is open), then in GTA 6 and Spec Ops: The Line too: closed**

`BRIEF-controller-input-file-1200.md`, part A. `src/layer/pads.cpp` reads every pad from evdev on a thread of its own; a frame only takes what has come in (0.03 ms at most). No new library.

- **Several pads are one:** a button is down while it is down on any of them, so Steam's virtual pad beside the real one it copies does not press twice. A pad pulled out lets go of what it held.
- **Stick:** a direction from 60 % of the way, until it is back under 40 %; one at a time; both axes judged once a report is whole.
- **Moves go over the controls as drawn,** row by row, not by ImGui's own choice, which can pass over a switch at the right when it comes from a button at the left. Left and right change a slider by one step at once; held for half a second it runs, all of it in 2.5 s.
- **One mark for pad and keyboard:** a white line round the control and one at the start of its row. The hint in the footer follows what was used last.
- **Hotkeys page:** "Open by pad", Select + Start or Select (`pad_menu = "select"` in config.toml). "Open menu" and "On or off" take a pad's button too: X, Y, stick clicks, Guide, paddles; not those the menu is worked with.
- A pad is read whoever has the keyboard, so presses count only while the game's window has it. Buttons held as the menu opens do nothing until let go.

`ctest -R pad`: **pad_reader** (24 checks against pads made with uinput: late plugging, trembling stick, each button of the gesture alone, too short, once per hold, two pads, pulled out while held, back in) and
**pad_menu** (validation with synchronization, 0 messages): controls reached Picture 21 of 21, Look 21, Advanced 18, Multi-Pass 16, LSFG 10, HDR 15, Calibrate 3, Limiter 18 with Custom, Performance 10, Hotkeys 14.
LSFG's own rows are grey there, without its files in the test's folder. Also: Show for 30 frames of 30 with A held, Calibrate left by B with its values unchanged and the mark back on its button, a pad's button bound and used, settings saved.

**Found by the tests:** a leaning stick gave two directions; Calibrate opened on its second control; Show lasted one frame, since ImGui's Enter is a press only (A is its Space now).

## Controller, B: input kept from the game while the menu is open (2026-12-28): **works for pads, and for keyboard and mouse under X11 and XWayland; not for keyboard and mouse in native Wayland windows. RDR and a second game wait for the owner**

**The proof,** in an X server of its own (gamescope without a screen), with a stand-in and then a Windows program under Proton's Wine (GE-Proton 11-17) that reads keys, clicks, movement and raw input with the pointer clipped:

| what is taken | keys, clicks, movement | raw input (looking round) | the game's focus | while the game holds the pointer |
|---|---|---|---|---|
| the master pointer and keyboard (the brief's lead) | stopped | **still comes**: XInput 2.1 and later give it to everyone | lost | refused |
| the slave devices that work them | stopped | **stopped** | kept | works |
| a pad, EVIOCGRAB | - | stopped for every other reader | - | - |

- **So the slave devices are taken.** The Windows program saw nothing at all in the 2.5 s they were held, and was not deactivated. A program that asks for raw events of *all* devices, not of the masters, still gets raw ones.
- **Native Wayland windows (`PROTON_ENABLE_WAYLAND=1`): keyboard and mouse reach the game as before.** We are a guest on the game's own connection; libwayland gives no way to find its keyboard and pointer or to hold an event back.
  A surface of ours that takes the keyboard would take the focus from the game. The pad is kept from the game there too, as it does not come over Wayland.
- **Something held as the taking starts stays down for good** (A repeated for 5 s in the Windows program). A pad's buttons and sticks are therefore let go on its behalf first, which every reader gets; keyboard and mouse
  cannot be, so each is taken once nothing on it is down: with W held the game goes on walking, and hears it end.

**Built** (`input.cpp`, `pads.cpp`): taken on the opening frame, given back on closing once what closed it is let go (half a second at most); at once when the window loses the keyboard; a second after the last frame, by a thread
that sleeps while no menu is open; by the system when the game dies. Alt+Tab and the Super key give keyboard and mouse back first, for an X11 desktop that could not hear them. `EVERLIT_INPUT_GRAB=0` turns it off. libxcb-xinput is loaded when it is there, not needed.

`ctest -R pad_and_keys_grab`, all pass: nothing while open and the menu worked by it, shared before and after, W and A held while opening, no key left down, another window taking the keyboard, killed with it open (a window behind
gets the same 3 keys and 6 raw events as after a kill with it closed), no frame for 1.5 s and taken again after, the switch.
**Found by the tests:** a program that had opened the menu hung as it exited: the C++ runtime waits for the thread that watches. What that thread uses is never destroyed now.

**Not covered:** keyboard and mouse in native Wayland windows; pads read past evdev, by hidraw (PlayStation and Switch pads with SDL's own drivers, in Proton for some) or by Steam's own interface (games built on Steam Input): from how they work, not measured.
With Steam Input on, the virtual pad is an evdev one like any other. The owner's GameSir pad has no hidraw.

## Game data file, C1: the test game (2026-12-28): **Black Flag**

All installed games with an FSR 3.1 or later or XeSS file for Direct3D 12, in the Steam libraries and beside them (files only looked at):

| Game | FSR | XeSS | Anti-cheat in the folder |
|---|---|---|---|
| **AC Black Flag Resynced** | loader 2.1.0, upscaler 4.0.3 | 2.0.2 | none seen |
| Gears of War E-Day | loader 2.3.0, upscaler 4.1.2 | 2.0.2 | **Easy Anti-Cheat** |
| GTA 6 | upscaler 3.1.5, Xbox files, not Direct3D 12 ones | - | none seen |
| Alien Rogue Incursion | 1.0.1.41314 (one file) | - | none seen |
| Blades of Fire | 1.0.1.39157 (one file) | 1.3.1 | none seen |
| Control Resonant | loader 2.3.0, upscaler 4.1.1 | - | none seen |
| Kingdom Come Deliverance 2 | loader 1.0.2, upscaler 4.0.2 | 2.0.1 | none seen |
| Metro 2033 Redux | 1.0.1.41314 (one file) | - | none seen |
| Mortal Shell II | upscaler 4.0.3 | - | none seen |
| Resident Evil Requiem | loader 2.1.0, upscaler 4.0.3 | 2.0.2 | none seen |
| The Blood of Dawnwalker | loader 2.3.0, upscaler 4.1.1 | 2.0.2 | none seen |

NVIDIA's files only, or none: 007 First Light, Aliens Fireteam Elite 2, Dead Space, Red Dead Redemption, Uncharted, and the rest. Of the owner's test games Gears is out for its anti-cheat and GTA 6 for its files; Black Flag has the file to stand in for, `amd_fidelityfx_loader_dx12.dll`.

## Game data file, C2 to C4: built and tested without a game (2026-12-28)

`src/gamefile` (built with `-DEVERLIT_GAME_FILE=ON`, mingw-w64): `amd_fidelityfx.dll` stands in for FSR 3.1's one file and for SDK 2's loader, `libxess.dll` for XeSS 1.3 to 2.0. The tests' own Direct3D 12 game (`tests/gamefile/game.cpp`) runs under Proton's Wine in our own prefix; Black Flag itself has **not** been started with it, and no game's folder was written to.

What the spike had left open:
- **Each record tied to its frame.** While the upscaler's own work is recorded, its thread is marked in the block (by its TEB). The layer sees that thread record barriers, so it knows the command buffer, and the record is this frame's when that command buffer goes to the queue. The game records a frame ahead in the tests: the newest record is then the next frame's, and the right one is used all the same.
- **Images destroyed:** the probe's own list is used, so a destroyed one is waited for and forgotten; one made after the record, under the same handle, is refused.
- **Layouts** are followed as the probe follows them. With the file up to 512 images of a kind are followed in place of 96, for any of them may be named.

| Test | Result |
|---|---|
| The game sees no difference (picture to the byte, all calls with the same contents and answers) | FSR 125 calls, unknown version 125, XeSS 85: the same |
| AMD's own FSR file (Black Flag's, 2.1 / 4.0.3) behind ours | 40 frames, picture to the byte the same |
| Intel's own XeSS file (2.0.2) behind ours | runs, every frame its own record |
| Original missing | answers with an error, the game goes on |
| Every frame its own record and images: plain, a frame ahead with two pairs of images, images made anew every 20 frames | 60, 60 and 120 frames, none wrong; 600 with the network at work |
| Unknown version | nothing is read: 0 records |
| Upscaler switched off while playing / never on | after 10 s the probe takes over / the app says "Turn on FSR or XeSS in the game." |
| The probe marked against the file | the same images, the same end near, the same scale. The one difference: where Distance begins, 7.57 doublings by the probe, 6.82 by the file's exact near plane |
| Show | depth and motion lie on the picture |
| GE-Proton11-17 as well as proton-cachyos 11 | the same |
| Validation with synchronization checks | clean |
| Placing and removing (on, off, on; off after an update; no right to write; anti-cheat; remove all) | the folder is as before, to the byte and the time |

Found on the way: a game that ends without closing its device had the layer's images destroyed under a frame still running. Its table of devices is no longer freed at the end.

Not covered: an image larger than what is drawn into it (dynamic resolution in one fixed image; the log says "only a part of its image is drawn" and nothing is used), depth or motion in a format the probe does not follow (motion in four channels), an upscaler on a queue of its own, 32-bit games, Direct3D 11. The jitter is handed over but not used.

Open, needs the owner: the same in Black Flag (its folder gets the file by the app's switch), with the probe marked against it there.

## Quality sizes for 1920x1200, and 1920x1080 looked at (2026-12-28): **new sizes; by eye in RDR waits for the owner**

`BRIEF-controller-input-file-1200.md`, part D. `tests/level_test.cpp` (match, time and frames through the public interface). The 23 stills and 14 sections of clips from three games, **shrunk from 2560x1600 with a Lanczos filter**: finer and sharper than a game drawn at 1920x1200, so the numbers
compare sizes with each other. HDR10. Match: whole network every frame, Steady off. Flicker: as in "Performance goes to 896x560", 1/2, Steady on. GPU ms: 48 frames, two rounds, mains, performance profile.

All 651 extents from Ultra Performance's cost to Native (shape within 1.2 % of the screen's, or 13 % narrower to 5 % wider with zero padding) were matched, 23 were timed and 28 looked at for flicker. Unlike at 2560x1600 the match climbs almost evenly with the size.

**What was wrong:** Balanced and Quality ran Foveated, squeezed from 1408x888 to 1136x704 and from 1552x960 to 1408x888. Squeezing costs more than it saves: 1136x704 answers 77 % by itself and 69 % as a squeezed 1408x888, no better than 896x560. They are now fixed and never foveated, as at 2560x1600.

| Level | before | match | flicker | 1/2 | now | match, RDR / Gears / Black Flag | flicker | 1/2 |
|---|---|---|---|---|---|---|---|---|
| Native, Foveated | 1728x1088 | 87 % | +9 % | 10.7 | **1664x1184** | 90 %: 93 / 88 / 90 | +16 % | 11.0 |
| Quality | 1552x960 > 1408x888 | 81 % | +9 % | 7.0 | **1344x896** | 83 %: 87 / 81 / 82 | +5 % | 6.4 |
| Balanced | 1408x888 > 1136x704 | 69 % | +18 % | 5.0 | **1152x816** | 80 %: 83 / 77 / 79 | +3 % | 5.3 |
| Performance | 832x528 | 65 % | 0 | 3.1 | **960x576** | 71 %: 73 / 69 / 71 | +5 % | 3.4 |
| Ultra Performance | 640x384 | 52 % | +11 % | 2.2 | 640x384 | 52 %: 56 / 44 / 57 | +11 % | 2.2 |

Match and flicker: the mean of the three games; flicker against 832x528. Every rate, HDR10, no game data (as in "Every quality level at every rate"; match there is the mean of the 23 pictures):

| | match | All | 1/2 | 1/3 | 1/4 | SDR, All | SDR, 1/2 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Native | 100 % | 20.8 | 11.9 | 8.7 | 7.1 | 21.1 | 12.2 |
| Native, Foveated | 90 % | 19.1 | 11.0 | 8.1 | 6.6 | 19.4 | 11.3 |
| Quality | 83.9 % | 11.4 | 6.4 | 4.7 | 3.8 | 11.4 | 6.6 |
| Balanced | 80.4 % | 9.3 | 5.3 | 3.9 | 3.2 | 9.4 | 5.3 |
| Performance | 71.2 % | 6.0 | 3.4 | 2.6 | 2.1 | 6.0 | 3.4 |
| Ultra Performance | 53.9 % | 3.8 | 2.2 | 1.7 | 1.4 | 3.7 | 2.1 |

**Gate.** Match against the same level at 2560x1600, same measure (mean of the 23): Native Foveated 90 to 86 %, Quality 84 to 82, Balanced 80 to 77, Performance 71 to 63, Ultra Performance 54 to 46: **met by all**.
Flicker against the neighbour below: Performance and Balanced **met** (5 to 11, 3 to 5). **Quality is 1.5 points over Balanced** (4.5 to 3.0), and Native, Foveated 12 over Quality: the network changes more there and so there is more to flicker; Native itself is at +14 %. In RDR alone Balanced is 3 points over Performance (6.6 to 3.7); every size between the two and Native is, this one least.

- **Quality could be larger:** 1552x960 answers 88 % for 8.2 ms at 1/2, flicker +8 %; 1408x944 86 % for 7.3 ms, +14 %. 1344x896 was taken for its flicker and time. The owner may prefer 1552x960.
- **Outside the network** at 1/2: preparation 0.07 to 0.08 ms (Native 0.12), enlargement with carry and Steady 0.44 (Ultra Performance), 0.64, 0.92, 1.16, 2.2 ms (Native); copies in and out 0 to 0.003, Native 0.05. It grows with the working size more than with the screen.
- **1920x1080** had the same fault, so its two squeezed levels were changed too; 244 sizes matched, 11 looked at for flicker. Quality 1600x896 > 1408x800 (83 %, 6.7 ms) is now 1408x816 (86 %, 6.4 ms), flicker -2 to -4 % against Performance; Balanced 1408x800 > 1152x640 (73 %, 4.7 ms) is now 1152x640 (81 %, 4.3 ms), +4 to +2 %.
  Performance 960x544 (73 %, 3.4 ms) and Ultra Performance are plainly fine and stay. Native, Foveated stays at 1600x896 (84 %, 8.5 of 11.3 ms).
- 2560x1600 and 2560x1440 are untouched.
- **Without Foveated** Quality and Balanced ran at the larger size itself (1552x960, 1408x888: 88 and 84 %, 8.2 and 6.9 ms at 1/2). They no longer do: one size, Foveated or not, cheaper and a little further from Native for whoever had it off.
- **Two tests moved with the sizes.** `golden_frame`: Quality now gives 90.3 % and Balanced 89.8 % of the unoptimised network's native change, so their floors went from 92 and 90 to 89 and 88. `guide_fourth` stays at 832x528, where its limits were set: at 960x576 Edge guard alone (off by default)
  makes the whole of the made-up scene 1.3 % worse at 1/4, where 1.0 % is allowed; Game motion is 7 % better there, both together 7 %.

For the owner: the laptop at 1920x1200, RDR at Performance and Balanced, by eye.

## The default path stays as fast as it is (2026-12-28): **`ctest -R default_cost`**

`BRIEF-controller-input-file-1200.md`, part E. `tests/default_cost.cpp`: 2560x1600, HDR10, the settings as `Settings` starts them (Performance, 1/2, no game data), a made-up moving scene, each run a process of its own, the best of 5 (up to 15 while it is over).
Pinned for the Legion (83V9, Radeon 8060S, Mesa 26.3.3) in `tests/default_cost.txt`:

| | pinned | fails over |
| --- | --- | --- |
| GPU time a frame | 3.561 ms | 3.668 ms |
| start to the first finished frame, shaders compiled before | 865.5 ms | 891.5 ms |
| GPU memory | 603.3 MB | 621.4 MB |

Checked: passes as it is; fails with the time pinned 4.5 % lower; on a machine without a line it reports and passes; on battery, in another profile or with a busy GPU it is skipped, not passed. The start is the engine's own, not the game's or the layer's. `default_cost --pin` writes the line anew, for a change that is meant.
The frames at the default are the same to the bit as with the version installed (f360516), SDR and HDR10, 8 pictures.

**What each option costs when it is on** (`default_cost --options`: each by itself, turn about with the default, 4 rounds, median; 2560x1600, HDR10, Performance, 1/2):

| Option | GPU ms a frame | more | GPU memory |
| --- | --- | --- | --- |
| Default | 3.62 | | 595 MB |
| All per frame | 6.09 | +2.47 | 595 MB |
| Steady lighting off | 3.61 | -0.02 | 595 MB |
| Protect HUD | 3.94 | +0.32 | 644 MB |
| Style Natural | 3.78 | +0.16 | 595 MB |
| Style Cinematic | 3.65 | +0.03 | 595 MB |
| Light, details, Colour, Strength moved | 3.63 | +0.01 | 595 MB |
| Sharpen 30 % | 3.68 | +0.06 | 603 MB |
| **Grain** | 4.32 | **+0.70** | 644 MB |
| **Highlights** | 3.65 | **+0.03** | 595 MB |
| Grain and Highlights | 4.33 | +0.71 | 644 MB |
| 2 passes | 5.81 | +2.19 | 1118 MB |
| 2 passes, Multi-Pass Performance | 5.28 | +1.66 | 1059 MB |
| Game motion (game data on) | 3.89 | +0.27 | 627 MB |
| Game motion and Edge guard | 3.98 | +0.36 | 627 MB |
| Game motion and Sky | 4.04 | +0.42 | 627 MB |
| Game motion and Distance | 4.01 | +0.39 | 627 MB |
| Game motion and Subject | 4.68 | +1.06 | 675 MB |
| 1/3, Game motion | 2.99 | -0.63 | 627 MB |
| 1/4, Game motion | 2.60 | -1.02 | 626 MB |

Differences under about 0.05 ms are within the spread. **Grain and Subject are the dear ones:** both look for the HUD, so as to leave it alone, which is the 0.32 ms of Protect HUD.

## 1/3 and 1/4 in every game (2026-12-28): **done, by the owner's decision**

They were greyed without the game's motion data, and fell back to 1/2 when it was lost. Now they can always be chosen, in the menu and the desktop app, and what is chosen holds; the tooltips say that moving edges are cleaner with the game's motion data. Default still 1/2.

**Gate.** `pad_menu` picks 1/3 in a window without game data: saved, and "per frame: 1/3" is what runs, validation with synchronization 0 messages. `app`: both can be chosen in a game where nothing was found. All 55 tests: 54 passed, `default_cost` skipped (not in the performance profile; the default's path is untouched).

## The new engine, z1e.9, against ours (2026-12-29, Part 1, measured only, nothing changed): **stay**

`v0.1.2-z1e.9` (`2b2683b`) beside our pinned `v0.1.1-z1e.5`, both under `15a2ee1`. Same picture to the bit, no gain in speed from the port, and at most 0.9 % from
its new options: no reason to move the pinned version. Mains, no game open, but the laptop was in the **custom** profile and not performance: compare times here
with each other only (ours at Performance 1/2 reads 4.0 ms here, 3.6 in the performance profile: measured in the next entry).

**1. The plain port: identical.** All 64 network kernels, compiled from the new sources with our patches and settings, equal the installed ones byte for byte. Six
`temporal/` shaders differ (the new history, which we do not run). `nr_graph.cpp`, the pipeline tables and the weight data are unchanged. Finished pictures:
identical on 4 stills in SDR and all 23 in HDR10, at Native and Performance. Both patches apply.

**2. The speed options: identical output, under the 1 % asked for.** Whole network, change against the installed kernels:

| | 896x560, 5 rounds | 896x560, 9 rounds | 1344x832, 5 rounds |
|---|---|---|---|
| Control: ours compiled again | +0.6 % (+-0.7) | +0.3 % (+-0.4) | -0.1 % (+-0.2) |
| `NR_LDS_STRIPE=1` (pds256, pup256, pup128) | -0.8 % (+-0.1) | -0.7 % (+-0.2) | -0.1 % (+-0.5) |
| `NR_WAVE_UNIFORM=1` (those and pds128) | +0.9 % (+-0.5) | - | -0.1 % (+-0.1) |
| Both | -1.0 % (+-0.1) | **-0.9 % (+-0.3)** | -0.6 % (+-0.4) |

0.05 ms of 5.28. In a whole frame at Performance 1/2 it is lost in the noise (3.93 against 3.94 ms). All 106 values and the picture are the same at both sizes;
`tuned_check.py` passes at all six presets (one still, 2560x1600). Two things the brief had otherwise:
- The shared wave ID was **not** in our four wide persistent kernels (`NR_WAVE_UNIFORM=0` there), so it was tried too. Alone it gains nothing.
- `NR_ATTN_EDGE` is not on anywhere in our Ultra set, so there was nothing to switch off.

To take the options one day, `NR_PV_STREAM`'s store in our patch must become `NR_LDS_STORE_ACC_COL`; done so in the trial.

**3. The picture against NVIDIA.** NVIDIA's own output exists for **one picture only** (the portrait, SDR): this shows how faithful a network is, not how it looks in games.

| | against NVIDIA small, 1080p / 1440p | against NVIDIA big, 1080p / 1440p | Native against our Native, 23 stills | Performance against our Native, 23 stills | GPU ms, Performance 1/2 |
|---|---|---|---|---|---|
| Ours today | 97.3 / 97.4 % | 82.0 / 80.0 % | 100 % | 62.6 % | 3.97 |
| New engine, our network | 97.3 / 97.4 % | 82.0 / 80.0 % | 100 % (same bytes) | 62.6 % (same bytes) | 3.94 |
| New engine, big trimmed, Ultra | 70.9 / 78.8 % | 97.6 / 97.7 % | 61.3 % | 5.2 % | 6.81 |
| The same, its author's fast build (stripe, changes the picture) | 73.0 / 79.4 % | 96.5 / 94.8 % | 55.6 % | 5.1 % | 6.25 |
| Big, untrimmed | 67.6 / 78.1 % | 98.8 / 99.1 % | 55.5 % | -5.4 % | 7.70 |

Times: mean of 4 alternating rounds, 2560x1600 HDR10, Foveated and Steady on; the fast build in a later set, where ours read 4.02 and big trimmed 6.82.
Stills: HDR10, the whole network every frame, not foveated, Steady off.

Trimming takes 12 % off the big network and keeps 95.8 % of its change (23 stills, Native). It is as true to NVIDIA's big network as ours is to the small one, but
that is another look, not a closer one, for 1.7 times our time. At Performance it keeps 51 % of its own Native change, ours 63 %. It has none of our kernel tuning.

The new network history, by its source alone: it needs motion for every frame, so at 1/2 per frame it would be worth another try only with the game's own motion data. Not built or measured.

Time taken: setting up 3 min, step 1 3 min, step 2 8 min, step 3 5 min. Not run: synchronization validation (nothing here ships). Part 2 not started.

## Legion profiles: Extreme against Performance (2026-12-29, measured only)

Why the engine test read slower than the log. Extreme (`custom`): 90 W by the owner's setting, CPU held to about 4.5 GHz. Mains, no game open, the installed kernels.
Mean of 5 runs a set, one warm-up round thrown away; Extreme before and after Performance.

| | Extreme | Performance | Extreme again |
|---|---|---|---|
| Defaults (`default_cost --once`) | 3.97 ms | 3.53 ms | 3.96 ms |
| One HDR10 still, Performance 1/2 | 3.97 ms | 3.57 ms | 3.97 ms |
| Network alone, 896x560 | 5.33 ms | 4.78 ms | 5.29 ms |
| Network alone, 1344x832 | 9.94 ms | 9.02 ms | 9.90 ms |
| Start to first frame | 936 ms | 854 ms | 937 ms |

Network alone at 1344x832 without a pause, one run each (power is the driver's average, read once just after):

| | Extreme | Performance |
|---|---|---|
| Short run | 9.94 ms, 69 W | 8.98 ms, 83 W |
| After about 45 s of load | 9.46 ms, 2316 MHz, 85 W, 70 C | 9.05 ms, 2454 MHz, 98 W, 80 C |

Short tests read 9 to 11 % slower in Extreme, and about 4 % after 45 s. Performance was still drawing 98 W then, so what it does after minutes is not known, nor is a game with
its CPU load. **`default_cost` keeps asking for the performance profile;** other timings compare only within one profile.

## Two networks: Efficient and Full (2026-12-29)

NVIDIA's larger network, trimmed by its author's method (`CC_SILVER_AARDWOLD_OPTIMIZED`, Ultra), as a choice in the desktop app: `AMDNR_MODEL_FULL`. The pinned engine
(z1e.5) had all it needs. Efficient stays the default. All in the performance profile, HDR10.

**Library.** Efficient's output is unchanged to the byte (23 stills, Performance and Native, old library against new) and its shader files equal the installed ones. Full's
output equals the engine test's (23 stills, 896x560 and 2560x1600), so its 97.6 / 97.7 % against NVIDIA's own picture stands; that was not measured again.
Validation with synchronization, 5 levels x All to 1/4, 1 to 3 passes, HDR10, SDR and scRGB, with Natural, Protect HUD, Sharpen and Grain: 29 runs, 0 messages. No broken values.
What had assumed the small network: the working sizes, and the time estimate they are looked up by.

**Tuning** (`tools/tune_shaders.py --full`): All per frame 20.03 -> 17.70 ms at 1344x832 (-11.6 %, +-0.7), 11.07 -> 10.04 ms at 896x560 (-9.2 %, +-0.5). 195 values, layer by layer,
and 23 stills at five sizes are identical. Two variants gained nothing and were dropped.

**Sizes**, against Full's own Native, 23 stills, 151 sizes tried at 2560x1600 and 57 at 1920x1200. As with the small network the match jumps with the exact size.
Rule: near 1.7 times Efficient's time or under, and 45 % or more.

| 2560x1600 | Size | GPU ms All, 1/2, 1/3, 1/4 | Match (RDR, Gears, Black Flag) | Flicker All, 1/2, 1/3, 1/4 | GPU memory |
|---|---|---|---|---|---|
| Efficient Native, Foveated | 2112x1328 | 28.7 16.7 12.6 10.2 | 85.8 (91, 79, 84) | 0.47 0.66 0.93 1.04 | 1511 MB |
| Efficient Quality | 1472x1040 | 15.2 8.5 6.4 5.1 | 81.9 (86, 76, 81) | 0.51 0.67 0.93 1.03 | 942 MB |
| Efficient Balanced | 1344x832 | 11.0 6.5 4.7 3.9 | 76.9 (81, 71, 76) | 0.48 0.62 0.86 0.97 | 786 MB |
| Efficient Performance | 896x560 | 5.9 3.6 2.7 2.3 | 62.6 (66, 54, 64) | 0.57 0.69 0.88 1.00 | 595 MB |
| Efficient Ultra Performance | 640x384 | 4.0 2.5 2.0 1.7 | 46.2 (50, 29, 52) | 0.68 0.77 0.93 1.05 | 498 MB |
| Full Native, Foveated | 2112x1328 | 47.3 26.3 19.1 15.3 | 87.2 (90, 85, 85) | 0.56 0.77 1.09 1.21 | 1865 MB |
| Full Quality | 1600x1000 | 26.0 14.2 10.4 8.0 | 81.2 (83, 78, 81) | 0.60 0.82 1.11 1.22 | 1189 MB |
| Full Balanced | 1344x840 | 19.7 10.7 7.9 6.0 | 74.3 (77, 68, 74) | 0.64 0.83 1.13 1.24 | 1032 MB |
| Full Performance | 992x624 | 11.6 6.4 4.7 3.8 | 58.4 (60, 53, 60) | 0.76 0.94 1.20 1.34 | 810 MB |
| Full Ultra Performance | not offered | 640x384: 6.9 4.0 | 36.5 | | |

| 1920x1200 | Size | GPU ms All, 1/2, 1/3, 1/4 | Match (RDR, Gears, Black Flag) | GPU memory |
|---|---|---|---|---|
| Efficient Native, Foveated | 1664x1184 | 18.7 10.9 7.9 6.3 | 90.6 (93, 88, 90) | 1123 MB |
| Efficient Quality | 1344x896 | 11.4 6.4 4.8 3.8 | 83.9 (87, 81, 82) | 798 MB |
| Efficient Balanced | 1152x816 | 9.5 5.3 3.9 3.2 | 80.4 (83, 77, 79) | 735 MB |
| Efficient Performance | 960x576 | 6.0 3.4 2.5 2.1 | 71.2 (73, 69, 71) | 597 MB |
| Efficient Ultra Performance | 640x384 | 3.9 2.2 1.6 1.4 | 53.8 (56, 44, 57) | 484 MB |
| Full Native, Foveated | 1664x1184 | 32.4 17.6 12.7 9.9 | 92.3 (94, 92, 91) | 1406 MB |
| Full Quality | 1344x896 | 19.6 10.7 7.5 6.0 | 87.2 (89, 88, 85) | 1018 MB |
| Full Balanced | 1280x800 | 17.1 9.3 6.6 5.2 | 84.5 (86, 85, 83) | 952 MB |
| Full Performance | 944x592 | 10.5 5.8 4.2 3.3 | 71.0 (72, 72, 70) | 790 MB |
| Full Ultra Performance | 640x384 | 6.4 3.6 2.5 2.0 | 49.3 (52, 43, 50) | 633 MB |

Flicker: the network's change followed along the picture's own motion, codes of 1023, six sections of the recorded clips. Full's is 16 to 36 % higher, no more than its change
is: as a share of the change it is equal to Efficient's or lower at every level and rate (1/2: 9.4 to 10.4 % against 9.7 to 11.7 %). Flicker was not measured at 1920x1200.
Times against Efficient's at 1/2: 1.57 to 1.78 at 2560x1600, 1.61 to 1.75 at 1920x1200. **Performance at 2560x1600 is 1.78 times, a little over the 1.7;** 960x600, 1.68 times, keeps 52.6 %.
At 16:9 the same way with fewer sizes (the 16:10 stills cut): 2560x1440 1696x952 82.2 %, 1424x800 72.7 %, 1056x592 58.3 %; 1920x1080 1440x808 89.0 %, 1152x640 80.0 %, 1024x576 73.7 %,
640x384 52.2 %. On other screens Full works at Efficient's sizes and Ultra Performance is offered up to 1920 wide; not measured there.

**The choice.** `network = "full"` in the game's file, written by the app alone, read at the game's start. The overlay never writes it, names it on its Picture and Performance pages, and greys
Ultra Performance where it is not offered; a file that asks for it there runs Performance and is left as it is. Files missing, damaged, or no memory: Efficient runs and the log says so.
`tests/full.sh` does all of that in real windows under validation. It found two faults, both fixed: damaged weights left the game without NR instead of with Efficient, and two games
starting at the same moment could stop each other over the links to the weights.
The app has no Reset for a game; Remove, which deletes its settings, puts Efficient back. SDR to HDR10 with 500 frames at 2560x1600 with Full: no freeze, longest frame 63 ms at Native,
29 at Balanced. Full's first start compiles its shaders for about 17 s, once; warm-up at install covers Efficient only.

**For the eye** (six stills, two clips, local only). Mean change of Full at Native against Efficient's: 1.15 to 1.69 times. With Strength lowered to 59 to 86 % the means are equal, and
what is left between the two is 36 to 58 % of that change: the look differs, not only its strength. Fine detail is then no higher than Efficient's in five of six pictures.

The whole `ctest`, 56 of 56, with `default_cost`, so Efficient costs what it did: time, start and memory within 3 % of the pinned figures. `full_network` ran against the test copy (`EVERLIT_TEST_DATA`); it is skipped where Full is not installed. After the last change, two words in the overlay, only the six tests it touches ran again.
Installed on 2026-12-29 at the owner's word, after a look at the stills. Right after an install `full_network` failed once: the driver was still compiling when its windows closed. It now prepares the shaders first, and passed from a tree without any compiled ones.

## Grain and Subject for less (2026-12-29, Part 2 of `BRIEF-new-engine-test.md`): **Grain 0.77 -> 0.33 ms, gate met; Subject 0.98 -> 0.50 ms, gate of 0.35 missed; the picture is the same to the bit**

GPU ms a frame, 2560x1600, HDR10, Performance, 1/2; three recorded clips (RDR, Gears, Black Flag), old and new turn about, 6 rounds, median. Spread within a setting 0.02 to 0.10.

| | more than | before | now |
| --- | --- | --- | --- |
| Protect HUD | the default | +0.38 | **+0.33** |
| Grain | the default | +0.77 | **+0.33** |
| Sky | Game motion | +0.15 | +0.16 |
| Subject | Game motion | +0.98 | **+0.50** |
| Subject and Grain | Game motion | +1.03 | **+0.55** |

The default and Game motion alone: 3.52 and 3.76 ms, before and now. The cost table of 2026-12-28 was right (0.70 and 1.06 on its made-up scene), the 0.1 to 0.35 ms of the picture-decisions entry was not.

**The map before** (Grain alone): marking the HUD 0.35, the strokes of the lettering 0.12, what stands still 0.08, lettering kept 0.08, tiles 0.05, judging the lettering 0.03; the HDR step behind the marks took 0.15 longer. So the marks cost more than finding the HUD.

| Tried, in this order | saved |
| --- | --- |
| Tiles without HUD are not written, and the enlargement does not read them | 0.15 |
| `amdnr_text.comp`'s keeping pass folded into the marks; the sum round each tile shared by 8x8 of them | 0.09 |
| The marks' bookkeeping without atomics | 0.03 |
| **That bookkeeping in a pass of its own, an invocation per tile and not 256** | **0.25** |
| The strokes' pixels read once into shared memory | -0.04, dropped |
| What stands still and what is lettering found side by side, not one after the other | 0.05 |

Savings are each step's own time, so they do not add up to the table above.

What is left of Subject: the finder and the marks (about 0.32), the depth's preparation (0.09) and the share of the change by depth (0.08); the last two Sky pays as well. Under 0.35 it would have to do without the HUD's place. It is off by default and costs nothing there.

- **Same to the bit as before:** 44 frames of each clip in HDR10 (default, Grain, Protect HUD, Subject, both), 40 frames in HDR10, SDR and scRGB, straight on the game's image and through a copy. So the HUD is left alone as logged on 2026-12-28.
- **Validation with synchronization:** 15 runs over the same settings and formats, 0 messages.
- **GPU memory:** 128 KB more with either on, none at the default.
- **The whole `ctest`**, three at once: 55 of 55, then `default_cost` alone: passed.

## Release 1.0-beta1, prepared (2026-12-30)

An AppImage of 62 MB, built in a container on Ubuntu 22.04 (`tools/release/build.sh`, about 45 s once the shaders are there). SHA-256 `0f40b77e1d79a0f4beb7f8e571cbdc5bc4e3c4de66b88232290d9ac5fec0c9b3`.

| Gate | Result |
|---|---|
| glibc | nothing asks for more than 2.35 |
| Shaders | 498, byte for byte those built here; the same `kernels.id` |
| Weights made by the packaged Python and tool | all 8 match their checksums, 40 s |
| Pictures, release against local build, from the freshly set-up files | the same to the bit: Efficient and Full at three qualities, 4 frames each. HDR10 (two layouts) and scRGB at three qualities: every measured colour equal |
| First start here, empty home folder | 65 s from opening to ready. The AppImage as a file, then a program with the layer it placed: NR on with Delete, validation with synchronization 0 messages |
| Fedora 43, Ubuntu 24.04 (containers, no card) | the app starts, finds the file, makes the weights, places the layer; `vulkaninfo` lists it |
| Update: over an older version, over a source install, beta 1 to a dummy beta 2 | settings and weights kept |
| Remove | nothing of ours left but what was asked to stay |
| No file, wrong file, only another version, old Mesa, other cards, no Vulkan, folder not writable, full disk, killed half way | one sentence each, and it goes on or can be run again |

**Not tried:** Bazzite, SteamOS, any other card, a whole new user account with Steam in it. Steam from Flatpak is recognised and said not to work.

**Found by the containers:** the app named `libOpenGL.so.0` without using it, and did not start where that is missing. Taken out.

**New defaults for new games:** Protect HUD on Text (+0.18 ms, +49 MB at 2560x1600 HDR10) and Highlights (+0.01 ms). `default_cost` moved from 3.56 ms and 603 MB to 3.64 ms and 652 MB for that reason; without the two it still measures 3.53 ms and 595 MB. A saved game keeps what it had.

**The engine's data files:** its `.delta` tables are the exclusive-or of changed entries with the originals, the rest are clip steps, rounding corrections, calibration means and orders. NVIDIA's bytes in the clear: 0.6 %, at chance level (0.4 %). They hold no weights and are shipped.

**Learned games shipped:** Red Dead Redemption, Gears of War: E-Day, Black Flag Resynced. Spec Ops: The Line is left out: its verdict is "none", which nothing would ever check again on another machine.

**The whole `ctest`** on the final code: 55 of 56, `default_cost` with its new figures among the passes. `calibrate` failed once: its scripted keys never reached the calibration screen. By itself it then passed 18 times of 18, and it had passed in the run before. Likely cause, not proven: the machine was in use, and scripted tests shut out a real controller but not a real keyboard or mouse; one added mouse movement makes this test fail too, though not with the same output. To do: shut those out as well.
