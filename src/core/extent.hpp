#pragma once
#include <cstdint>
#include "amdnr_vk.h"

namespace amdnr::extent {
void snap_extent(uint32_t W, uint32_t H, float scale, uint32_t* ow, uint32_t* oh, uint32_t screen = 0);
// `full`: for NVIDIA's larger network (AMDNR_MODEL_FULL), which has sizes of its own
bool fixed_extent(AmdnrPreset p, uint32_t W, uint32_t H, uint32_t* ow, uint32_t* oh, bool full = false);
bool offered(AmdnrPreset p, uint32_t W, bool full);   // false: too small to be of use there; it runs as FASTER
bool fovea_fits(uint32_t w, uint32_t h, uint32_t nw, uint32_t nh);
void squeezed_extent(uint32_t w, uint32_t h, float share, uint32_t W, uint32_t* nw, uint32_t* nh);
float preset_scale(AmdnrPreset p, float custom);
// The work size of a quality; false: Foveated does nothing for it here
bool preset_extent(AmdnrPreset preset, bool foveated, uint32_t W, uint32_t H, uint32_t* width, uint32_t* height, bool full = false);
}  // namespace amdnr::extent
