// libamdnr_vk.so: include/amdnr_vk.h over upstream's nr::Runtime (the network) and nr::wilsjo2::Stage (the
// composition). Per frame, recorded into the caller's command buffer:
//   the game's image -> `frame` (RGBA16F, ours; sRGB images through a UNORM twin by a plain copy, so the encoded
//   values arrive as the runtime wants them)
//   100 %:  the network on `frame` in place
//   below:  `frame` -> `proxy` (work extent, one bilinear tap) -> `work` (copy); the network on `work` in place;
//           the edge-aware resolve (wilsjo2_resolve.comp, SDR passthrough) of (proxy, work) onto `frame` in place
//   HDR (HDR10 / scRGB): amdnr_hdr.comp turns `frame` into `enc` (the SDR picture the network
//           sees); proxy and work come from `enc`, and amdnr_hdr.comp composes the answer onto `frame`
//   `frame` -> the game's image (back through the twin for sRGB)
// with timestamps around all of it.
#include "amdnr_vk.h"
#include "../env.hpp"
#include "amdnr_fovea0_spv.h"
#include "amdnr_fovea1_spv.h"
#include "amdnr_fovea2_spv.h"
#include "amdnr_hdr0_spv.h"
#include "amdnr_hdr1_spv.h"
#include "amdnr_hdr2_spv.h"
#include "amdnr_reuse_spv.h"
#include "amdnr_steady_spv.h"
#include "amdnr_keep_spv.h"
#include "amdnr_hud0_spv.h"
#include "amdnr_sharpen0_spv.h"
#include "amdnr_sharpen1_spv.h"
#include "amdnr_hud1_spv.h"
#include "amdnr_hud2_spv.h"

#include "nr_log.hpp"
#include "nr_native_plan.hpp"
#include "nr_runtime.hpp"
#include "nr_wilsjo2.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#define AMDNR_API extern "C" __attribute__((visibility("default")))

// Physical-device queries by upstream's code and ours (the linker's --wrap, CMakeLists.txt): inside a Vulkan layer the
// handle is the next layer's, which the loader's own entry points must not be given.
static std::atomic<PFN_vkGetInstanceProcAddr> g_next_gipa{nullptr};
static std::atomic<VkInstance> g_next_instance{VK_NULL_HANDLE};
template <class F> static F next_or(F real, const char* name) {
    const auto gipa = g_next_gipa.load();
    if (!gipa) return real;
    const auto f = reinterpret_cast<F>(gipa(g_next_instance.load(), name));
    return f ? f : real;
}
#define AMDNR_WRAP(ret, name, params, args) \
    extern "C" ret __real_##name params;    \
    extern "C" ret __wrap_##name params { return next_or(&__real_##name, #name) args; }
AMDNR_WRAP(void, vkGetPhysicalDeviceProperties, (VkPhysicalDevice p, VkPhysicalDeviceProperties* o), (p, o))
AMDNR_WRAP(void, vkGetPhysicalDeviceProperties2, (VkPhysicalDevice p, VkPhysicalDeviceProperties2* o), (p, o))
AMDNR_WRAP(void, vkGetPhysicalDeviceFeatures2, (VkPhysicalDevice p, VkPhysicalDeviceFeatures2* o), (p, o))
AMDNR_WRAP(void, vkGetPhysicalDeviceMemoryProperties, (VkPhysicalDevice p, VkPhysicalDeviceMemoryProperties* o), (p, o))
AMDNR_WRAP(void, vkGetPhysicalDeviceQueueFamilyProperties, (VkPhysicalDevice p, uint32_t* n, VkQueueFamilyProperties* o), (p, n, o))
AMDNR_WRAP(void, vkGetPhysicalDeviceFormatProperties, (VkPhysicalDevice p, VkFormat f, VkFormatProperties* o), (p, f, o))
AMDNR_WRAP(void, vkGetPhysicalDeviceFormatProperties2, (VkPhysicalDevice p, VkFormat f, VkFormatProperties2* o), (p, f, o))
AMDNR_WRAP(VkResult, vkEnumerateDeviceExtensionProperties, (VkPhysicalDevice p, const char* l, uint32_t* n, VkExtensionProperties* o), (p, l, n, o))

namespace {

namespace fs = std::filesystem;
namespace w2 = nr::wilsjo2;

struct Failure : std::runtime_error {
    AmdnrResult code;
    Failure(AmdnrResult c, const std::string& m) : std::runtime_error(m), code(c) {}
};

thread_local std::string g_create_error = "no error";

void vk_check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw Failure(AMDNR_ERROR_VULKAN, std::string(what) + " failed (VkResult " + std::to_string(int(r)) + ")");
}

// ---- work-extent snapping (tools/vitpad.py, docs/GATES.md items 3 and 4) -------------------------------------
// Predicted GPU ms of OPT Ultra on the 8060S from the plan's token count; only the ordering matters here.
constexpr double kTokensA = 3.644144e-06, kTokensB = 0.7943;

struct PlanInfo { bool zero = false; double ms = 0; };

PlanInfo plan_info(uint32_t w, uint32_t h) {
    const std::string text = nr::make_native_plan(w, h, nr::NetworkModel::SmallFp8).text;
    struct Step { int block, layer, a, b; long tokens; std::string type; };
    std::vector<Step> steps;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream f(line);
        std::vector<std::string> t;
        for (std::string x; f >> x;) t.push_back(x);
        if (t.size() < 18) continue;
        steps.push_back({std::stoi(t[0]), std::stoi(t[1]), std::stoi(t[3]), std::stoi(t[4]), std::stol(t[5]), t[17]});
    }
    int vit_first = -1;
    long tokens = 0;
    for (const Step& s : steps) {
        tokens += s.tokens;
        if (s.type.rfind("CCVit1D", 0) == 0 && (vit_first < 0 || s.block < vit_first)) vit_first = s.block;
    }
    PlanInfo info;
    info.ms = kTokensA * double(tokens) + kTokensB;
    if (vit_first < 1) return info;
    auto get = [&](int block, int& a, int& b) {
        for (const Step& s : steps) if (s.block == block && s.layer == 0) { a = s.a; b = s.b; return; }
    };
    int hw = 0, ww = 0, hc = 0, wc = 0, rh = 0, rw = 0;
    get(0, hw, ww);
    get(vit_first - 1, hc, wc);
    get(vit_first, rh, rw);
    const int ih = (hw + 31) / 32, iw = (ww + 31) / 32;
    const int zr = (ih + 1) / 2, zc = (iw + 1) / 2, gr = (hc + 1) / 2, gc = (wc + 1) / 2;
    const int zero_rows = std::max(0, rh - std::max(zr, gr)), zero_cols = std::max(0, rw - std::max(zc, gc));
    info.zero = zero_rows > 0 || zero_cols > 0;
    return info;
}

// Extents that answer most like native for their time, measured with tests/size_test.cpp on two sets of 16 pictures
// (docs/GATES.md): how close the answer comes jumps with the exact extent, so a larger one is often worse. In order of
// cost; `widest`: the widest screen it is good on (0: any).
struct Extent { uint32_t w, h, widest; };
constexpr Extent k16x10[] = {{928, 576, 0}, {1024, 640, 0}, {1088, 672, 0}, {1136, 704, 1920}, {1280, 800, 0}, {1344, 832, 0}, {1408, 888, 1920},
                             {1552, 960, 0}, {1664, 1040, 0}, {1728, 1088, 0}, {1856, 1168, 0}, {2048, 1296, 0}, {2112, 1328, 0}, {2352, 1472, 0}};
constexpr Extent k16x9[] = {{960, 544, 0}, {1024, 576, 0}, {1088, 616, 0}, {1152, 640, 1920}, {1408, 800, 0}, {1600, 896, 0}, {1856, 1056, 0}, {2112, 1200, 0}};

// The dearest measured extent within `cost` for a picture of W x H; false: another shape, or out of the tables' range.
// `screen`: the width of the screen when W x H is a foveated run's picture, else 0. A foveated run may cost a little more
// than asked (10 %, at 16:9 13 %): the extents are few, and the next lower one loses more than that saves.
bool measured_extent(uint32_t W, uint32_t H, double cost, uint32_t screen, uint32_t* ow, uint32_t* oh) {
    const double aspect = double(W) / double(H);
    const auto pick = [&](const Extent* e, size_t n, double shape, double over) {
        if (std::fabs(aspect / shape - 1.0) > 0.015 || cost > plan_info(e[n - 1].w, e[n - 1].h).ms * 1.1) return false;
        for (size_t i = n; i-- > 0;)
            if (e[i].w <= W && e[i].h <= H && (!e[i].widest || (screen ? screen : W) <= e[i].widest) &&
                plan_info(e[i].w, e[i].h).ms <= cost * (screen ? over : 1.0) + 0.05) { *ow = e[i].w; *oh = e[i].h; return true; }
        return false;
    };
    return pick(k16x10, std::size(k16x10), 1.6, 1.10) || pick(k16x9, std::size(k16x9), 16.0 / 9.0, 1.13);
}

// The work extent for `scale` of W x H: a measured one, else the largest zero-padded extent (aspect within 1 %) whose predicted cost is
// at most the plain rounded extent's, else the zero-padded extent nearest in area. 1.0: the frame itself.
void snap_extent(uint32_t W, uint32_t H, float scale, uint32_t* ow, uint32_t* oh, uint32_t screen = 0) {
    if (scale >= 0.999f) { *ow = W; *oh = H; return; }
    const auto r8 = [](double v) { return uint32_t(std::max(8.0, std::round(v / 8.0) * 8.0)); };
    const uint32_t rw = std::min(W, r8(W * scale)), rh = std::min(H, r8(H * scale));
    const double cost = plan_info(rw, rh).ms;
    if (measured_extent(W, H, cost, screen, ow, oh)) return;
    const double aspect = double(W) / double(H);
    uint32_t best_w = 0, best_h = 0;
    uint64_t best_px = 0;
    uint32_t near_w = 0, near_h = 0;
    double near_d = 1e300;
    for (int64_t w = int64_t(rw) - 96; w <= int64_t(rw) + 48; w += 8) {
        if (w < 64 || w > int64_t(W)) continue;
        const uint32_t base = r8(double(w) / aspect);
        for (int d : {-8, 0, 8}) {
            const int64_t h = int64_t(base) + d;
            if (h < 64 || h > int64_t(H) || std::fabs((double(w) / double(h)) / aspect - 1.0) > 0.01) continue;
            const PlanInfo p = plan_info(uint32_t(w), uint32_t(h));
            if (!p.zero) continue;
            const uint64_t px = uint64_t(w) * uint64_t(h);
            if (p.ms <= cost + 0.05 && px > best_px) { best_px = px; best_w = uint32_t(w); best_h = uint32_t(h); }
            const double dist = std::fabs(double(px) - double(rw) * double(rh));
            if (dist < near_d) { near_d = dist; near_w = uint32_t(w); near_h = uint32_t(h); }
        }
    }
    if (best_px) { *ow = best_w; *oh = best_h; return; }
    if (near_w) { *ow = near_w; *oh = near_h; return; }
    *ow = rw; *oh = rh;   // nothing safe nearby (tiny frames): the plain extent
}

// Faster: the smallest extents that still answer like native as well as Fast, Foveated does. Fastest: the smallest that still does a
// useful part of it; below, the time hardly falls (docs/GATES.md). The same on every screen they are at most half as wide as. Balanced and
// High, on screens around 2560 wide: even steps between Fast and Native. None is ever foveated: squeezing them further only loses. False: another preset or shape, or a small frame.
bool fixed_extent(AmdnrPreset p, uint32_t W, uint32_t H, uint32_t* ow, uint32_t* oh) {
    const auto shape = [&](double s) { return std::fabs(double(W) / double(H) / s - 1.0) <= 0.015; };
    const bool tall = shape(1.6), wide = shape(16.0 / 9.0);
    if ((p == AMDNR_PRESET_BALANCED || p == AMDNR_PRESET_HIGH) && (tall || wide) && W >= 2560 && W <= 2880) {
        const Extent e = p == AMDNR_PRESET_HIGH ? Extent{1472, 1040, 0} : Extent{1344, 832, 0};
        *ow = e.w; *oh = e.h;
        return true;
    }
    if ((p != AMDNR_PRESET_FASTER && p != AMDNR_PRESET_FASTEST) || (!tall && !wide)) return false;
    const Extent e = p == AMDNR_PRESET_FASTEST ? Extent{640, 384, 0} : tall ? Extent{832, 528, 0} : Extent{960, 544, 0};
    if (e.w * 2 > W) return false;
    *ow = e.w; *oh = e.h;
    return true;
}

// What the network runs at when the borders of w x h are squeezed, on a screen W wide; the middle has to stay pixel to pixel
bool fovea_fits(uint32_t w, uint32_t h, uint32_t nw, uint32_t nh) { return !((w - nw) % 2 || (h - nh) % 2 || nw > w || nh > h); }
void squeezed_extent(uint32_t w, uint32_t h, float share, uint32_t W, uint32_t* nw, uint32_t* nh) {
    snap_extent(w, h, share, nw, nh, W);
    if (!fovea_fits(w, h, *nw, *nh)) { *nw = w; *nh = h; }
}

float preset_scale(AmdnrPreset p, float custom) {
    switch (p) {
    case AMDNR_PRESET_NATIVE: return 1.0f;
    case AMDNR_PRESET_HIGH: return 0.85f;
    case AMDNR_PRESET_BALANCED: return 0.73f;
    case AMDNR_PRESET_FAST: return 0.59f;
    case AMDNR_PRESET_FASTER: return 0.50f;
    case AMDNR_PRESET_FASTEST: return 0.40f;
    case AMDNR_PRESET_CUSTOM: default: return custom;
    }
}

const char* const kWeights[] = {"CC_SMALL_FP8.bin", "CC_SMALL_FP8_EXPERIMENTAL.bin", "CC_SMALL_FP8_OPTIMIZED.bin",
                                "CC_SMALL_FP8_OPTIMIZED_INT4.bin", "CC_SMALL_FP8_OPTIMIZED_INT4_SINK.bin",
                                "CC_SILVER_AARDWOLD.bin"};

bool is_srgb8(VkFormat f) { return f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_B8G8R8A8_SRGB; }
VkFormat unorm_twin(VkFormat f) { return f == VK_FORMAT_R8G8B8A8_SRGB ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM; }
bool supported_format(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB: case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_R16G16B16A16_SFLOAT: case VK_FORMAT_R32G32B32A32_SFLOAT: case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
        return true;
    default: return false;
    }
}

constexpr VkFormat kF16 = VK_FORMAT_R16G16B16A16_SFLOAT, kPacked10 = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
// What holds a frame of this format without loss: its own depth. At 2560x1600 four bytes a pixel are 16 MB and eight are 32,
// all of the GPU's last cache: every pass over the frame then takes about twice as long (docs/GATES.md)
VkFormat frame_format(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R16G16B16A16_SFLOAT: case VK_FORMAT_R32G32B32A32_SFLOAT: return kF16;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: case VK_FORMAT_A2R10G10B10_UNORM_PACK32: return kPacked10;
    default: return VK_FORMAT_R8G8B8A8_UNORM;
    }
}
constexpr uint32_t kRing = 8;
constexpr uint32_t kStamps = 6;   // start, frame in, shrunk, network, resolved, end (AMDNR_PROFILE=1 prints the split)

struct Image {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t w = 0, h = 0;
};

}  // namespace

struct AmdnrContext_T {
    AmdnrDevice dev{};
    nr::HostDevice host;
    AmdnrConfig config{};
    std::string weights_dir, root;
    Image first;                       // two passes: the first one's picture, for its colours (amdnr_keep.comp)
    VkImageView ke_views[2] = {};
    VkDescriptorSetLayout ke_layout = VK_NULL_HANDLE; VkPipelineLayout ke_pipe_layout = VK_NULL_HANDLE;
    VkPipeline ke_pipe = VK_NULL_HANDLE; VkDescriptorPool ke_pool = VK_NULL_HANDLE; VkDescriptorSet ke_set = VK_NULL_HANDLE;
    // The cut can also be inside the second pass: `half` tells its context which part to record (1: up to the cut, the rest of
    // its network into half_tail; 2: from there on; 0: all), `halfway` the first pass's that one is under way
    int half = 0; VkCommandBuffer half_tail = VK_NULL_HANDLE; uint32_t half_step = 0; bool halfway = false, second_done = false; size_t own_cuts = 0;
    AmdnrContext_T* inner = nullptr;   // the second pass, on this one's finished picture before it is enlarged
    uint32_t W = 0, H = 0, w = 0, h = 0;
    uint32_t nw = 0, nh = 0;        // what the network runs at: w x h, foveated less
    VkPhysicalDeviceMemoryProperties mem{};
    float timestamp_ns = 1.0f;
    std::unique_ptr<nr::Runtime> runtime;
    std::unique_ptr<w2::Stage> stage;
    Image frame, proxy, work, twin, enc, edit[2];   // frame: in frame_format() of the game's
    Image whole;                       // the frame at 100 % with nothing else on: the network runs on it, so always RGBA16F
    Image source, shown[2], kept[2][2];       // spread: the picture the network is on, the two newest answers' edits
    AmdnrControls controls{1.0f, 203.0f, 0.0f, 0, 1.0f, 1.0f};
    AmdnrLook look{AMDNR_STYLE_STANDARD, 1.0f, 1.0f, -1.0f, 1.0f};
    // amdnr_hdr.comp, made on the first HDR frame
    VkDescriptorSetLayout hdr_layout = VK_NULL_HANDLE;
    VkPipelineLayout hdr_pipe_layout = VK_NULL_HANDLE;
    VkPipeline hdr_pipe[3] = {};
    VkSampler hdr_sampler = VK_NULL_HANDLE;
    VkDescriptorPool hdr_pool = VK_NULL_HANDLE;
    VkDescriptorSet hdr_set[5] = {};   // this frame; spread: `source` and the answer into kept[0], kept[1]; this frame with `shown` as its edit; with the sharpened one
    VkImageView hdr_views[13] = {};
    bool moved = false; uint32_t moved_which = 0; float moved_step = 0.0f;   // amdnr_get_motion: the last recorded frame's
    // amdnr_hud.comp
    bool hud = false, hu_fresh = true; uint32_t hu_odd = 0;
    VkDescriptorSetLayout hu_layout = VK_NULL_HANDLE;
    VkPipelineLayout hu_pipe_layout = VK_NULL_HANDLE;
    VkPipeline hu_pipe[3] = {};
    VkDescriptorPool hu_pool = VK_NULL_HANDLE;
    VkDescriptorSet hu_set[2] = {};   // on `frame`; on `sharp`
    // amdnr_sharpen.comp
    float sharpen = 0.0f; int sharpen_kind = 0;
    Image sharp, sharp_edit[2]; VkImageView sh_views[3] = {};
    VkDescriptorSetLayout sh_layout = VK_NULL_HANDLE; VkPipelineLayout sh_pipe_layout = VK_NULL_HANDLE; VkPipeline sh_pipe[2] = {}; VkDescriptorPool sh_pool = VK_NULL_HANDLE;
    VkDescriptorSet sh_set[3] = {};   // `frame` -> `sharp`; `edit`, `shown` -> `sharp_edit`
    VkImageView hu_views[2] = {};
    Image hu_was, hu_kept;
    VkBuffer hu_tiles = VK_NULL_HANDLE;
    VkDeviceMemory hu_memory = VK_NULL_HANDLE;
    // amdnr_steady.comp
    VkDescriptorSetLayout st_layout = VK_NULL_HANDLE;
    VkPipelineLayout st_pipe_layout = VK_NULL_HANDLE;
    VkPipeline st_pipe = VK_NULL_HANDLE;
    VkDescriptorPool st_pool = VK_NULL_HANDLE;
    VkDescriptorSet st_set[2] = {};    // against `proxy`, against `source`
    VkImageView st_views[3] = {};
    VkBuffer st_cells = VK_NULL_HANDLE;
    VkDeviceMemory st_memory = VK_NULL_HANDLE;
    std::chrono::steady_clock::time_point st_last{};   // the last frame it ran on
    // foveated runs, amdnr_fovea.comp
    Image squeezed, squeezed_work;
    VkDescriptorSetLayout fo_layout = VK_NULL_HANDLE;
    VkPipelineLayout fo_pipe_layout = VK_NULL_HANDLE;
    VkPipeline fo_pipe[3] = {};         // squeeze, stretch, the frame down to `proxy`
    VkSampler fo_sampler = VK_NULL_HANDLE;
    VkDescriptorPool fo_pool = VK_NULL_HANDLE;
    VkDescriptorSet fo_set[5] = {};     // squeeze `proxy`; the change onto `proxy`, onto `source`; `frame` down, `enc` down
    VkImageView fo_views[5] = {};       // proxy, squeezed, squeezed_work, work, source
    bool fo_down = false;               // the last two are written
    // the network spread over two frames (AmdnrControls::spread 2), amdnr_reuse.comp
    static constexpr uint32_t kTails = 16;   // at most two every three frames: a tail comes round after 24
    VkDescriptorSetLayout sp_layout = VK_NULL_HANDLE;
    VkPipelineLayout sp_pipe_layout = VK_NULL_HANDLE;
    VkPipeline sp_pipe = VK_NULL_HANDLE;
    VkSampler sp_sampler = VK_NULL_HANDLE;
    VkDescriptorPool sp_pool = VK_NULL_HANDLE;
    VkDescriptorSet sp_set[2] = {};     // this frame's edit into `edit`, the last one's in `shown`; and the other way round
    uint32_t flip = 0;                  // which of the two this frame uses
    VkBuffer sp_buffers[2] = {};
    VkDeviceMemory sp_memory[2] = {};
    VkCommandPool tail_pool = VK_NULL_HANDLE;
    VkCommandBuffer tails[kTails] = {};
    uint32_t tail = 0;                  // the newest recorded one
    uint32_t pending = 0;               // this many have not run: nothing else may run on this network before they have
    bool sp_fresh = true;               // `kept` has no layout yet
    struct Answer { uint32_t slot = 0; uint64_t at = 0; uint32_t age = 0; bool field = false; uint32_t tone = 0; bool mean = false; } coming, answer[2];   // tone: where its frame's light is
    uint64_t field_at[2] = {}; uint32_t field_age[2] = {};   // when each motion buffer was written, and how many frames back it points   // age: the motion field's
    uint32_t answers = 0, newest = 0, now_slot = 0, now_tone = 0, last_tone = 0;
    uint64_t held_at = 0;               // the frame that last wrote how good what it showed was
    uint64_t tick = 0;
    std::chrono::steady_clock::time_point sp_last{};
    std::vector<uint32_t> cuts;         // the steps the network can be cut before
    size_t cut = 0, cut2 = 0;           // cut2: a run over three frames has a second one
    bool thirds = false;                // what the timings below are of
    int8_t third_step[2] = {};          // which way each of its cuts moved last
    float phase_ms[3] = {};             // running averages: the frame that starts a run, the one that ends it, the one between
    int cut_step = 0, cut_wait = 0;     // which way the cut moved last; frames until it may move again
    uint8_t phase_of[kRing] = {};       // 1, 2, 3: those above; 0: a whole run
    VkQueryPool queries = VK_NULL_HANDLE;
    uint64_t recorded = 0;          // dispatches recorded so far
    float cut_gap = 0.0f;               // how uneven the cut before was
    float last_ms = 0.0f, last_frame_ms = 0.0f, split[5] = {};
    std::string error = "no error";

    static float env_float(const char* name, float otherwise) { const char* e = amdnr::own_env(name); return e && *e ? float(std::atof(e)) : otherwise; }
    static std::chrono::milliseconds stale_after() {   // so long without a frame: what was kept is of another picture (AMDNR_STALE_MS: slow offline replays)
        static const std::chrono::milliseconds ms(int(env_float("STALE_MS", 250.0f))); return ms;
    }
    void run(VkCommandBuffer cmd, const nr::ColourFrame& net, nr::Controls k, nr::NetworkSplit* split = nullptr) {
        k.temporal.enabled = false; k.temporal.interval = 1; k.reuse_every = 0;   // never a frame left out
        if (split) runtime->record_split(cmd, net, k, *split); else runtime->record(cmd, net, k);
    }

    bool reduced() const { return w != W || h != H; }
    bool foveated() const { return nw != w || nh != h; }

    Image make_image(uint32_t iw, uint32_t ih, VkFormat format, VkImageUsageFlags usage) {
        Image im; im.w = iw; im.h = ih; im.format = format;
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ii.imageType = VK_IMAGE_TYPE_2D; ii.format = format; ii.extent = {iw, ih, 1};
        ii.mipLevels = 1; ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL;
        ii.usage = usage; ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        vk_check(vkCreateImage(dev.device, &ii, nullptr, &im.image), "vkCreateImage");
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(dev.device, im.image, &req);
        uint32_t type = UINT32_MAX;
        for (uint32_t i = 0; i < mem.memoryTypeCount; ++i)
            if ((req.memoryTypeBits & (1u << i)) && (mem.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) { type = i; break; }
        if (type == UINT32_MAX) throw Failure(AMDNR_ERROR_VULKAN, "no device-local memory type for an image");
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size; ai.memoryTypeIndex = type;
        vk_check(vkAllocateMemory(dev.device, &ai, nullptr, &im.memory), "vkAllocateMemory");
        vk_check(vkBindImageMemory(dev.device, im.image, im.memory, 0), "vkBindImageMemory");
        return im;
    }
    void free_image(Image& im) {
        if (im.image) vkDestroyImage(dev.device, im.image, nullptr);
        if (im.memory) vkFreeMemory(dev.device, im.memory, nullptr);
        im = {};
    }

    static constexpr VkImageUsageFlags kUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                                                VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    void free_images() {
        for (VkImageView& v : hu_views) { if (v) vkDestroyImageView(dev.device, v, nullptr); v = VK_NULL_HANDLE; }
        if (hu_tiles) vkDestroyBuffer(dev.device, hu_tiles, nullptr);
        if (hu_memory) vkFreeMemory(dev.device, hu_memory, nullptr);
        hu_tiles = VK_NULL_HANDLE; hu_memory = VK_NULL_HANDLE; hu_fresh = true; free_image(hu_was); free_image(hu_kept);
        for (VkImageView& v : ke_views) { if (v) vkDestroyImageView(dev.device, v, nullptr); v = VK_NULL_HANDLE; }
        free_image(first);
        for (VkImageView& v : sh_views) { if (v) vkDestroyImageView(dev.device, v, nullptr); v = VK_NULL_HANDLE; }
        for (Image* im : {&sharp, &sharp_edit[0], &sharp_edit[1]}) free_image(*im);
        for (VkImageView& v : hdr_views) { if (v) vkDestroyImageView(dev.device, v, nullptr); v = VK_NULL_HANDLE; }
        for (VkImageView& v : st_views) { if (v) vkDestroyImageView(dev.device, v, nullptr); v = VK_NULL_HANDLE; }
        for (VkImageView& v : fo_views) { if (v) vkDestroyImageView(dev.device, v, nullptr); v = VK_NULL_HANDLE; }
        for (Image* im : {&squeezed, &squeezed_work}) free_image(*im);
        fo_down = false;
        if (st_cells) vkDestroyBuffer(dev.device, st_cells, nullptr);
        if (st_memory) vkFreeMemory(dev.device, st_memory, nullptr);
        st_cells = VK_NULL_HANDLE; st_memory = VK_NULL_HANDLE; st_last = {};
        for (Image* im : {&frame, &whole, &proxy, &work, &twin, &enc, &edit[0], &edit[1], &source, &shown[0], &shown[1], &kept[0][0], &kept[0][1], &kept[1][0], &kept[1][1]}) free_image(*im);
        for (int i = 0; i < 2; ++i) {
            if (sp_buffers[i]) vkDestroyBuffer(dev.device, sp_buffers[i], nullptr);
            if (sp_memory[i]) vkFreeMemory(dev.device, sp_memory[i], nullptr);
            sp_buffers[i] = VK_NULL_HANDLE; sp_memory[i] = VK_NULL_HANDLE;
        }
        pending = 0; halfway = false; half = 0; sp_fresh = true; answers = 0; cuts.clear(); field_age[0] = field_age[1] = 0;   // the network is made anew with these: no half run is left in it
    }
    void need_network_images() {
        if (!proxy.image) proxy = make_image(w, h, kF16, kUsage);
        if (!work.image) work = make_image(w, h, kF16, kUsage);
    }
    void need_hdr() {
        need_network_images();
        const VkDevice v = dev.device;
        // amdnr_hdr.comp's bindings: proxy, work, frame, (t3) sampled; frame, (u1), enc, edit0, edit1 stored
        constexpr uint32_t kUsed[7] = {0, 1, 2, 4, 6, 7, 8};
        const auto type = [](uint32_t b) { return b < 4 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; };
        if (!hdr_pipe[2]) {
            VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            if (!hdr_sampler) vk_check(vkCreateSampler(v, &si, nullptr, &hdr_sampler), "vkCreateSampler");
            VkDescriptorSetLayoutBinding b[7]{};
            for (uint32_t i = 0; i < 7; ++i) b[i] = {kUsed[i], type(kUsed[i]), 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            li.bindingCount = 7; li.pBindings = b;
            if (!hdr_layout) vk_check(vkCreateDescriptorSetLayout(v, &li, nullptr, &hdr_layout), "vkCreateDescriptorSetLayout");
            VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(w2::Constants)};
            VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            pi.setLayoutCount = 1; pi.pSetLayouts = &hdr_layout; pi.pushConstantRangeCount = 1; pi.pPushConstantRanges = &pr;
            if (!hdr_pipe_layout) vk_check(vkCreatePipelineLayout(v, &pi, nullptr, &hdr_pipe_layout), "vkCreatePipelineLayout");
            VkDescriptorPoolSize ps[2]{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 15}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 20}};
            VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            di.maxSets = 5; di.poolSizeCount = 2; di.pPoolSizes = ps;
            if (!hdr_pool) vk_check(vkCreateDescriptorPool(v, &di, nullptr, &hdr_pool), "vkCreateDescriptorPool");
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            ai.descriptorPool = hdr_pool; ai.descriptorSetCount = 1; ai.pSetLayouts = &hdr_layout;
            for (VkDescriptorSet& set : hdr_set) if (!set) vk_check(vkAllocateDescriptorSets(v, &ai, &set), "vkAllocateDescriptorSets");
            const struct { const uint32_t* code; size_t size; } code[3] = {
                {amdnr_hdr0_spv, sizeof amdnr_hdr0_spv}, {amdnr_hdr1_spv, sizeof amdnr_hdr1_spv}, {amdnr_hdr2_spv, sizeof amdnr_hdr2_spv}};
            for (uint32_t i = 0; i < 3; ++i) {
                if (hdr_pipe[i]) continue;
                VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
                mi.codeSize = code[i].size; mi.pCode = code[i].code;
                VkShaderModule module;
                vk_check(vkCreateShaderModule(v, &mi, nullptr, &module), "vkCreateShaderModule");
                VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
                ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module = module; ci.stage.pName = "main";
                ci.layout = hdr_pipe_layout;
                const VkResult r = vkCreateComputePipelines(v, VK_NULL_HANDLE, 1, &ci, nullptr, &hdr_pipe[i]);
                vkDestroyShaderModule(v, module, nullptr);
                vk_check(r, "vkCreateComputePipelines (HDR)");
            }
        }
        if (hdr_views[5]) return;
        if (!enc.image) enc = make_image(W, H, kPacked10, kUsage);
        for (Image& e : edit) if (!e.image) e = make_image(w, h, kF16, kUsage);
        const VkImage images[6] = {proxy.image, work.image, frame.image, enc.image, edit[0].image, edit[1].image};
        constexpr uint32_t kShows[7] = {0, 1, 2, 2, 3, 4, 5};   // which image each used binding is
        for (uint32_t i = 0; i < 6; ++i) {
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = images[i]; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = i == 2 ? frame.format : i == 3 ? enc.format : kF16;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (!hdr_views[i]) vk_check(vkCreateImageView(v, &vi, nullptr, &hdr_views[i]), "vkCreateImageView");
        }
        VkDescriptorImageInfo info[7]{};
        VkWriteDescriptorSet wr[7]{};
        for (uint32_t i = 0; i < 7; ++i) {
            info[i] = {kUsed[i] < 4 ? hdr_sampler : VK_NULL_HANDLE, hdr_views[kShows[i]], VK_IMAGE_LAYOUT_GENERAL};
            wr[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, hdr_set[0], kUsed[i], 0, 1, type(kUsed[i]), &info[i], nullptr, nullptr};
        }
        vkUpdateDescriptorSets(v, 7, wr, 0, nullptr);
    }
    // The pipelines with the context, the images (needs need_hdr()'s views) with the first frame that is to keep its HUD
    void need_hud(bool images) {
        const VkDevice v = dev.device;
        constexpr VkDescriptorType kType[5] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
        if (!hu_pipe[2]) {
            VkDescriptorSetLayoutBinding b[5]{};
            for (uint32_t i = 0; i < 5; ++i) b[i] = {i, kType[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; li.bindingCount = 5; li.pBindings = b;
            if (!hu_layout) vk_check(vkCreateDescriptorSetLayout(v, &li, nullptr, &hu_layout), "vkCreateDescriptorSetLayout");
            VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 20};
            VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            pi.setLayoutCount = 1; pi.pSetLayouts = &hu_layout; pi.pushConstantRangeCount = 1; pi.pPushConstantRanges = &pr;
            if (!hu_pipe_layout) vk_check(vkCreatePipelineLayout(v, &pi, nullptr, &hu_pipe_layout), "vkCreatePipelineLayout");
            VkDescriptorPoolSize ps[3]{{kType[0], 2}, {kType[1], 6}, {kType[3], 2}};
            VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; di.maxSets = 2; di.poolSizeCount = 3; di.pPoolSizes = ps;
            if (!hu_pool) vk_check(vkCreateDescriptorPool(v, &di, nullptr, &hu_pool), "vkCreateDescriptorPool");
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool = hu_pool; ai.descriptorSetCount = 1; ai.pSetLayouts = &hu_layout;
            for (VkDescriptorSet& set : hu_set) if (!set) vk_check(vkAllocateDescriptorSets(v, &ai, &set), "vkAllocateDescriptorSets");
            const struct { const uint32_t* code; size_t size; } code[3] = {{amdnr_hud0_spv, sizeof amdnr_hud0_spv}, {amdnr_hud1_spv, sizeof amdnr_hud1_spv}, {amdnr_hud2_spv, sizeof amdnr_hud2_spv}};
            for (uint32_t i = 0; i < 3; ++i) {
                if (hu_pipe[i]) continue;
                VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
                mi.codeSize = code[i].size; mi.pCode = code[i].code;
                VkShaderModule module; vk_check(vkCreateShaderModule(v, &mi, nullptr, &module), "vkCreateShaderModule");
                VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
                ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module = module; ci.stage.pName = "main"; ci.layout = hu_pipe_layout;
                const VkResult r = vkCreateComputePipelines(v, VK_NULL_HANDLE, 1, &ci, nullptr, &hu_pipe[i]);
                vkDestroyShaderModule(v, module, nullptr); vk_check(r, "vkCreateComputePipelines (HUD)");
            }
        }
        if (!images || hu_views[1]) return;
        if (!hu_was.image) hu_was = make_image(W, H, VK_FORMAT_R32_UINT, VK_IMAGE_USAGE_STORAGE_BIT);
        if (!hu_kept.image) hu_kept = make_image(W, H, kF16, VK_IMAGE_USAGE_STORAGE_BIT);
        hu_sharp = false;
        if (!hu_tiles) {
            VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bi.size = VkDeviceSize((W + 15) / 16) * ((H + 15) / 16) * 24; bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            vk_check(vkCreateBuffer(v, &bi, nullptr, &hu_tiles), "vkCreateBuffer");
        }
        if (!hu_memory) {
            VkMemoryRequirements req; vkGetBufferMemoryRequirements(v, hu_tiles, &req);
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = UINT32_MAX;
            for (uint32_t i = 0; i < mem.memoryTypeCount && ai.memoryTypeIndex == UINT32_MAX; ++i)
                if ((req.memoryTypeBits & (1u << i)) && (mem.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) ai.memoryTypeIndex = i;
            if (ai.memoryTypeIndex == UINT32_MAX) throw Failure(AMDNR_ERROR_VULKAN, "no device-local memory type for a buffer");
            vk_check(vkAllocateMemory(v, &ai, nullptr, &hu_memory), "vkAllocateMemory");
            vk_check(vkBindBufferMemory(v, hu_tiles, hu_memory, 0), "vkBindBufferMemory");
        }
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        for (int i = 0; i < 2; ++i) {
            const Image& im = i ? hu_kept : hu_was; vi.image = im.image; vi.format = im.format;
            if (!hu_views[i]) vk_check(vkCreateImageView(v, &vi, nullptr, &hu_views[i]), "vkCreateImageView");
        }
        const VkDescriptorImageInfo info[5] = {{hdr_sampler, hdr_views[2], VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, hdr_views[2], VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, hu_views[0], VK_IMAGE_LAYOUT_GENERAL}, {}, {VK_NULL_HANDLE, hu_views[1], VK_IMAGE_LAYOUT_GENERAL}};
        const VkDescriptorBufferInfo tiles{hu_tiles, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet wr[5]{};
        for (uint32_t i = 0; i < 5; ++i) wr[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, hu_set[0], i, 0, 1, kType[i], i != 3 ? &info[i] : nullptr, i != 3 ? nullptr : &tiles, nullptr};
        vkUpdateDescriptorSets(v, 5, wr, 0, nullptr);
        hu_fresh = true;
    }
    // Pass 0 with `frame` as the game drew it, pass 1 once the network's change is on it; `frame` in GENERAL
    void hud_pass(VkCommandBuffer cmd, uint32_t pass, bool linear, bool on_sharp = false) {
        if (!pass) {
            hu_odd ^= 1;
            for (VkImage im : {hu_was.image, hu_kept.image}) {
            const VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, hu_fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL,
                                         VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, im, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            }
        }
        const VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
        const uint32_t k[5] = {W, H, hu_odd, hu_fresh ? 1u : 0u, linear ? 1u : 0u};
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, hu_pipe_layout, 0, 1, &hu_set[on_sharp ? 1 : 0], 0, nullptr);
        vkCmdPushConstants(cmd, hu_pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof k, k);
        const uint32_t tw = (W + 15) / 16, th = (H + 15) / 16;
        if (!pass) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, hu_pipe[2]);
            vkCmdDispatch(cmd, (tw + 7) / 8, (th + 7) / 8, 1);
            settle(cmd);
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, hu_pipe[pass]);
        vkCmdDispatch(cmd, tw, th, 1);
        hu_fresh = false;
    }
    // The pipelines with the context; the images with the first frame sharpened that way (after need_hdr, need_spread and need_hud)
    void need_sharpen(bool images) {
        const VkDevice v = dev.device;
        constexpr VkDescriptorType kSampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kStored = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        if (!sh_pipe[1]) {
            VkDescriptorSetLayoutBinding b[4]{}; for (uint32_t i = 0; i < 4; ++i) b[i] = {i, i < 2 ? kSampled : kStored, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; li.bindingCount = 4; li.pBindings = b;
            if (!sh_layout) vk_check(vkCreateDescriptorSetLayout(v, &li, nullptr, &sh_layout), "vkCreateDescriptorSetLayout");
            VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 20};
            VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pi.setLayoutCount = 1; pi.pSetLayouts = &sh_layout; pi.pushConstantRangeCount = 1; pi.pPushConstantRanges = &pr;
            if (!sh_pipe_layout) vk_check(vkCreatePipelineLayout(v, &pi, nullptr, &sh_pipe_layout), "vkCreatePipelineLayout");
            VkDescriptorPoolSize ps[2]{{kSampled, 6}, {kStored, 6}};
            VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; di.maxSets = 3; di.poolSizeCount = 2; di.pPoolSizes = ps;
            if (!sh_pool) vk_check(vkCreateDescriptorPool(v, &di, nullptr, &sh_pool), "vkCreateDescriptorPool");
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool = sh_pool; ai.descriptorSetCount = 1; ai.pSetLayouts = &sh_layout;
            for (VkDescriptorSet& set : sh_set) if (!set) vk_check(vkAllocateDescriptorSets(v, &ai, &set), "vkAllocateDescriptorSets");
            const struct { const uint32_t* code; size_t size; } code[2] = {{amdnr_sharpen0_spv, sizeof amdnr_sharpen0_spv}, {amdnr_sharpen1_spv, sizeof amdnr_sharpen1_spv}};
            for (uint32_t i = 0; i < 2; ++i) {
                if (sh_pipe[i]) continue;
                VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = code[i].size; mi.pCode = code[i].code;
                VkShaderModule module; vk_check(vkCreateShaderModule(v, &mi, nullptr, &module), "vkCreateShaderModule");
                VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
                ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module = module; ci.stage.pName = "main"; ci.layout = sh_pipe_layout;
                const VkResult r = vkCreateComputePipelines(v, VK_NULL_HANDLE, 1, &ci, nullptr, &sh_pipe[i]);
                vkDestroyShaderModule(v, module, nullptr); vk_check(r, "vkCreateComputePipelines (sharpen)");
            }
        }
        if (!images) return;
        const auto view = [&](VkImageView& to, const Image& im) {
            if (to) return;
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = im.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = im.format; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vk_check(vkCreateImageView(v, &vi, nullptr, &to), "vkCreateImageView");
        };
        const auto put = [&](VkDescriptorSet set, uint32_t b, VkDescriptorType type, VkImageView im) {
            const VkDescriptorImageInfo info{type == kSampled ? hdr_sampler : VK_NULL_HANDLE, im, VK_IMAGE_LAYOUT_GENERAL};
            const VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, b, 0, 1, type, &info, nullptr, nullptr}; vkUpdateDescriptorSets(v, 1, &wr, 0, nullptr);
        };
        if (sharpen_kind == 0) {
            if (!sh_views[0]) {
                if (!sharp.image) sharp = make_image(W, H, kF16, kUsage);
                view(sh_views[0], sharp);
                put(sh_set[0], 0, kSampled, hdr_views[2]); put(sh_set[0], 1, kSampled, hdr_views[2]); put(sh_set[0], 2, kStored, sh_views[0]); put(sh_set[0], 3, kStored, sh_views[0]);
                hu_sharp = false;
            }
            if (hud && !hu_sharp) {   // the HUD goes back over the sharpened picture
                put(hu_set[1], 0, kSampled, sh_views[0]); put(hu_set[1], 1, kStored, sh_views[0]); put(hu_set[1], 2, kStored, hu_views[0]); put(hu_set[1], 4, kStored, hu_views[1]);
                const VkDescriptorBufferInfo tiles{hu_tiles, 0, VK_WHOLE_SIZE};
                const VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, hu_set[1], 3, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &tiles, nullptr}; vkUpdateDescriptorSets(v, 1, &wr, 0, nullptr);
                hu_sharp = true;
            }
        } else if (!sh_views[1]) {
            for (int i = 0; i < 2; ++i) { if (!sharp_edit[i].image) sharp_edit[i] = make_image(w, h, kF16, kUsage); view(sh_views[1 + i], sharp_edit[i]); }
            for (int i = 0; i < 2; ++i) for (uint32_t k = 0; k < 2; ++k) { put(sh_set[1 + i], k, kSampled, hdr_views[(i ? 11 : 4) + k]); put(sh_set[1 + i], 2 + k, kStored, sh_views[1 + k]); }
            for (uint32_t k = 0; k < 3; ++k) put(hdr_set[4], k, kSampled, hdr_views[k]);
            put(hdr_set[4], 4, kStored, hdr_views[2]); put(hdr_set[4], 6, kStored, hdr_views[3]); put(hdr_set[4], 7, kStored, sh_views[1]); put(hdr_set[4], 8, kStored, sh_views[2]);
        }
    }
    bool hu_sharp = false;   // hu_set[1] is written for these images
    void sharpen_pass(VkCommandBuffer cmd, uint32_t pass, uint32_t set, bool linear, bool hdr = false) {   // its inputs in GENERAL and written by compute
        settle(cmd);
        const auto fresh = [&](const Image& im) { 
            const VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                         VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, im.image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b); };
        if (pass) { fresh(sharp_edit[0]); fresh(sharp_edit[1]); } else fresh(sharp);
        const struct { int32_t x, y; float amount; uint32_t linear, hdr; } k{int32_t(pass ? w : W), int32_t(pass ? h : H), sharpen, linear, hdr};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, sh_pipe[pass]);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, sh_pipe_layout, 0, 1, &sh_set[set], 0, nullptr);
        vkCmdPushConstants(cmd, sh_pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof k, &k);
        vkCmdDispatch(cmd, uint32_t(k.x + 7) / 8, uint32_t(k.y + 7) / 8, 1);
        settle(cmd);
    }
    void need_keep() {
        const VkDevice v = dev.device;
        if (!ke_pipe) {
            VkDescriptorSetLayoutBinding b[2]{};
            for (uint32_t i = 0; i < 2; ++i) b[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; li.bindingCount = 2; li.pBindings = b;
            vk_check(vkCreateDescriptorSetLayout(v, &li, nullptr, &ke_layout), "vkCreateDescriptorSetLayout");
            VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 8};
            VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            pi.setLayoutCount = 1; pi.pSetLayouts = &ke_layout; pi.pushConstantRangeCount = 1; pi.pPushConstantRanges = &pr;
            vk_check(vkCreatePipelineLayout(v, &pi, nullptr, &ke_pipe_layout), "vkCreatePipelineLayout");
            VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2};
            VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; di.maxSets = 1; di.poolSizeCount = 1; di.pPoolSizes = &ps;
            vk_check(vkCreateDescriptorPool(v, &di, nullptr, &ke_pool), "vkCreateDescriptorPool");
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool = ke_pool; ai.descriptorSetCount = 1; ai.pSetLayouts = &ke_layout;
            vk_check(vkAllocateDescriptorSets(v, &ai, &ke_set), "vkAllocateDescriptorSets");
            VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = sizeof amdnr_keep_spv; mi.pCode = amdnr_keep_spv;
            VkShaderModule module; vk_check(vkCreateShaderModule(v, &mi, nullptr, &module), "vkCreateShaderModule");
            VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module = module; ci.stage.pName = "main"; ci.layout = ke_pipe_layout;
            const VkResult r = vkCreateComputePipelines(v, VK_NULL_HANDLE, 1, &ci, nullptr, &ke_pipe);
            vkDestroyShaderModule(v, module, nullptr); vk_check(r, "vkCreateComputePipelines (keep)");
        }
        if (first.image) return;
        first = make_image(w, h, kF16, kUsage);
        for (uint32_t i = 0; i < 2; ++i) {
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = i ? work.image : first.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = kF16;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vk_check(vkCreateImageView(v, &vi, nullptr, &ke_views[i]), "vkCreateImageView");
            const VkDescriptorImageInfo info{VK_NULL_HANDLE, ke_views[i], VK_IMAGE_LAYOUT_GENERAL};
            const VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ke_set, i, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &info, nullptr, nullptr};
            vkUpdateDescriptorSets(v, 1, &wr, 0, nullptr);
        }
    }
    void need_steady() {
        need_network_images();
        const VkDevice v = dev.device;
        if (!st_pipe) {
            VkDescriptorSetLayoutBinding b[3]{};
            for (uint32_t i = 0; i < 3; ++i)
                b[i] = {i, i < 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            li.bindingCount = 3; li.pBindings = b;
            if (!st_layout) vk_check(vkCreateDescriptorSetLayout(v, &li, nullptr, &st_layout), "vkCreateDescriptorSetLayout");
            VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
            VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            pi.setLayoutCount = 1; pi.pSetLayouts = &st_layout; pi.pushConstantRangeCount = 1; pi.pPushConstantRanges = &pr;
            if (!st_pipe_layout) vk_check(vkCreatePipelineLayout(v, &pi, nullptr, &st_pipe_layout), "vkCreatePipelineLayout");
            VkDescriptorPoolSize ps[2]{{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2}};
            VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            di.maxSets = 2; di.poolSizeCount = 2; di.pPoolSizes = ps;
            if (!st_pool) vk_check(vkCreateDescriptorPool(v, &di, nullptr, &st_pool), "vkCreateDescriptorPool");
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            ai.descriptorPool = st_pool; ai.descriptorSetCount = 1; ai.pSetLayouts = &st_layout;
            for (VkDescriptorSet& set : st_set) if (!set) vk_check(vkAllocateDescriptorSets(v, &ai, &set), "vkAllocateDescriptorSets");
            VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            mi.codeSize = sizeof amdnr_steady_spv; mi.pCode = amdnr_steady_spv;
            VkShaderModule module;
            vk_check(vkCreateShaderModule(v, &mi, nullptr, &module), "vkCreateShaderModule");
            VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module = module; ci.stage.pName = "main";
            ci.layout = st_pipe_layout;
            const VkResult r = vkCreateComputePipelines(v, VK_NULL_HANDLE, 1, &ci, nullptr, &st_pipe);
            vkDestroyShaderModule(v, module, nullptr);
            vk_check(r, "vkCreateComputePipelines (steady)");
        }
        if (st_views[1]) return;
        if (!st_cells) {
            VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bi.size = VkDeviceSize((w + 15) / 16) * ((h + 15) / 16) * 32; bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            vk_check(vkCreateBuffer(v, &bi, nullptr, &st_cells), "vkCreateBuffer");
        }
        if (!st_memory) {
            VkMemoryRequirements req; vkGetBufferMemoryRequirements(v, st_cells, &req);
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = UINT32_MAX;
            for (uint32_t i = 0; i < mem.memoryTypeCount && ai.memoryTypeIndex == UINT32_MAX; ++i)
                if ((req.memoryTypeBits & (1u << i)) && (mem.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) ai.memoryTypeIndex = i;
            if (ai.memoryTypeIndex == UINT32_MAX) throw Failure(AMDNR_ERROR_VULKAN, "no device-local memory type for a buffer");
            vk_check(vkAllocateMemory(v, &ai, nullptr, &st_memory), "vkAllocateMemory");
            vk_check(vkBindBufferMemory(v, st_cells, st_memory, 0), "vkBindBufferMemory");
        }
        VkDescriptorImageInfo info[2]{}; VkDescriptorBufferInfo cells{st_cells, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet wr[3]{};
        for (uint32_t i = 0; i < 2; ++i) {
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = i ? work.image : proxy.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = kF16;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (!st_views[i]) vk_check(vkCreateImageView(v, &vi, nullptr, &st_views[i]), "vkCreateImageView");
            info[i] = {VK_NULL_HANDLE, st_views[i], VK_IMAGE_LAYOUT_GENERAL};
            wr[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, st_set[0], i, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &info[i], nullptr, nullptr};
        }
        wr[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, st_set[0], 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &cells, nullptr};
        vkUpdateDescriptorSets(v, 3, wr, 0, nullptr);
    }
    void steady_passes(VkCommandBuffer cmd, uint32_t set = 0) {   // proxy and work in GENERAL, readable by compute
        const auto now = std::chrono::steady_clock::now();
        const bool fresh = now - st_last > stale_after();   // the first frame, or NR was off for a while
        st_last = now;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, st_pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, st_pipe_layout, 0, 1, &st_set[set], 0, nullptr);
        const uint32_t gx = (w + 15) / 16, gy = (h + 15) / 16;
        for (uint32_t pass = 0; pass < 3; ++pass) {
            VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                              VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
            const uint32_t pc[4] = {pass, w, h, fresh ? 1u : 0u};
            vkCmdPushConstants(cmd, st_pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
            if (pass == 1) vkCmdDispatch(cmd, (gx + 15) / 16, (gy + 15) / 16, 1); else vkCmdDispatch(cmd, gx, gy, 1);
        }
    }
    void need_fovea_pipes() {
        const VkDevice v = dev.device;
        if (!fo_pipe[2]) {
            VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            si.magFilter = si.minFilter = VK_FILTER_LINEAR;
            si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            if (!fo_sampler) vk_check(vkCreateSampler(v, &si, nullptr, &fo_sampler), "vkCreateSampler");
            VkDescriptorSetLayoutBinding b[4]{};
            for (uint32_t i = 0; i < 4; ++i) b[i] = {i, i < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; li.bindingCount = 4; li.pBindings = b;
            if (!fo_layout) vk_check(vkCreateDescriptorSetLayout(v, &li, nullptr, &fo_layout), "vkCreateDescriptorSetLayout");
            VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
            VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            pi.setLayoutCount = 1; pi.pSetLayouts = &fo_layout; pi.pushConstantRangeCount = 1; pi.pPushConstantRanges = &pr;
            if (!fo_pipe_layout) vk_check(vkCreatePipelineLayout(v, &pi, nullptr, &fo_pipe_layout), "vkCreatePipelineLayout");
            VkDescriptorPoolSize ps[2]{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 15}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 5}};
            VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; di.maxSets = 5; di.poolSizeCount = 2; di.pPoolSizes = ps;
            if (!fo_pool) vk_check(vkCreateDescriptorPool(v, &di, nullptr, &fo_pool), "vkCreateDescriptorPool");
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool = fo_pool; ai.descriptorSetCount = 1; ai.pSetLayouts = &fo_layout;
            for (VkDescriptorSet& set : fo_set) if (!set) vk_check(vkAllocateDescriptorSets(v, &ai, &set), "vkAllocateDescriptorSets");
            const struct { const uint32_t* code; size_t size; } code[3] = {{amdnr_fovea0_spv, sizeof amdnr_fovea0_spv}, {amdnr_fovea1_spv, sizeof amdnr_fovea1_spv}, {amdnr_fovea2_spv, sizeof amdnr_fovea2_spv}};
            for (uint32_t i = 0; i < 3; ++i) {
                if (fo_pipe[i]) continue;
                VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = code[i].size; mi.pCode = code[i].code;
                VkShaderModule module;
                vk_check(vkCreateShaderModule(v, &mi, nullptr, &module), "vkCreateShaderModule");
                VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
                ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module = module; ci.stage.pName = "main"; ci.layout = fo_pipe_layout;
                const VkResult r = vkCreateComputePipelines(v, VK_NULL_HANDLE, 1, &ci, nullptr, &fo_pipe[i]);
                vkDestroyShaderModule(v, module, nullptr);
                vk_check(r, "vkCreateComputePipelines (foveated)");
            }
        }
    }
    // `frame` or `enc` (hdr) -> `proxy`; needs need_hdr()'s views
    void need_down() {
        need_fovea_pipes();
        if (fo_down) return;
        for (uint32_t i = 0; i < 2; ++i) {
            const VkDescriptorImageInfo in{fo_sampler, hdr_views[2 + i], VK_IMAGE_LAYOUT_GENERAL}, out{VK_NULL_HANDLE, hdr_views[0], VK_IMAGE_LAYOUT_GENERAL};
            const VkWriteDescriptorSet wr[2]{{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, fo_set[3 + i], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &in, nullptr, nullptr},
                                             {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, fo_set[3 + i], 3, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &out, nullptr, nullptr}};
            vkUpdateDescriptorSets(dev.device, 2, wr, 0, nullptr);
        }
        fo_down = true;
    }
    void need_fovea() {
        need_network_images(); need_fovea_pipes();
        const VkDevice v = dev.device;
        if (fo_views[4]) return;
        if (!squeezed.image) squeezed = make_image(nw, nh, kF16, kUsage);
        if (!squeezed_work.image) squeezed_work = make_image(nw, nh, kF16, kUsage);
        if (!source.image) source = make_image(w, h, kF16, kUsage);
        const VkImage images[5] = {proxy.image, squeezed.image, squeezed_work.image, work.image, source.image};
        for (uint32_t i = 0; i < 5; ++i) {
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = images[i]; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = kF16; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (!fo_views[i]) vk_check(vkCreateImageView(v, &vi, nullptr, &fo_views[i]), "vkCreateImageView");
        }
        for (uint32_t set = 0; set < 3; ++set) {
            const VkImageView shows[4] = {fo_views[set == 2 ? 4 : 0], fo_views[1], fo_views[2], fo_views[set ? 3 : 1]};
            VkDescriptorImageInfo info[4]{}; VkWriteDescriptorSet wr[4]{};
            for (uint32_t i = 0; i < 4; ++i) {
                info[i] = {i < 3 ? fo_sampler : VK_NULL_HANDLE, shows[i], VK_IMAGE_LAYOUT_GENERAL};
                wr[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, fo_set[set], i, 0, 1, i < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &info[i], nullptr, nullptr};
            }
            vkUpdateDescriptorSets(v, 4, wr, 0, nullptr);
        }
    }
    void fovea_pass(VkCommandBuffer cmd, uint32_t set) {
        const bool down = set > 2;
        const int32_t pc[4] = {int32_t(w), int32_t(h), int32_t(down ? W : nw), int32_t(down ? H : nh)};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, fo_pipe[down ? 2 : set ? 1 : 0]);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, fo_pipe_layout, 0, 1, &fo_set[set], 0, nullptr);
        vkCmdPushConstants(cmd, fo_pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        vkCmdDispatch(cmd, ((set ? w : nw) + 7) / 8, ((set ? h : nh) + 7) / 8, 1);
    }
    void need_spread() {
        need_steady(); need_hdr(); need_down();
        const VkDevice v = dev.device;
        constexpr uint32_t n = 11;
        const auto type = [](uint32_t b) { return b == 5 || b == 6 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : b == 3 || b == 4 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; };
        if (!sp_pipe) {
            VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            si.magFilter = si.minFilter = VK_FILTER_LINEAR;
            si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            if (!sp_sampler) vk_check(vkCreateSampler(v, &si, nullptr, &sp_sampler), "vkCreateSampler");
            VkDescriptorSetLayoutBinding b[n]{};
            for (uint32_t i = 0; i < n; ++i) b[i] = {i, type(i), 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            li.bindingCount = n; li.pBindings = b;
            if (!sp_layout) vk_check(vkCreateDescriptorSetLayout(v, &li, nullptr, &sp_layout), "vkCreateDescriptorSetLayout");
            VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Reuse)};
            VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            pi.setLayoutCount = 1; pi.pSetLayouts = &sp_layout; pi.pushConstantRangeCount = 1; pi.pPushConstantRanges = &pr;
            if (!sp_pipe_layout) vk_check(vkCreatePipelineLayout(v, &pi, nullptr, &sp_pipe_layout), "vkCreatePipelineLayout");
            VkDescriptorPoolSize ps[3]{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 14}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4}};
            VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            di.maxSets = 2; di.poolSizeCount = 3; di.pPoolSizes = ps;
            if (!sp_pool) vk_check(vkCreateDescriptorPool(v, &di, nullptr, &sp_pool), "vkCreateDescriptorPool");
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            ai.descriptorPool = sp_pool; ai.descriptorSetCount = 1; ai.pSetLayouts = &sp_layout;
            for (VkDescriptorSet& set : sp_set) if (!set) vk_check(vkAllocateDescriptorSets(v, &ai, &set), "vkAllocateDescriptorSets");
            if (!tail_pool) {
                VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
                ci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; ci.queueFamilyIndex = dev.queue_family;
                vk_check(vkCreateCommandPool(v, &ci, nullptr, &tail_pool), "vkCreateCommandPool");
                VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, tail_pool, VK_COMMAND_BUFFER_LEVEL_SECONDARY, kTails};
                vk_check(vkAllocateCommandBuffers(v, &ca, tails), "vkAllocateCommandBuffers");
            }
            VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            mi.codeSize = sizeof amdnr_reuse_spv; mi.pCode = amdnr_reuse_spv;
            VkShaderModule module;
            vk_check(vkCreateShaderModule(v, &mi, nullptr, &module), "vkCreateShaderModule");
            VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module = module; ci.stage.pName = "main";
            ci.layout = sp_pipe_layout;
            const VkResult r = vkCreateComputePipelines(v, VK_NULL_HANDLE, 1, &ci, nullptr, &sp_pipe);
            vkDestroyShaderModule(v, module, nullptr);
            vk_check(r, "vkCreateComputePipelines (spread)");
        }
        if (!cuts.empty()) return;
        if (!source.image) source = make_image(w, h, kF16, kUsage);
        for (auto& k : kept) for (Image& e : k) if (!e.image) e = make_image(w, h, kF16, kUsage);
        for (Image& e : shown) if (!e.image) e = make_image(w, h, kF16, kUsage);
        const VkDeviceSize blocks = VkDeviceSize((w + 7) / 8) * ((h + 7) / 8);
        const VkDeviceSize bytes[2] = {16 * (VkDeviceSize((w + 1) / 2) * ((h + 1) / 2) + blocks) + 5 * 12 * blocks, 16 * (12 * blocks + VkDeviceSize((w + 15) / 16) * ((h + 15) / 16))};
        for (uint32_t i = 0; i < 2; ++i) {
            if (sp_memory[i]) continue;
            VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = bytes[i]; bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            if (!sp_buffers[i]) vk_check(vkCreateBuffer(v, &bi, nullptr, &sp_buffers[i]), "vkCreateBuffer");
            VkMemoryRequirements req; vkGetBufferMemoryRequirements(v, sp_buffers[i], &req);
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = UINT32_MAX;
            for (uint32_t t = 0; t < mem.memoryTypeCount && ai.memoryTypeIndex == UINT32_MAX; ++t)
                if ((req.memoryTypeBits & (1u << t)) && (mem.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) ai.memoryTypeIndex = t;
            if (ai.memoryTypeIndex == UINT32_MAX) throw Failure(AMDNR_ERROR_VULKAN, "no device-local memory type for a buffer");
            vk_check(vkAllocateMemory(v, &ai, nullptr, &sp_memory[i]), "vkAllocateMemory");
            vk_check(vkBindBufferMemory(v, sp_buffers[i], sp_memory[i], 0), "vkBindBufferMemory");
        }
        const auto view = [&](VkImageView& to, VkImage image) {
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = kF16;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (!to) vk_check(vkCreateImageView(v, &vi, nullptr, &to), "vkCreateImageView");
        };
        view(st_views[2], source.image); view(hdr_views[6], source.image);
        for (int i = 0; i < 4; ++i) view(hdr_views[7 + i], kept[i / 2][i % 2].image);
        for (int i = 0; i < 2; ++i) view(hdr_views[11 + i], shown[i].image);
        const auto image = [&](VkDescriptorSet set, uint32_t binding, VkDescriptorType t, VkImageView vw, VkSampler smp) {
            const VkDescriptorImageInfo info{smp, vw, VK_IMAGE_LAYOUT_GENERAL};
            const VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, binding, 0, 1, t, &info, nullptr, nullptr};
            vkUpdateDescriptorSets(v, 1, &wr, 0, nullptr);
        };
        const auto buffer = [&](VkDescriptorSet set, uint32_t binding, VkBuffer b) {
            const VkDescriptorBufferInfo info{b, 0, VK_WHOLE_SIZE};
            const VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, binding, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &info, nullptr};
            vkUpdateDescriptorSets(v, 1, &wr, 0, nullptr);
        };
        constexpr auto kSampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; constexpr auto kStored = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        image(st_set[1], 0, kStored, st_views[2], VK_NULL_HANDLE); image(st_set[1], 1, kStored, st_views[1], VK_NULL_HANDLE); buffer(st_set[1], 2, st_cells);
        for (uint32_t i = 0; i < 2; ++i) {
            const VkDescriptorSet set = hdr_set[1 + i];
            image(set, 0, kSampled, hdr_views[6], hdr_sampler); image(set, 1, kSampled, hdr_views[1], hdr_sampler); image(set, 2, kSampled, hdr_views[2], hdr_sampler);
            image(set, 4, kStored, hdr_views[2], VK_NULL_HANDLE); image(set, 6, kStored, hdr_views[3], VK_NULL_HANDLE);
            image(set, 7, kStored, hdr_views[7 + 2 * i], VK_NULL_HANDLE); image(set, 8, kStored, hdr_views[8 + 2 * i], VK_NULL_HANDLE);
        }
        for (uint32_t i = 0; i < 2; ++i) {
            const VkDescriptorSet set = sp_set[i];
            image(set, 0, kSampled, hdr_views[0], sp_sampler);
            image(set, 1, kSampled, hdr_views[7], sp_sampler); image(set, 2, kSampled, hdr_views[8], sp_sampler);
            image(set, 7, kSampled, hdr_views[9], sp_sampler); image(set, 8, kSampled, hdr_views[10], sp_sampler);
            for (uint32_t k = 0; k < 2; ++k) {
                image(set, 9 + k, kSampled, hdr_views[(i ? 4 : 11) + k], sp_sampler);
                image(set, 3 + k, kStored, hdr_views[(i ? 11 : 4) + k], VK_NULL_HANDLE);
            }
            buffer(set, 5, sp_buffers[0]); buffer(set, 6, sp_buffers[1]);
        }
        image(hdr_set[3], 0, kSampled, hdr_views[0], hdr_sampler); image(hdr_set[3], 1, kSampled, hdr_views[1], hdr_sampler); image(hdr_set[3], 2, kSampled, hdr_views[2], hdr_sampler);
        image(hdr_set[3], 4, kStored, hdr_views[2], VK_NULL_HANDLE); image(hdr_set[3], 6, kStored, hdr_views[3], VK_NULL_HANDLE);
        image(hdr_set[3], 7, kStored, hdr_views[11], VK_NULL_HANDLE); image(hdr_set[3], 8, kStored, hdr_views[12], VK_NULL_HANDLE);
        cuts = runtime->split_points();
        if (cuts.empty()) throw Failure(AMDNR_ERROR_INTERNAL, "the network cannot be split");
        own_cuts = cuts.size();
        double more = 0.0;   // the further passes' time, the first one's network being 1
        const auto time = [&](const AmdnrContext_T* p) { return 0.1 + 1.3 * double(p->nw) * p->nh / (double(nw) * nh); };
        for (const AmdnrContext_T* p = inner; p; p = p->inner) more += time(p);
        double at = first_cut() + 0.5 * more;
        if (inner) { const std::vector<uint32_t> k = inner->runtime->split_points(); cuts.insert(cuts.end(), k.begin(), k.end()); }
        if (inner && at >= 1.0) at = double(own_cuts) + (at - 1.0) / time(inner) * double(cuts.size() - own_cuts); else at *= double(own_cuts);
        cut = std::min(size_t(at), cuts.size() - 1);
        cut_step = 0; cut_wait = 0; for (float& p : phase_ms) p = 0.0f;
        cut = std::min(cut, cuts.size() - 1); thirds = false;
    }
    static double first_cut() { const char* e = amdnr::own_env("CUT"); return e && *e ? std::atof(e) : 0.4; }
    struct Reuse { uint32_t pass; int32_t w, h; uint32_t now, then, which, from; float scale, older; uint32_t sdr, still; float keep = 0.0f, step = 0.0f; uint32_t back = 0, tone_now = 0, tone_then = 0, tone_last = 0, flip = 0, past = 0; };
    static void settle(VkCommandBuffer cmd) {   // one compute pass before the next
        const VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
    }
    void reuse_pass(VkCommandBuffer cmd, const Reuse& k) {
        static constexpr uint32_t size[6] = {16, 128, 64, 8, 64, 64};
        const uint32_t g = size[k.pass];
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, sp_pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, sp_pipe_layout, 0, 1, &sp_set[flip], 0, nullptr);
        vkCmdPushConstants(cmd, sp_pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof k, &k);
        vkCmdDispatch(cmd, (w + g - 1) / g, (h + g - 1) / g, 1);
        settle(cmd);
    }
    // The motion from this frame (luminance in `now`) to the one answer `i` was made for
    void find_motion(VkCommandBuffer cmd, Reuse k, uint32_t i) {
        Answer& a = answer[i];
        const uint32_t age = uint32_t(tick - a.at);
        const uint32_t from = a.field ? i : i ^ 1;
        k.which = i; k.then = a.slot; k.tone_then = a.tone; k.from = from; k.scale = field_age[from] && tick - field_at[from] <= 1 ? float(age) / float(field_age[from]) : 0.0f;
        k.pass = 1; reuse_pass(cmd, k);
        k.pass = 2; reuse_pass(cmd, k);
        a.age = age; a.field = true; field_age[i] = age; field_at[i] = tick;
    }
    // The same for a run over three frames: the more uneven of its two pairs first
    void balance3() {
        if (cut_wait > 0) { --cut_wait; return; }
        const float a = phase_ms[0] - phase_ms[2], b = phase_ms[2] - phase_ms[1];
        for (const float p : phase_ms) if (p <= 0.0f) return;
        const int i = std::fabs(a) >= std::fabs(b) ? 0 : 1; const float d = i ? b : a;
        if (std::fabs(d) < 0.5f) return;
        const int step = d > 0.0f ? -1 : 1;
        size_t& at = i ? cut2 : cut; const int64_t to = int64_t(at) + step;
        const bool fits = i ? to > int64_t(cut) && to < int64_t(cuts.size()) : to >= 0 && to < int64_t(cut2);
        if (!fits || (third_step[i] && third_step[i] != step)) { third_step[i] = 0; cut_wait = 1200; return; }   // between two cuts
        at = size_t(to); third_step[i] = int8_t(step); cut_wait = 24;
        for (float& p : phase_ms) p = 0.0f;
    }
    // Two frames a run or three: the cuts to begin with
    void set_thirds(bool on) {
        if (thirds == on) return;
        thirds = on; cut_step = 0; cut_wait = 24; third_step[0] = third_step[1] = 0;
        for (float& p : phase_ms) p = 0.0f;
        const double n = double(cuts.size());
        if (on) { cut = size_t(0.22 * n); cut2 = std::min(std::max(cut + 1, size_t(0.48 * n)), cuts.size() - 1); }
        else cut = std::min(size_t(first_cut() * n), cuts.size() - 1);
    }
    // Moves the cut so that both frames of a run take the same time
    void balance() {
        if (cut_wait > 0) { --cut_wait; return; }
        const float d = phase_ms[0] - phase_ms[1];
        if (phase_ms[0] <= 0.0f || phase_ms[1] <= 0.0f || std::fabs(d) < 0.5f) return;
        const int step = d > 0.0f ? -1 : 1;
        if (cut_step && step != cut_step) {   // between two cuts: stay at the better one for a while
            if (std::fabs(d) > cut_gap) { cut = size_t(int64_t(cut) + step); phase_ms[0] = phase_ms[1] = 0.0f; }
            cut_wait = 1200; cut_step = 0; return;
        }
        if ((step < 0 && cut == 0) || (step > 0 && cut + 1 >= cuts.size())) return;
        cut = size_t(int64_t(cut) + step); cut_step = step; cut_gap = std::fabs(d); cut_wait = 24;
        phase_ms[0] = phase_ms[1] = 0.0f;
    }
    void hdr_pass(VkCommandBuffer cmd, uint32_t pass, const w2::Constants& k, uint32_t set = 0) {
        const uint32_t x = pass == 1 ? w : W, y = pass == 1 ? h : H;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, hdr_pipe[pass]);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, hdr_pipe_layout, 0, 1, &hdr_set[set], 0, nullptr);
        vkCmdPushConstants(cmd, hdr_pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof k, &k);
        vkCmdDispatch(cmd, (x + 7) / 8, (y + 7) / 8, 1);
    }
    void release() {   // everything but the context itself
        runtime.reset();
        stage.reset();
        free_images();
        for (VkPipeline v : hdr_pipe) if (v) vkDestroyPipeline(dev.device, v, nullptr);
        if (hdr_sampler) vkDestroySampler(dev.device, hdr_sampler, nullptr);
        if (hdr_pool) vkDestroyDescriptorPool(dev.device, hdr_pool, nullptr);
        if (hdr_pipe_layout) vkDestroyPipelineLayout(dev.device, hdr_pipe_layout, nullptr);
        if (hdr_layout) vkDestroyDescriptorSetLayout(dev.device, hdr_layout, nullptr);
        for (VkPipeline v : hu_pipe) if (v) vkDestroyPipeline(dev.device, v, nullptr);
        if (hu_pool) vkDestroyDescriptorPool(dev.device, hu_pool, nullptr);
        if (hu_pipe_layout) vkDestroyPipelineLayout(dev.device, hu_pipe_layout, nullptr);
        if (hu_layout) vkDestroyDescriptorSetLayout(dev.device, hu_layout, nullptr);
        for (VkPipeline v : sh_pipe) if (v) vkDestroyPipeline(dev.device, v, nullptr);
        if (sh_pool) vkDestroyDescriptorPool(dev.device, sh_pool, nullptr);
        if (sh_pipe_layout) vkDestroyPipelineLayout(dev.device, sh_pipe_layout, nullptr);
        if (sh_layout) vkDestroyDescriptorSetLayout(dev.device, sh_layout, nullptr);
        if (ke_pipe) vkDestroyPipeline(dev.device, ke_pipe, nullptr);
        if (ke_pool) vkDestroyDescriptorPool(dev.device, ke_pool, nullptr);
        if (ke_pipe_layout) vkDestroyPipelineLayout(dev.device, ke_pipe_layout, nullptr);
        if (ke_layout) vkDestroyDescriptorSetLayout(dev.device, ke_layout, nullptr);
        if (st_pipe) vkDestroyPipeline(dev.device, st_pipe, nullptr);
        if (st_pool) vkDestroyDescriptorPool(dev.device, st_pool, nullptr);
        if (st_pipe_layout) vkDestroyPipelineLayout(dev.device, st_pipe_layout, nullptr);
        if (st_layout) vkDestroyDescriptorSetLayout(dev.device, st_layout, nullptr);
        for (VkPipeline v : fo_pipe) if (v) vkDestroyPipeline(dev.device, v, nullptr);
        if (fo_sampler) vkDestroySampler(dev.device, fo_sampler, nullptr);
        if (fo_pool) vkDestroyDescriptorPool(dev.device, fo_pool, nullptr);
        if (fo_pipe_layout) vkDestroyPipelineLayout(dev.device, fo_pipe_layout, nullptr);
        if (fo_layout) vkDestroyDescriptorSetLayout(dev.device, fo_layout, nullptr);
        if (sp_pipe) vkDestroyPipeline(dev.device, sp_pipe, nullptr);
        if (sp_sampler) vkDestroySampler(dev.device, sp_sampler, nullptr);
        if (sp_pool) vkDestroyDescriptorPool(dev.device, sp_pool, nullptr);
        if (sp_pipe_layout) vkDestroyPipelineLayout(dev.device, sp_pipe_layout, nullptr);
        if (sp_layout) vkDestroyDescriptorSetLayout(dev.device, sp_layout, nullptr);
        if (tail_pool) vkDestroyCommandPool(dev.device, tail_pool, nullptr);
        if (queries) vkDestroyQueryPool(dev.device, queries, nullptr);
    }

    void link_weights() {
        const fs::path d = fs::path(root) / "dlssnr-amd";
        if (!fs::is_directory(d)) throw Failure(AMDNR_ERROR_FILES, "no dlssnr-amd/ in shaders_dir " + root + " (make it with tools/assemble_root.sh)");
        for (const char* name : kWeights) {
            const fs::path at = d / name, from = fs::path(weights_dir) / name;
            std::error_code ec;
            if (fs::exists(at, ec) || !fs::exists(from, ec)) continue;
            if (fs::is_symlink(at, ec)) fs::remove(at, ec);   // a dangling link from another weights folder
            fs::create_symlink(fs::absolute(from), at, ec);
            if (ec) throw Failure(AMDNR_ERROR_FILES, "cannot link " + from.string() + " into " + d.string() + ": " + ec.message());
        }
    }

    void build(uint32_t width, uint32_t height) {
        // drop what depends on the extent (the caller guarantees the GPU is done with it)
        runtime.reset();
        free_images();
        W = width; H = height;
        const bool least = fixed_extent(config.preset, W, H, &w, &h);
        if (!least) snap_extent(W, H, preset_scale(config.preset, config.internal_scale), &w, &h);
        if (const char* x = amdnr::own_env("WORK_SIZE"); x && *x) std::sscanf(x, "%ux%u", &w, &h);   // exactly this size, for measuring
        nw = w; nh = h;
        if (config.foveated && !least) {
            const char* e = amdnr::own_env("FOVEA");   // the squeezed picture's share of the width and height, for measuring
            const float share = e && *e ? float(std::atof(e)) : 0.85f;
            squeezed_extent(w, h, std::clamp(share, 0.7f, 1.0f), W, &nw, &nh);
            if (const char* x = amdnr::own_env("FOVEA_SIZE"); x && *x) std::sscanf(x, "%ux%u", &nw, &nh);   // exactly this size, for measuring
            if (!fovea_fits(w, h, nw, nh)) { nw = w; nh = h; }
        }

        static const int network[] = {2, 2, 2, 4, 1}, layers[] = {3, 2, 0, -1, -1};
        nr::RuntimeConfig rc;
        rc.root = root;
        rc.width = nw; rc.height = nh;
        rc.colour_format = kF16;
        rc.network = network[config.model_id];
        rc.layers = layers[config.model_id];
        runtime = std::make_unique<nr::Runtime>(host, rc);
        if (config.model_id <= AMDNR_MODEL_OPT_QUALITY && !runtime->small_fp8_optimized())
            throw Failure(AMDNR_ERROR_FILES, "the optimized network did not load (CC_SMALL_FP8_OPTIMIZED*.bin or its shaders missing)");
        if (config.model_id == AMDNR_MODEL_EXPERIMENTAL && !runtime->small_fp8_experimental())
            throw Failure(AMDNR_ERROR_FILES, "the experimental network did not load (CC_SMALL_FP8_EXPERIMENTAL.bin or experimental/shaders missing)");

        frame = make_image(W, H, config.frame_format ? frame_format(config.frame_format) : kF16, kUsage);
        if (reduced()) need_network_images();
    }
};

namespace {

void barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags src_stage,
             VkAccessFlags src, VkPipelineStageFlags dst_stage, VkAccessFlags dst) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src; b.dstAccessMask = dst; b.oldLayout = from; b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

constexpr VkPipelineStageFlags kAll = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
constexpr VkAccessFlags kRW = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
constexpr VkPipelineStageFlags kXfer = VK_PIPELINE_STAGE_TRANSFER_BIT;

void blit(VkCommandBuffer cmd, VkImage src, uint32_t sw, uint32_t sh, VkImage dst, uint32_t dw, uint32_t dh) {
    VkImageBlit r{};
    r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.srcOffsets[1] = {int32_t(sw), int32_t(sh), 1};
    r.dstOffsets[1] = {int32_t(dw), int32_t(dh), 1};
    vkCmdBlitImage(cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r,
                   VK_FILTER_LINEAR);
}

void copy(VkCommandBuffer cmd, VkImage src, VkImage dst, uint32_t w, uint32_t h) {
    VkImageCopy r{};
    r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.extent = {w, h, 1};
    vkCmdCopyImage(cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
}

template <class F>
AmdnrResult guarded(AmdnrContext ctx, F&& f) {
    try {
        f();
        return AMDNR_OK;
    } catch (const Failure& e) {
        (ctx ? ctx->error : g_create_error) = e.what();
        return e.code;
    } catch (const std::exception& e) {
        (ctx ? ctx->error : g_create_error) = e.what();
        return AMDNR_ERROR_INTERNAL;
    }
}

}  // namespace

// A wait between two of the network's dispatches gave up. Its counters are never reset, so every later frame would wait to
// the limit as well: amdnr_record_dispatch refuses from then on, until a new context.
static std::atomic<bool> g_wait_failed{false};
static constexpr const char* kWaitFailed = "waits ran out by";   // CMakeLists.txt checks that the engine still says it so

AMDNR_API const char* const* amdnr_device_extensions(VkPhysicalDevice physical, uint32_t* count) {
    static std::vector<const char*> list;
    list = {VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME};
    uint32_t n = 0;
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> have(n);
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &n, have.data());
    const auto has = [&](const char* name) {
        for (const auto& e : have) if (!std::strcmp(e.extensionName, name)) return true;
        return false;
    };
    for (const char* opt : {VK_KHR_WORKGROUP_MEMORY_EXPLICIT_LAYOUT_EXTENSION_NAME, VK_EXT_PIPELINE_ROBUSTNESS_EXTENSION_NAME,
                            VK_KHR_PIPELINE_BINARY_EXTENSION_NAME, VK_KHR_MAINTENANCE_5_EXTENSION_NAME})
        if (has(opt)) list.push_back(opt);
    if (count) *count = uint32_t(list.size());
    return list.data();
}

AMDNR_API AmdnrResult amdnr_create(const AmdnrDevice* device, const AmdnrConfig* config, uint32_t width, uint32_t height,
                                   AmdnrContext* out) {
    if (out) *out = nullptr;
    if (!device || !config || !out || !width || !height || !config->weights_dir || !config->shaders_dir) {
        g_create_error = "amdnr_create: null argument or zero extent";
        return AMDNR_ERROR_INVALID_ARGUMENT;
    }
    if (config->temporal_cadence > 1) {
        g_create_error = "temporal_cadence must be 1: every frame is processed (frame skipping crashes the GPU on Linux)";
        return AMDNR_ERROR_INVALID_ARGUMENT;
    }
    if (config->fp16_only_fastpath) {
        g_create_error = "fp16_only_fastpath (z1-extreme-turbo shaders) is refused: 6-20 points less fidelity for 2-5 % time";
        return AMDNR_ERROR_UNSUPPORTED;
    }
    if (unsigned(config->model_id) > AMDNR_MODEL_SMALL || unsigned(config->preset) > AMDNR_PRESET_FASTER ||
        (config->preset == AMDNR_PRESET_CUSTOM && !(config->internal_scale >= 0.40f && config->internal_scale <= 1.0f))) {
        g_create_error = "model_id, preset or internal_scale (0.40 .. 1.00) out of range";
        return AMDNR_ERROR_INVALID_ARGUMENT;
    }
    if (config->passes > 3 || config->pass2_performance > 1) {
        g_create_error = "passes (1 .. 3) or pass2_performance (0 or 1) out of range";
        return AMDNR_ERROR_INVALID_ARGUMENT;
    }
    auto ctx = std::make_unique<AmdnrContext_T>();
    const AmdnrResult r = guarded(nullptr, [&] {
        // Every 32nd frame the engine copies its waits' error words and logs the ones that gave up (NR_GAME_CHECK=0: not)
        g_wait_failed = false;
        nr::set_log_sink([](const char* line) {
            const bool check = std::strstr(line, "check") != nullptr;
            if (std::strstr(line, kWaitFailed)) g_wait_failed = true;
            std::fprintf(check ? stderr : stdout, "%s%s\n", check ? "[everlit] " : "", line);
            std::fflush(check ? stderr : stdout);
        });
        ctx->dev = *device;
        ctx->config = *config;
        ctx->weights_dir = config->weights_dir;
        ctx->root = config->shaders_dir;
        ctx->host.instance = device->instance;
        ctx->host.physical = device->physical_device;
        ctx->host.device = device->device;
        ctx->host.queue = device->queue;
        ctx->host.queue_family = device->queue_family;
        ctx->host.physical_dispatch = device->get_instance_proc_addr;
        g_next_instance = device->instance;
        g_next_gipa = device->get_instance_proc_addr;
        if (device->queue_lock && device->queue_unlock) {
            const AmdnrDevice d = *device;
            ctx->host.queue_lock = [d] { d.queue_lock(d.queue_user); };
            ctx->host.queue_unlock = [d] { d.queue_unlock(d.queue_user); };
        }
        vkGetPhysicalDeviceMemoryProperties(device->physical_device, &ctx->mem);
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(device->physical_device, &props);
        ctx->timestamp_ns = props.limits.timestampPeriod;
        ctx->link_weights();
        const std::string w2dir = ctx->root + "/dlssnr-amd/shaders/wilsjo2";
        if (!fs::exists(w2dir + "/wilsjo2_resolve.spv"))
            throw Failure(AMDNR_ERROR_FILES, "no composition shaders in " + w2dir + " (tools/assemble_root.sh)");
        ctx->stage = std::make_unique<w2::Stage>(ctx->host, w2dir);
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = kStamps * kRing;
        vk_check(vkCreateQueryPool(device->device, &qi, nullptr, &ctx->queries), "vkCreateQueryPool");
        ctx->build(width, height);
        if (ctx->foveated()) ctx->need_fovea();
        ctx->need_steady();
        ctx->need_hdr();   // here, not on the first HDR frame: compiling it is a visible hitch
        ctx->need_hud(false);
        ctx->need_sharpen(false);
    });
    if (r != AMDNR_OK) {
        ctx->release();
        return r;
    }
    if (config->passes > 1) {
        // At the first pass's own size, or with pass2_performance at about half its pixels (832x512 for a 1344x832 picture): the size below
        // which the further passes lose what they add while a fixed cost keeps the time (docs/GATES.md)
        AmdnrConfig k = *config; k.passes = 1; k.frame_format = kF16; k.preset = AMDNR_PRESET_CUSTOM; k.internal_scale = 1.0f;
        if (config->pass2_performance) { k.internal_scale = 0.67f; k.foveated = 1; }
        // Each further pass works on the picture of the one before it, a third at the second's own size
        AmdnrContext_T* at = ctx.get();
        for (uint32_t pass = 2; pass <= config->passes; ++pass, at = at->inner, k.internal_scale = 1.0f)
            if (const AmdnrResult r = amdnr_create(device, &k, at->w, at->h, &at->inner); r != AMDNR_OK) {
                if (ctx->inner) amdnr_destroy(ctx->inner);
                ctx->inner = nullptr; ctx->release(); return r;
            }
    }
    *out = ctx.release();
    return AMDNR_OK;
}

AMDNR_API AmdnrResult amdnr_resize(AmdnrContext ctx, uint32_t width, uint32_t height) {
    if (!ctx || !width || !height) return AMDNR_ERROR_INVALID_ARGUMENT;
    if (width == ctx->W && height == ctx->H) return AMDNR_OK;
    return guarded(ctx, [&] { ctx->build(width, height); if (ctx->foveated()) ctx->need_fovea();
        if (ctx->inner && amdnr_resize(ctx->inner, ctx->w, ctx->h) != AMDNR_OK) throw Failure(AMDNR_ERROR_INTERNAL, "second pass: " + ctx->inner->error); });
}

AMDNR_API AmdnrResult amdnr_set_controls(AmdnrContext ctx, const AmdnrControls* k) {
    if (!ctx || !k) return AMDNR_ERROR_INVALID_ARGUMENT;
    if (!(k->strength >= 0.0f && k->strength <= 1.0f) || !(k->paper_white_nits >= 80.0f && k->paper_white_nits <= 500.0f)) {
        ctx->error = "strength (0 .. 1) or paper_white_nits (80 .. 500) out of range";
        return AMDNR_ERROR_INVALID_ARGUMENT;
    }
    if (k->spread > 3) { ctx->error = "spread is 0, 1, 2 or 3"; return AMDNR_ERROR_INVALID_ARGUMENT; }
    ctx->controls = *k;
    for (AmdnrContext_T* p = ctx->inner; p; p = p->inner) p->controls.pass2_keep_colour = k->pass2_keep_colour;
    return AMDNR_OK;
}

AMDNR_API AmdnrResult amdnr_set_look(AmdnrContext ctx, const AmdnrLook* k) {
    if (!ctx || !k) return AMDNR_ERROR_INVALID_ARGUMENT;
    const auto in = [](float v, float top) { return v >= 0.0f && v <= top; };
    if (unsigned(k->style) > AMDNR_STYLE_CINEMATIC || !in(k->light, 2.0f) || !in(k->detail, 2.0f) || !(k->skin < 0.0f || in(k->skin, 2.0f)) || !in(k->colour, 1.0f)) {
        ctx->error = "style, light, detail, skin or colour out of range";
        return AMDNR_ERROR_INVALID_ARGUMENT;
    }
    ctx->look = *k;
    for (AmdnrContext_T* p = ctx->inner; p; p = p->inner) { p->look = *k; p->look.colour = 1.0f; }   // the colours are put back once, at the end
    return AMDNR_OK;
}

AMDNR_API AmdnrResult amdnr_set_hud(AmdnrContext ctx, int keep) {
    if (!ctx) return AMDNR_ERROR_INVALID_ARGUMENT;
    if (!keep || !ctx->hud) ctx->hu_fresh = true;   // what it knew is of another time
    ctx->hud = keep != 0;
    return AMDNR_OK;
}

AMDNR_API AmdnrResult amdnr_set_sharpen(AmdnrContext ctx, float amount, int detail) {
    if (!ctx || !(amount >= 0.0f && amount <= 1.0f)) return AMDNR_ERROR_INVALID_ARGUMENT;
    ctx->sharpen = amount; ctx->sharpen_kind = detail ? 1 : 0;
    return AMDNR_OK;
}

AMDNR_API AmdnrResult amdnr_get_motion(AmdnrContext ctx, AmdnrMotion* out) {
    if (!ctx || !out) return AMDNR_ERROR_INVALID_ARGUMENT;
    if (!ctx->moved || !ctx->sp_buffers[1]) return AMDNR_ERROR_UNSUPPORTED;
    const uint32_t x = (ctx->w + 7) / 8, y = (ctx->h + 7) / 8;
    *out = {ctx->sp_buffers[1], ctx->moved_which * x * y, x, y, ctx->moved_step / float(ctx->w), ctx->moved_step / float(ctx->h)};
    return AMDNR_OK;
}

// ---- the network spread over two frames ---------------------------------------------------------------------------------
// A run's second half was recorded with the first and must run before anything else does on the network: its tile counters
// and sync words count whole runs, so a half left out would make every later wait run to its limit - the GPU hang that
// leaving frames out is known for. So the half is run even on a frame that has no use for it any more.
static void network_out(AmdnrContext_T& c, VkCommandBuffer cmd, uint32_t set);
static bool finish_run(AmdnrContext_T& c, VkCommandBuffer cmd, bool all = true) {   // !all: only its next part. True: the run is done
    if (!c.pending) return false;
    do {
        vkCmdExecuteCommands(cmd, 1, &c.tails[(c.tail + AmdnrContext_T::kTails + 1 - c.pending) % AmdnrContext_T::kTails]);
        if (--c.pending && all) AmdnrContext_T::settle(cmd);
    } while (all && c.pending);
    c.second_done = false;
    if (c.pending) return false;
    if (c.halfway) { c.halfway = false; c.inner->half = 2; network_out(c, cmd, 2); c.second_done = true; }
    return true;
}

// `proxy` (TRANSFER_SRC, and left so) -> the image the network runs on: a copy, foveated the squeezed picture's
static void network_in(AmdnrContext_T& c, VkCommandBuffer cmd, nr::ColourFrame& net) {
    const VkPipelineStageFlags cs = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    const bool f = c.foveated();
    const Image &from = f ? c.squeezed : c.proxy, &to = f ? c.squeezed_work : c.work;
    if (f) {
        barrier(cmd, c.proxy.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, VK_ACCESS_TRANSFER_READ_BIT, cs, VK_ACCESS_SHADER_READ_BIT);
        barrier(cmd, c.squeezed.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, kAll, kRW, cs, VK_ACCESS_SHADER_WRITE_BIT);
        c.fovea_pass(cmd, 0);
        barrier(cmd, c.squeezed.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, cs, VK_ACCESS_SHADER_WRITE_BIT, kXfer, VK_ACCESS_TRANSFER_READ_BIT);
        barrier(cmd, c.proxy.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, cs, VK_ACCESS_SHADER_READ_BIT, kXfer, VK_ACCESS_TRANSFER_READ_BIT);
    }
    barrier(cmd, to.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kAll, kRW, kXfer, VK_ACCESS_TRANSFER_WRITE_BIT);
    copy(cmd, from.image, to.image, c.nw, c.nh);
    if (f) barrier(cmd, c.squeezed.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, VK_ACCESS_TRANSFER_READ_BIT, cs, VK_ACCESS_SHADER_READ_BIT);
    net.image = to.image; net.width = c.nw; net.height = c.nh;
}
// The finished run's answer -> `work` at w x h, ready for compute. set: the picture it was made from, 1 `proxy`, 2 `source`
static void network_out(AmdnrContext_T& c, VkCommandBuffer cmd, uint32_t set) {
    const VkPipelineStageFlags cs = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    const VkAccessFlags srw = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    const int half = c.inner ? c.inner->half : 0;   // 2: this much was done in the frame before
    if (half != 2 && c.foveated()) {
        barrier(cmd, c.squeezed_work.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, kAll, kRW, cs, VK_ACCESS_SHADER_READ_BIT);
        barrier(cmd, c.work.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, kAll, kRW, cs, VK_ACCESS_SHADER_WRITE_BIT);
        c.fovea_pass(cmd, set);
    }
    if (half != 2) barrier(cmd, c.work.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, kAll, kRW, cs, srw);
    if (c.inner) {
        const float kept = std::clamp(c.controls.pass2_keep_colour, 0.0f, 1.0f), amount = std::clamp(c.controls.pass2_strength, 0.0f, 1.0f);
        const bool mix = kept > 0.0f || amount < 1.0f;
        if (half != 2) {   // the strength may change halfway: always kept
            c.need_keep();
            barrier(cmd, c.first.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kAll, kRW, kXfer, VK_ACCESS_TRANSFER_WRITE_BIT);
            barrier(cmd, c.work.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kAll, kRW, kXfer, VK_ACCESS_TRANSFER_READ_BIT);
            copy(cmd, c.work.image, c.first.image, c.w, c.h);
            barrier(cmd, c.work.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, VK_ACCESS_TRANSFER_READ_BIT, kAll, kRW);
            barrier(cmd, c.first.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, VK_ACCESS_TRANSFER_WRITE_BIT, cs, VK_ACCESS_SHADER_READ_BIT);
        }
        AmdnrFrame f{}; f.image = c.work.image; f.format = kF16; f.width = c.w; f.height = c.h;
        f.layout_before = f.layout_after = VK_IMAGE_LAYOUT_GENERAL;
        const AmdnrResult second = amdnr_record_dispatch(c.inner, cmd, &f);
        c.inner->half = 0;
        if (second != AMDNR_OK) throw Failure(AMDNR_ERROR_INTERNAL, "second pass: " + c.inner->error);
        if (half == 1) return;
        if (mix) {
            const float k[2] = {kept, amount};
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, c.ke_pipe);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, c.ke_pipe_layout, 0, 1, &c.ke_set, 0, nullptr);
            vkCmdPushConstants(cmd, c.ke_pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 8, k);
            vkCmdDispatch(cmd, (c.w + 7) / 8, (c.h + 7) / 8, 1);
            AmdnrContext_T::settle(cmd);
        }
    }
}

// `proxy` (this frame, TRANSFER_SRC) -> a half or a whole run; a finished one becomes the newest answer. Returns the phase.
static uint8_t spread_run(AmdnrContext_T& c, VkCommandBuffer cmd, nr::ColourFrame net, const nr::Controls& controls,
                          const w2::Constants& constants, bool steady, uint32_t spread, bool sdr) {
    using Reuse = AmdnrContext_T::Reuse;
    const VkPipelineStageFlags cs = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    const VkAccessFlags srw = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    const auto now = std::chrono::steady_clock::now();
    const bool stale = now - c.sp_last > AmdnrContext_T::stale_after();
    c.sp_last = now; ++c.tick;
    if (c.sp_fresh) {
        for (auto& k : c.kept) for (Image& e : k) barrier(cmd, e.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, kAll, kRW, cs, srw);
        for (Image& e : c.edit) barrier(cmd, e.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, kAll, kRW, cs, srw);
        for (Image& e : c.shown) barrier(cmd, e.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, kAll, kRW, cs, srw);
        c.sp_fresh = false;
    }
    const bool whole = stale || !c.answers || spread < 2, busy = c.pending > 0, finished = finish_run(c, cmd, whole || spread == 2);
    const bool between = busy && !finished;   // a run over three frames, its middle one
    if (stale) c.answers = 0;
    // this frame's luminance goes where no answer in use has its own
    uint32_t slot = 0;
    const auto taken = [&](uint32_t s) {
        if (busy && c.coming.slot == s) return true;
        for (uint32_t i = 0; i < c.answers; ++i) if (c.answer[c.newest ^ i].slot == s) return true;
        return false;
    };
    while (taken(slot)) ++slot;
    c.last_tone = c.now_tone; c.now_tone = 0;   // the last frame's stays too: what it showed is compared with this one
    const auto held = [&](uint32_t s) {
        if (s == c.last_tone || (busy && c.coming.tone == s)) return true;
        for (uint32_t i = 0; i < c.answers; ++i) if (c.answer[c.newest ^ i].tone == s) return true;
        return false;
    };
    while (held(c.now_tone)) ++c.now_tone;
    const auto start = [&] {   // `proxy` -> `source` and the network's own
        barrier(cmd, c.source.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kAll, kRW, kXfer, VK_ACCESS_TRANSFER_WRITE_BIT);
        copy(cmd, c.proxy.image, c.source.image, c.w, c.h);
        network_in(c, cmd, net);
        barrier(cmd, c.source.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, VK_ACCESS_TRANSFER_WRITE_BIT, cs, VK_ACCESS_SHADER_READ_BIT);
        c.coming = {slot, c.tick, 0, false, c.now_tone};
    };
    uint8_t phase = finished ? 2 : between ? 3 : 1;
    if (whole) {
        start(); c.run(cmd, net, controls); phase = 0;
    } else if (!busy) {
        const bool thirds = spread == 3 && !c.inner && c.cuts.size() > 2;
        c.set_thirds(thirds);
        if (thirds) c.balance3(); else c.balance();
        start();
        const uint32_t next = (c.tail + 1) % AmdnrContext_T::kTails;
        const VkCommandBuffer tail = c.tails[next];
        VkCommandBufferInheritanceInfo in{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT; bi.pInheritanceInfo = &in;
        vk_check(vkBeginCommandBuffer(tail, &bi), "vkBeginCommandBuffer");
        const uint32_t last = (next + 1) % AmdnrContext_T::kTails;
        if (thirds) vk_check(vkBeginCommandBuffer(c.tails[last], &bi), "vkBeginCommandBuffer");
        nr::NetworkSplit split; split.second = tail; split.before_step = c.cuts[c.cut];
        nr::NetworkSplit third; if (thirds) { third.second = c.tails[last]; third.before_step = c.cuts[c.cut2]; split.next = &third; }
        if (c.cut < c.own_cuts) c.run(cmd, net, controls, &split);
        else {   // the first pass whole and the second up to the cut
            c.run(cmd, net, controls);
            c.inner->half = 1; c.inner->half_tail = tail; c.inner->half_step = c.cuts[c.cut];
            network_out(c, cmd, 2);
            c.halfway = true;
        }
        vk_check(vkEndCommandBuffer(tail), "vkEndCommandBuffer");
        if (thirds) vk_check(vkEndCommandBuffer(c.tails[last]), "vkEndCommandBuffer");
        c.tail = thirds ? last : next; c.pending = thirds ? 2 : 1;
    }
    barrier(cmd, c.proxy.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, VK_ACCESS_TRANSFER_READ_BIT, cs, VK_ACCESS_SHADER_READ_BIT);
    Reuse light{0, int32_t(c.w), int32_t(c.h), slot, 0, 0, 0, 0.0f, 0.0f, sdr ? 1u : 0u, 0}; light.tone_now = c.now_tone;
    c.reuse_pass(cmd, light);
    c.now_slot = slot;
    if (finished || whole) {   // an answer: its edit, at its own frame's place
        if (!finished || !c.second_done || whole) network_out(c, cmd, 2);
        c.second_done = false;
        if (steady) { c.steady_passes(cmd, 1); AmdnrContext_T::settle(cmd); }
        const uint32_t i = c.answers ? c.newest ^ 1u : 0u;
        c.hdr_pass(cmd, 1, constants, 1 + i);
        AmdnrContext_T::settle(cmd);
        c.answer[i] = c.coming; c.newest = i; c.answers = std::min(2u, c.answers + 1);
    }
    return phase;
}

static float fade_share() { static const char* e = amdnr::own_env("FADE"); return e ? float(std::atof(e)) : 0.5f; }
// The newest answer's edit where the picture is now -> `edit`; on its first frame half of the one before's is still in it
static void spread_edit(AmdnrContext_T& c, VkCommandBuffer cmd, bool sdr) {
    using Reuse = AmdnrContext_T::Reuse;
    Reuse k{3, int32_t(c.w), int32_t(c.h), c.now_slot, 0, c.newest, 0, 0.0f, 0.0f, sdr ? 1u : 0u, 0};
    const uint32_t old = c.newest ^ 1u;
    const bool still = c.answer[c.newest].at == c.tick, fade = !still && c.answers > 1 && !c.answer[c.newest].field;
    k.still = still ? 1u : 0u; k.older = fade ? fade_share() : 0.0f; k.tone_now = c.now_tone; k.tone_last = c.last_tone; k.flip = c.flip; k.past = c.tick > 1 && c.held_at + 1 == c.tick ? 1u : 0u;
    static const float keep = [] { const char* e = amdnr::own_env("KEEP"); return e && *e ? std::clamp(float(std::atof(e)), 0.0f, 0.97f) : 0.0f; }();
    // more passes make the detail waver more: held longer
    const float hold = keep > 0.0f ? keep : c.inner ? 0.93f : c.thirds && c.controls.spread == 3 ? 0.87f : 0.85f;
    if (!still) { k.keep = hold; k.back = c.newest; k.step = 1.0f / float(c.tick - c.answer[c.newest].at); }   // the last frame is that part of the way back
    else if (c.answers > 1 && c.answer[old].at + 1 == c.tick) { k.keep = hold; k.back = old; k.step = 1.0f; }   // a run every frame: the answer before is the last frame's
    if (fade || (still && k.keep > 0.0f)) c.find_motion(cmd, k, old);
    if (!still) c.find_motion(cmd, k, c.newest);
    c.moved = k.keep > 0.0f; c.moved_which = k.back; c.moved_step = k.step;
    if (k.keep > 0.0f) {
        Reuse m = k; m.pass = 5;
        for (const uint32_t i : {c.newest, old}) if (!c.answer[i].mean && (i == c.newest || k.older > 0.0f)) { m.which = i; c.reuse_pass(cmd, m); c.answer[i].mean = true; }
        m.which = k.which; m.pass = 4; c.reuse_pass(cmd, m); c.held_at = c.tick;
    }
    c.reuse_pass(cmd, k);   // the next frame reads it where it is: `flip` changes
}

// The GPU time of frames that finished: which of a run's two frames takes longer
static void collect(AmdnrContext_T& c) {
    if (c.recorded < 5) return;
    const uint32_t slot = uint32_t((c.recorded - 5) % kRing);
    if (!c.phase_of[slot]) return;
    uint64_t v[2 * kStamps] = {};
    vkGetQueryPoolResults(c.dev.device, c.queries, kStamps * slot, kStamps, sizeof v, v, 2 * sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (!v[1] || !v[2 * kStamps - 1] || v[2 * kStamps - 2] <= v[0]) return;
    float& avg = c.phase_ms[c.phase_of[slot] - 1];
    const float ms = float(double(v[2 * kStamps - 2] - v[0]) * c.timestamp_ns * 1e-6);
    avg = avg > 0.0f ? avg + 0.15f * (ms - avg) : ms;
}

AMDNR_API AmdnrResult amdnr_record_dispatch(AmdnrContext ctx, VkCommandBuffer cmd, const AmdnrFrame* f) {
    if (!ctx || !cmd || !f || !f->image) return AMDNR_ERROR_INVALID_ARGUMENT;
    if (g_wait_failed) {
        ctx->error = "the GPU fell behind inside the network; stopped so that it cannot hang";
        return AMDNR_ERROR_INTERNAL;
    }
    if (f->width != ctx->W || f->height != ctx->H) {
        ctx->error = "frame extent differs from the context's (amdnr_resize first)";
        return AMDNR_ERROR_INVALID_ARGUMENT;
    }
    if (!supported_format(f->format)) {
        ctx->error = "unsupported frame format " + std::to_string(int(f->format));
        return AMDNR_ERROR_UNSUPPORTED;
    }
    // Never built anew in here: the caller may hold its queue's lock, and a build on another thread that waits for that lock has the
    // engine's own (Red Dead Redemption froze so, 2026-12-23)
    if (ctx->frame.format != kF16 && ctx->frame.format != frame_format(f->format)) {
        ctx->error = "the context was made for frames of another format (AmdnrConfig.frame_format)";
        return AMDNR_ERROR_INVALID_ARGUMENT;
    }
    const bool hdr = f->colour_space != AMDNR_COLOUR_SDR, pq = f->colour_space == AMDNR_COLOUR_HDR10;
    const bool is_float = f->format == VK_FORMAT_R16G16B16A16_SFLOAT || f->format == VK_FORMAT_R32G32B32A32_SFLOAT;
    if (unsigned(f->colour_space) > AMDNR_COLOUR_SCRGB || (hdr && is_srgb8(f->format)) || (hdr && !pq && !is_float)) {
        ctx->error = "colour_space does not go with the frame's format";
        return AMDNR_ERROR_INVALID_ARGUMENT;
    }
    return guarded(ctx, [&] {
        AmdnrContext_T& c = *ctx;
        c.moved = false;
        const bool steady = c.controls.steady > 0.0f;
        const uint32_t spread = c.controls.spread;
        const bool sharp_edit = c.sharpen > 0.0f && c.sharpen_kind == 1, sharp_picture = c.sharpen > 0.0f && c.sharpen_kind == 0;
        const bool track = spread > 1 || steady || sharp_edit;   // the edit follows the picture's motion (amdnr_reuse.comp)
        const bool compose = c.reduced() || hdr || c.controls.strength < 1.0f || c.look.colour < 1.0f || track || c.foveated() || c.inner || c.hud || sharp_picture;
        Image& frame = compose || c.frame.format == kF16 ? c.frame : c.whole;
        if (!frame.image) frame = c.make_image(c.W, c.H, kF16, AmdnrContext_T::kUsage);
        if (track) c.need_spread();
        collect(c);
        if (steady) c.need_steady();
        if (compose) c.need_network_images();
        if (hdr || c.hud || sharp_picture || sharp_edit) c.need_hdr();
        if (c.hud) c.need_hud(true);
        if (sharp_picture || sharp_edit) c.need_sharpen(true);
        const bool srgb = is_srgb8(f->format);
        if (srgb && (!c.twin.image || c.twin.format != unorm_twin(f->format)))
            { c.free_image(c.twin); c.twin = c.make_image(c.W, c.H, unorm_twin(f->format),
                                                          VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT); }
        const uint32_t slot = uint32_t(c.recorded % kRing);
        const int half = c.half;
        if (half != 2) vkCmdResetQueryPool(cmd, c.queries, kStamps * slot, kStamps);
        const auto stamp = [&](uint32_t k) {
            if (half != 2 || k > 2) vkCmdWriteTimestamp(cmd, k ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, c.queries, kStamps * slot + k);
        };
        stamp(0);
        c.phase_of[slot] = 0;

        if (half != 2) {
        // 1. the game's frame -> `frame`
        barrier(cmd, f->image, f->layout_before, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kAll, kRW, kXfer, VK_ACCESS_TRANSFER_READ_BIT);
        barrier(cmd, frame.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kAll, kRW, kXfer, VK_ACCESS_TRANSFER_WRITE_BIT);
        if (srgb) {
            barrier(cmd, c.twin.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kAll, kRW, kXfer, VK_ACCESS_TRANSFER_WRITE_BIT);
            copy(cmd, f->image, c.twin.image, c.W, c.H);
            barrier(cmd, c.twin.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kXfer,
                    VK_ACCESS_TRANSFER_WRITE_BIT, kXfer, VK_ACCESS_TRANSFER_READ_BIT);
            blit(cmd, c.twin.image, c.W, c.H, frame.image, c.W, c.H);
        } else {
            blit(cmd, f->image, c.W, c.H, frame.image, c.W, c.H);
        }
        }

        stamp(1);
        const Image* shown = &frame;   // what goes back to the game
        nr::ColourFrame net;
        net.format = kF16;
        net.before = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        net.after = VK_IMAGE_LAYOUT_GENERAL;
        net.before_stage = kXfer;
        net.before_access = VK_ACCESS_TRANSFER_WRITE_BIT;
        net.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                    VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        nr::Controls controls;
        controls.style = int(c.look.style); controls.local_tone = c.look.light; controls.local_structure = c.look.detail;
        controls.skin_structure = c.look.skin < 0.0f ? -1.0f : c.look.skin;
        if (!compose) {
            // 2. 100 %: the network on `frame`
            stamp(2);
            finish_run(c, cmd);
            net.image = frame.image; net.width = c.W; net.height = c.H;
            c.run(cmd, net, controls);
            stamp(3);
            stamp(4);
        } else {
            // 2. `frame` (HDR: `enc`) -> `proxy` (one bilinear tap) -> `work`; the network on `work`
            const VkPipelineStageFlags cs = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
            const VkAccessFlags srw = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            const Image& source = hdr ? c.enc : frame;
            w2::Settings s;
            s.transfer = 3;   // ini Transfer 3: edge-aware (docs/GATES.md item 1)
            s.transfer_strength = c.controls.strength; s.colour_strength = c.look.colour;
            if (hdr) s.white_point_scale = c.controls.paper_white_nits / 80.0f;
            // Upstream's ColourLimit costs 1.1-1.6 points on Witcher and brightens saturated blue (docs/GATES.md, HDR)
            static const bool limit = amdnr::own_env("COLOUR_LIMIT") && *amdnr::own_env("COLOUR_LIMIT") == '1';
            s.colour_limit = limit;
            w2::Constants constants = w2::resolve_constants(s, w2::Constants{}, !hdr, c.W, c.H, float(c.w) / float(c.W));
            if (hdr || track) constants.padding[3] = pq ? 1u : hdr ? 0u : 2u;   // amdnr_hdr.comp
            if (hdr && c.look.style == AMDNR_STYLE_NATURAL && c.runtime->style_grade_active()) for (const AmdnrContext_T* p = &c; p; p = p->inner) ++constants.padding[2];   // the passes that were graded
            static const bool lights = amdnr::own_env("KEEP_LIGHTS") && *amdnr::own_env("KEEP_LIGHTS") == '1';   // a trial (docs/GATES.md, highlights)
            if (lights && (hdr || track)) constants.colour_limit |= 2u;   // upstream's own stage knows no second bit
            if (track) constants.model_work_scale = std::min(constants.model_work_scale, 0.999f);   // PASS 2 takes its edits, at 100 % too
            if (c.hud && half != 2) {
                barrier(cmd, frame.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, VK_ACCESS_TRANSFER_WRITE_BIT, cs, srw);
                c.hud_pass(cmd, 0, hdr && !pq);
                barrier(cmd, frame.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, cs, srw, kXfer, VK_ACCESS_TRANSFER_WRITE_BIT);
            }
            if (half != 2) {
            if (hdr) {
                barrier(cmd, frame.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer,
                        VK_ACCESS_TRANSFER_WRITE_BIT, cs, srw);
                barrier(cmd, c.enc.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, kAll, kRW, cs, VK_ACCESS_SHADER_WRITE_BIT);
                if (!track) for (VkImage im : {c.edit[0].image, c.edit[1].image})
                    barrier(cmd, im, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, kAll, kRW, cs, VK_ACCESS_SHADER_WRITE_BIT);
                c.hdr_pass(cmd, 0, constants);
                barrier(cmd, c.enc.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, cs,
                        VK_ACCESS_SHADER_WRITE_BIT, kXfer, VK_ACCESS_TRANSFER_READ_BIT);
            } else {
                barrier(cmd, frame.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kXfer,
                        VK_ACCESS_TRANSFER_WRITE_BIT, kXfer, VK_ACCESS_TRANSFER_READ_BIT);
            }
            barrier(cmd, c.proxy.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kAll, kRW, kXfer, VK_ACCESS_TRANSFER_WRITE_BIT);
            static const bool one_tap = amdnr::own_env("ONE_TAP") != nullptr;   // for measuring
            if (track && c.reduced() && !one_tap) {
                barrier(cmd, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, VK_ACCESS_TRANSFER_READ_BIT, cs, VK_ACCESS_SHADER_READ_BIT);
                barrier(cmd, c.proxy.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, VK_ACCESS_TRANSFER_WRITE_BIT, cs, VK_ACCESS_SHADER_WRITE_BIT);
                c.fovea_pass(cmd, hdr ? 4 : 3);
                barrier(cmd, source.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, cs, VK_ACCESS_SHADER_READ_BIT, kXfer, VK_ACCESS_TRANSFER_READ_BIT);
                barrier(cmd, c.proxy.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, cs, VK_ACCESS_SHADER_WRITE_BIT, kXfer, VK_ACCESS_TRANSFER_READ_BIT);
            } else {
                blit(cmd, source.image, c.W, c.H, c.proxy.image, c.w, c.h);
                barrier(cmd, c.proxy.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kXfer,
                        VK_ACCESS_TRANSFER_WRITE_BIT, kXfer, VK_ACCESS_TRANSFER_READ_BIT);
            }
            }
            if (track) {
                stamp(2);
                c.flip ^= 1;
                c.phase_of[slot] = spread_run(c, cmd, net, controls, constants, steady, spread, !hdr);
                stamp(3);
                spread_edit(c, cmd, !hdr);
                if (hdr) barrier(cmd, frame.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, cs, srw, cs, srw);
                else barrier(cmd, frame.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer, VK_ACCESS_TRANSFER_READ_BIT, cs, srw);
                if (sharp_edit) c.sharpen_pass(cmd, 1, c.flip ? 2 : 1, false);
                c.hdr_pass(cmd, 2, constants, sharp_edit ? 4 : c.flip ? 3 : 0);
            } else {
            c.answers = 0; c.sp_fresh = true;   // `edit` is this path's own: what the last tracked frame showed is gone
            if (half != 2) {
                finish_run(c, cmd);
                network_in(c, cmd, net);
                stamp(2);
                if (half == 1) {
                    nr::NetworkSplit split; split.second = c.half_tail; split.before_step = c.half_step;
                    c.run(cmd, net, controls, &split);
                    // the caller's image waits for the other half as it was given
                    barrier(cmd, f->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, f->layout_after, kXfer, VK_ACCESS_TRANSFER_READ_BIT, kAll, kRW);
                    return;
                }
                c.run(cmd, net, controls);
            } else barrier(cmd, f->image, f->layout_before, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kAll, kRW, kXfer, VK_ACCESS_TRANSFER_READ_BIT);
            stamp(3);

            // 3. the edge-aware resolve of (proxy, answer) onto `frame` (HDR: amdnr_hdr.comp), in place
            barrier(cmd, c.proxy.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer,
                    VK_ACCESS_TRANSFER_READ_BIT, cs, VK_ACCESS_SHADER_READ_BIT);
            network_out(c, cmd, 1);
            if (steady) {
                c.steady_passes(cmd);
                barrier(cmd, c.work.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, cs, VK_ACCESS_SHADER_WRITE_BIT, cs, VK_ACCESS_SHADER_READ_BIT);
            }
            if (hdr) {
                barrier(cmd, frame.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, cs, srw, cs, srw);
                if (c.w < c.W) {
                    c.hdr_pass(cmd, 1, constants);
                    for (const Image& e : c.edit)
                        barrier(cmd, e.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, cs, VK_ACCESS_SHADER_WRITE_BIT, cs, VK_ACCESS_SHADER_READ_BIT);
                }
                c.hdr_pass(cmd, 2, constants);
            } else {
                barrier(cmd, frame.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, kXfer,
                        VK_ACCESS_TRANSFER_READ_BIT, cs, srw);
                const auto as = [](const Image& im) {
                    w2::Image r; r.image = im.image; r.format = im.format; r.width = im.w; r.height = im.h;
                    r.layout = VK_IMAGE_LAYOUT_GENERAL; return r;
                };
                w2::Dispatch d;
                d.t0 = as(c.proxy); d.t1 = as(c.work); d.t2 = as(frame); d.u0 = as(frame);
                d.constants = constants;
                c.stage->record(cmd, d);
                c.stage->end_recording();
            }
            }
            if (sharp_picture) { c.sharpen_pass(cmd, 0, 0, hdr && !pq, hdr); shown = &c.sharp; }
            if (c.hud) c.hud_pass(cmd, 1, hdr && !pq, sharp_picture);
            stamp(4);
        }

        // 4. `frame` -> the game's frame
        barrier(cmd, shown->image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kAll, kRW, kXfer, VK_ACCESS_TRANSFER_READ_BIT);
        barrier(cmd, f->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kXfer,
                VK_ACCESS_TRANSFER_READ_BIT, kXfer, VK_ACCESS_TRANSFER_WRITE_BIT);
        if (srgb) {
            barrier(cmd, c.twin.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kXfer,
                    VK_ACCESS_TRANSFER_READ_BIT, kXfer, VK_ACCESS_TRANSFER_WRITE_BIT);
            blit(cmd, shown->image, c.W, c.H, c.twin.image, c.W, c.H);
            barrier(cmd, c.twin.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, kXfer,
                    VK_ACCESS_TRANSFER_WRITE_BIT, kXfer, VK_ACCESS_TRANSFER_READ_BIT);
            copy(cmd, c.twin.image, f->image, c.W, c.H);
        } else {
            blit(cmd, shown->image, c.W, c.H, f->image, c.W, c.H);
        }
        barrier(cmd, f->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, f->layout_after, kXfer, VK_ACCESS_TRANSFER_WRITE_BIT, kAll, kRW);
        stamp(5);
        ++c.recorded;
    });
}

AMDNR_API float amdnr_get_last_gpu_time_ms(AmdnrContext ctx) {
    if (!ctx) return 0.0f;
    // newest first: the first finished slot among the recorded ones
    const uint64_t n = std::min<uint64_t>(ctx->recorded, kRing);
    for (uint64_t k = 1; k <= n; ++k) {
        const uint32_t slot = uint32_t((ctx->recorded - k) % kRing);
        uint64_t v[2 * kStamps] = {};   // value, availability per stamp
        const VkResult r = vkGetQueryPoolResults(ctx->dev.device, ctx->queries, kStamps * slot, kStamps, sizeof v, v,
                                                 2 * sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        bool all = r == VK_SUCCESS || r == VK_NOT_READY;
        for (uint32_t i = 0; i < kStamps; ++i) all = all && v[2 * i + 1];
        if (all && v[2 * (kStamps - 1)] > v[0]) {
            const auto ms = [&](uint32_t a, uint32_t b) { return float(double(v[2 * b] - v[2 * a]) * ctx->timestamp_ns * 1e-6); };
            ctx->last_ms = ms(0, kStamps - 1);
            for (uint32_t i = 0; i < 5; ++i) ctx->split[i] = ms(i, i + 1);
            ctx->last_frame_ms = ctx->last_ms;
            if (ctx->phase_of[slot] && ctx->phase_ms[0] > 0.0f && ctx->phase_ms[1] > 0.0f) ctx->last_ms = 0.5f * (ctx->phase_ms[0] + ctx->phase_ms[1]);   // of a run's two frames
            static const bool profile = amdnr::own_env("PROFILE") && *amdnr::own_env("PROFILE") == '1';
            if (profile)
                std::fprintf(stderr, "[everlit] phase %u cut %zu/%zu %.2f ms: in %.2f shrink %.2f network %.2f (runtime timer %.2f) resolve %.2f out %.2f\n", ctx->phase_of[slot], ctx->cut, ctx->cuts.size(), ctx->last_frame_ms,
                             ms(0, 1), ms(1, 2), ms(2, 3), ctx->runtime->last_gpu_ms(), ms(3, 4), ms(4, 5));
            return ctx->last_ms;
        }
    }
    return ctx->last_ms;
}

AMDNR_API void amdnr_get_last_gpu_split_ms(AmdnrContext ctx, float out[5]) {
    for (int i = 0; i < 5; ++i) out[i] = ctx ? ctx->split[i] : 0.0f;
}

AMDNR_API uint32_t amdnr_get_preset_extent(AmdnrPreset preset, uint32_t foveated, uint32_t W, uint32_t H, uint32_t* width, uint32_t* height) {
    uint32_t w = W, h = H, nw = 0, nh = 0;
    try {
        const bool least = fixed_extent(preset, W, H, &w, &h);
        if (!least) snap_extent(W, H, preset_scale(preset, 1.0f), &w, &h);
        nw = w; nh = h;
        if (foveated && !least) squeezed_extent(w, h, 0.85f, W, &nw, &nh);
        if (width) *width = nw; if (height) *height = nh;
        return !least;
    } catch (...) { if (width) *width = 0; if (height) *height = 0; return 0; }
}

AMDNR_API void amdnr_get_work_extent(AmdnrContext ctx, uint32_t* width, uint32_t* height) {
    if (width) *width = ctx ? ctx->nw : 0;
    if (height) *height = ctx ? ctx->nh : 0;
}

AMDNR_API void amdnr_get_pass2_extent(AmdnrContext ctx, uint32_t* width, uint32_t* height) {
    amdnr_get_work_extent(ctx ? ctx->inner : nullptr, width, height);
}

AMDNR_API const char* amdnr_last_error(AmdnrContext ctx) { return ctx ? ctx->error.c_str() : g_create_error.c_str(); }

AMDNR_API void amdnr_destroy(AmdnrContext ctx) {
    if (!ctx) return;
    if (ctx->inner) amdnr_destroy(ctx->inner);
    ctx->release();
    delete ctx;
}
