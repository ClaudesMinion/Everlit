# Brief: the project becomes Everlit

For Claude Code. About 40 minutes. Written 2026-12-23 against `e0fecea`.

**Do this only on a clean tree.** Commit tonight's Auto FG work first; the rename is one commit of its own.

Why: a larger project already ships as "AMDNR", and the old name carries AMD's and NVIDIA's marks. Everlit says what
sets this one apart: every frame, relit. Tagline: *Neural lighting on every frame.*

## What changes and what stays

Everything a user sees or types becomes Everlit. The engine's own names stay: they are not seen, and NR Video links to them.

| | Old | New |
|---|---|---|
| Project name in README, logs, descriptions | Linux AMD NR | Everlit |
| Layer | `VK_LAYER_AMDNR_neural` | `VK_LAYER_EVERLIT_neural` |
| Layer library | `libVkLayer_amdnr.so` | `libVkLayer_everlit.so` |
| Manifest file | `implicit_layer.d/amdnr.json` | `implicit_layer.d/everlit.json` |
| Install folder | `~/.local/lib/amdnr` | `~/.local/lib/everlit` |
| Settings | `~/.config/amdnr` | `~/.config/everlit` |
| Data (shaders, weights) | `~/.local/share/amdnr` | `~/.local/share/everlit` |
| Per-game switch | `AMDNR=1` / `AMDNR=0` | `EVERLIT=1` / `EVERLIT=0` |
| Off switch in the manifest | `AMDNR_DISABLE` | `EVERLIT_DISABLE` |
| Other environment names | `AMDNR_DATA`, `AMDNR_HEADROOM`, `AMDNR_FADE`, ... | `EVERLIT_DATA`, `EVERLIT_HEADROOM`, ... |
| Pre-instance function | `amdnr_layer_EnumerateInstanceExtensionProperties` | `everlit_layer_EnumerateInstanceExtensionProperties` |

**Stays as it is:** `include/amdnr_vk.h`, every `amdnr_*` function and `AMDNR_*` constant in it, `libamdnr_vk.so.0`,
the `amdnr` namespace, shader file names, CMake target and variable names, test names. No picture or timing may change.

## Steps

### 1. Old names keep working (15 min)

Nobody's games or settings may break.

- **Environment:** one helper in `profile.hpp` and its twin in the core:
  `env2("X")` returns `EVERLIT_X` if set, else `AMDNR_X`. `wanted_here()` reads `EVERLIT`, then `AMDNR`.
  Use it for every `getenv("AMDNR_...")` in `src/`. `AMDNR=1 %command%` in a Steam launch line goes on working for good.
- **Folders:** `config_dir()` and `data_dir()`: the `everlit` folder if it exists; else the `amdnr` one if that exists;
  else `everlit`. So an old install runs untouched until the installer has moved it.
- **Manifest:** `disable_environment` can hold one name: `EVERLIT_DISABLE`. Also honour `AMDNR_DISABLE=1` in
  `vkNegotiateLoaderLayerInterfaceVersion` by declining.

### 2. The layer and the installer (10 min)

- `src/layer/amdnr_layer.json.in` -> `everlit_layer.json.in` with the new name, description
  ("Everlit: neural lighting on every frame, with an in-game menu") and function name. CMake: the layer's output name
  `VkLayer_everlit`; the target may keep its name.
- `tools/install_layer.sh`:
  - installs to the new paths;
  - **removes the old layer first** (`amdnr.json`, `~/.local/lib/amdnr`). Two manifests would load the layer twice and
    process every frame twice;
  - moves `~/.config/amdnr` and `~/.local/share/amdnr` to the new names when the new ones do not exist yet;
  - `--remove` removes both the new and any old install; settings stay.
- `tools/setup.sh`, `tools/assemble_root.sh`: the new data folder.
- `lsfg.hpp`: its config path follows `config_dir()`; nothing else.

### 3. Words (10 min)

- `README.md`: title "Everlit", the tagline, and the logo at the top:

```html
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/everlit-logo.svg">
  <img src="docs/images/everlit-logo-light.svg" alt="Everlit" height="72">
</picture>
```

  Every path, launch line and environment name in the text; one line "Formerly linux-amdnr-rdna3: `AMDNR=1` and old
  settings keep working." Keep the notice that this is not affiliated with AMD or NVIDIA and ships none of their files.
- `LOG` prefix and toast texts that say "AMD NR". The menu's heading "Neural rendering" stays.
- `CLAUDE.md`, `docs/GATES.md` (a dated line that the name changed; old entries stay as written), `THIRD_PARTY.md`
  (add: the logo's lettering is outlines of Inter, SIL Open Font License 1.1).
- The logo files are already in `docs/images/`: `everlit.svg` (icon), `everlit-logo.svg` (dark backgrounds),
  `everlit-logo-light.svg`, `everlit-512.png`. The dark tile is the one to use everywhere.

### 4. NR Video (5 min, separate commit in `~/dev/nr-video`)

README: the link and the name ("One pass of Everlit"). `CMakeLists.txt` keeps `AMDNR_DIR` and `libamdnr_vk.so.0`; only
its help text changes. The folder `~/dev/linux-amdnr-rdna3` is not renamed.

## Check

- `tools/install_layer.sh`, then `ls ~/.local/share/vulkan/implicit_layer.d/`: `everlit.json` only.
- A game with `AMDNR=1` in its launch line: runs, with its old per-game settings.
- A game with `EVERLIT=1`: runs. `EVERLIT_DISABLE=1`: the layer does not load. `AMDNR_DISABLE=1`: same.
- `vulkaninfo --summary | grep -i everlit`: one layer.
- `ctest`; the freeze test; one validation-layer run.
- `grep -rIn "AMD NR\|amdnr" README.md tools/ src/layer/*.json.in`: only the intended leftovers (the header, the
  library, the "formerly" line, the old-name fallbacks).

## After the commit (the user does these)

1. On GitHub: rename the repository to `Everlit` (Settings, General). Old links redirect.
2. `git remote set-url origin https://github.com/ClaudesMinion/Everlit.git && git push origin main`
3. Add the repository description and the icon as its social preview.
