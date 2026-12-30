/* amdnr_vk.h - Everlit: DLSS Neural Rendering on RADV, as a C library.
 *
 * libamdnr_vk.so runs NVIDIA's 310.9.16 neural-rendering network (its weights extracted offline, never shipped)
 * on an AMD RDNA 3 / 3.5 GPU through the DLSSNR-RDNA3 engine, on the caller's own VkDevice. It records into the
 * caller's command buffer; it never submits or waits after amdnr_create.
 *
 * Every frame is processed; AmdnrConfig.temporal_cadence must be 1 (0 means 1). AmdnrControls.spread = 2 to 4 spreads each
 * run of the network over that many frames instead of leaving frames out: see there.
 *
 * Below 100 % internal scale the frame is shrunk (one bilinear tap per pixel), the network runs at the smaller
 * "work extent", and its change is put back on the full frame with upstream's edge-aware enlargement. The work
 * extent is one measured to answer most like native in its time (docs/GATES.md, "Cheaper at 1600p"), or for other shapes a
 * size whose ViT raster has zero padding: sizes without it make the network collapse (tuning item 3). amdnr_get_work_extent reports the size chosen.
 */
#ifndef AMDNR_VK_H
#define AMDNR_VK_H

#include <stdint.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AMDNR_VERSION_MAJOR 0
#define AMDNR_VERSION_MINOR 2

typedef enum AmdnrResult {
    AMDNR_OK = 0,
    AMDNR_ERROR_INVALID_ARGUMENT = -1,   /* a null pointer, a zero extent, temporal_cadence > 1, ... */
    AMDNR_ERROR_UNSUPPORTED = -2,        /* the device, a format or an option this build cannot run */
    AMDNR_ERROR_FILES = -3,              /* weights or shaders missing or not matching */
    AMDNR_ERROR_VULKAN = -4,             /* a Vulkan call failed */
    AMDNR_ERROR_INTERNAL = -5
} AmdnrResult;

/* The network. OPT_ULTRA (CC_SMALL_FP8_OPTIMIZED, Ultra Performance level, int4 ViT layers) is the fastest and,
 * below 100 % scale, as good as the others; SMALL (CC_SMALL_FP8) is the closest to NVIDIA's own output at 100 %.
 * FULL is NVIDIA's larger network, trimmed (CC_SILVER_AARDWOLD_OPTIMIZED, Ultra Performance level): another, stronger look for
 * about 1.7 times the time. Its weights are made by tools/full_weights.sh; amdnr_create says AMDNR_ERROR_FILES without them. */
typedef enum AmdnrModel {
    AMDNR_MODEL_OPT_ULTRA = 0,       /* default */
    AMDNR_MODEL_OPT_PERFORMANCE = 1,
    AMDNR_MODEL_OPT_QUALITY = 2,
    AMDNR_MODEL_EXPERIMENTAL = 3,    /* CC_SMALL_FP8_EXPERIMENTAL */
    AMDNR_MODEL_SMALL = 4,           /* CC_SMALL_FP8: the reference */
    AMDNR_MODEL_FULL = 5             /* CC_SILVER_AARDWOLD_OPTIMIZED */
} AmdnrModel;

/* Internal-scale presets; the times are in README.md. CUSTOM uses AmdnrConfig.internal_scale. Each is snapped to a safe
 * work extent. */
typedef enum AmdnrPreset {
    AMDNR_PRESET_CUSTOM = 0,
    AMDNR_PRESET_NATIVE = 1,     /* 1.00 */
    AMDNR_PRESET_HIGH = 2,       /* 0.85; 1472x1040, never foveated, on 16:10 and 16:9 screens 2560 to 2880 wide */
    AMDNR_PRESET_BALANCED = 3,   /* 0.73; 1344x832, never foveated, on 16:10 and 16:9 screens 2560 to 2880 wide */
    AMDNR_PRESET_FAST = 4,       /* 0.59 */
    AMDNR_PRESET_FASTEST = 5,    /* 640x384, never foveated; other shapes and small frames 0.40 */
    AMDNR_PRESET_FASTER = 6      /* 16:10: 896x560 at 2560 to 2880 wide, else 832x528; 16:9: 960x544, never foveated; other shapes and small frames 0.50 */
} AmdnrPreset;

typedef struct AmdnrConfig {
    /* Folder holding the extracted 310.9.16 weights (CC_SMALL_FP8.bin, CC_SMALL_FP8_OPTIMIZED*.bin, ...). */
    const char* weights_dir;
    /* The shader tree made by tools/assemble_root.sh (it holds dlssnr-amd/). Weights missing from it are linked
     * in from weights_dir, so it has to be writable the first time. */
    const char* shaders_dir;
    AmdnrModel model_id;
    /* 1 (or 0): every frame. Anything else is refused. */
    uint32_t temporal_cadence;
    AmdnrPreset preset;
    /* CUSTOM only: the work extent's share of the frame's width and height, 0.40 .. 1.00. */
    float internal_scale;
    /* The z1-extreme-turbo shaders. Refused: on gfx1151 they cost 6-20 points of fidelity for 2-5 % of time. */
    uint32_t fp16_only_fastpath;
    /* 1: foveated. The network sees the middle of the picture at the preset's detail and the borders squeezed, down to half
     * the detail at the very edge: about a quarter fewer pixels. amdnr_get_work_extent gives the squeezed size. */
    uint32_t foveated;
    /* 2 or 3: the network runs again on its own answer, before that is enlarged: stronger texture, light and shadow. 0 or 1: once. */
    uint32_t passes;
    /* More passes: 0: at the first one's size; 1: at about half its pixels, for about half the added time. */
    uint32_t pass2_performance;
    /* The format of the frames to come, or 0. Known, the frame is worked on at its own depth: 8 and 10 bit ones then cost
     * about half the memory traffic, and a frame that does not fit that depth is refused: make a new context for it. 0 takes all. */
    VkFormat frame_format;
    /* 1: amdnr_set_game_data may be called. Without it that call is refused and nothing is kept ready for it. */
    uint32_t game_data;
} AmdnrConfig;

/* The caller's device, created on a queue family with compute and with:
 *   extensions: those amdnr_device_extensions returns for its physical device;
 *   features: shaderInt16; storageBuffer16BitAccess (1.1); storageBuffer8BitAccess, shaderFloat16, shaderInt8,
 *   vulkanMemoryModel, vulkanMemoryModelDeviceScope (1.2); subgroupSizeControl, synchronization2 (1.3);
 *   cooperativeMatrix; and where present workgroupMemoryExplicitLayout (+8/16BitAccess), pipelineRobustness,
 *   pipelineBinaries + maintenance5 (OPT_ULTRA and FULL need these last two; without them OPT_ULTRA runs as OPT_PERFORMANCE and FULL is refused).
 * amdnr_create names the first one missing. */
typedef struct AmdnrDevice {
    VkInstance instance;
    VkPhysicalDevice physical_device;
    VkDevice device;
    VkQueue queue;              /* used by amdnr_create / amdnr_resize only (weight upload), never by record */
    uint32_t queue_family;
    PFN_vkGetInstanceProcAddr get_instance_proc_addr;   /* null: the loader's; a layer passes the next one's */
    /* Called around each submit amdnr_create / amdnr_resize makes, so they can run on another thread than the one
     * using the queue. Null: the caller keeps the queue to itself for the whole call. */
    void (*queue_lock)(void* user);
    void (*queue_unlock)(void* user);
    void* queue_user;
} AmdnrDevice;

/* The frame to process, in place. Formats: R8G8B8A8 / B8G8R8A8 UNORM or SRGB (the encoded values are used, not
 * decoded), R16G16B16A16_SFLOAT, R32G32B32A32_SFLOAT, A2B10G10R10_UNORM, A2R10G10B10_UNORM. Usage must include
 * TRANSFER_SRC and TRANSFER_DST; one mip, one layer, one sample; owned by the queue family above. */
typedef enum AmdnrColourSpace {
    AMDNR_COLOUR_SDR = 0,     /* display-encoded, 0..1 */
    AMDNR_COLOUR_HDR10 = 1,   /* PQ, BT.2020 (VK_COLOR_SPACE_HDR10_ST2084_EXT) */
    AMDNR_COLOUR_SCRGB = 2    /* linear BT.709, 1.0 = 80 nits (VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT); a float format */
} AmdnrColourSpace;

typedef struct AmdnrFrame {
    VkImage image;
    VkFormat format;
    uint32_t width, height;
    VkImageLayout layout_before;   /* the layout it is in when the recorded work starts */
    VkImageLayout layout_after;    /* the layout to leave it in */
    AmdnrColourSpace colour_space; /* may change from frame to frame */
    VkImageView view;              /* 0, or a view of `image` in `format`, whose usage has SAMPLED and STORAGE: the picture is then made
                                    * straight on `image` where that gives the same pixels, without a copy in and out. It must stay
                                    * until the recorded work is done, with no more than 16 frames recorded and not done */
} AmdnrFrame;

typedef struct AmdnrContext_T* AmdnrContext;

/* The device extensions to enable for amdnr_create: the required one and the optional ones this physical device
 * has (a static list, valid until the next call; *count gets its length). */
const char* const* amdnr_device_extensions(VkPhysicalDevice physical_device, uint32_t* count);

/* Builds the network for frames of width x height. Blocks for the weight upload and pipeline creation (seconds the
 * first time; the pipeline caches in shaders_dir make later starts faster). */
AmdnrResult amdnr_create(const AmdnrDevice* device, const AmdnrConfig* config, uint32_t width, uint32_t height,
                         AmdnrContext* out);

/* A new frame size: rebuilds what depends on it (blocks like amdnr_create). The GPU must be done with the context. */
AmdnrResult amdnr_resize(AmdnrContext ctx, uint32_t width, uint32_t height);

/* Live controls, used from the next recorded frame on. Defaults: strength 1, paper white 203 nits, steady 0. */
typedef struct AmdnrControls {
    float strength;           /* 0 (the game's picture) .. 1 (the network's whole change) */
    float paper_white_nits;   /* HDR only, 80 .. 500: the level the game shows diffuse white at */
    float steady;             /* 1: hold the light the network adds steady where the game's picture is still; 0: off */
    uint32_t spread;          /* 2: each run of the network takes two frames, half of it in each, and its change follows the
                               * picture's motion on every frame. About half the time a frame; the change is one or two frames
                               * old. 3 or 4: the same over that many frames, a little cheaper again and up to a frame older each: worth it only
                               * with the game's own motion (amdnr_set_game_data) and at a high frame rate (docs/GATES.md).
                               * 0 or 1: a whole run every frame. The command buffers given to amdnr_record_dispatch have
                               * to be primary ones and to run in the order they were recorded in, each of them. */
    float pass2_strength;     /* more passes: how much of what they change, 0 .. 1 */
    float pass2_keep_colour;  /* more passes: 1: their light, shadow and texture with the first one's colours; 0: their own colours */
} AmdnrControls;
AmdnrResult amdnr_set_controls(AmdnrContext ctx, const AmdnrControls* controls);

/* How the network's change looks, used from its next run on. A context starts with the values in brackets, which are what NVIDIA's
 * DLL starts with. A call of its own, so that a caller that does not know it keeps them. */
typedef enum AmdnrStyle { AMDNR_STYLE_STANDARD = 0, AMDNR_STYLE_NATURAL = 1, AMDNR_STYLE_CINEMATIC = 2 } AmdnrStyle;
typedef struct AmdnrLook {
    AmdnrStyle style;   /* [STANDARD]. The others are graded too, by a shader of tools/tune_shaders.py (OPT_ULTRA only) */
    float light;        /* 0 .. 2 [1]: the network's local tone */
    float detail;       /* 0 .. 2 [1]: its local structure */
    float skin;         /* 0 .. 2: the same for skin, which the network finds itself; below 0 [-1]: as `detail` */
    float colour;       /* 0 .. 1 [1]: 0 keeps the game's own colours and takes only the change of brightness */
} AmdnrLook;
AmdnrResult amdnr_set_look(AmdnrContext ctx, const AmdnrLook* look);

/* 1: the game's own pixels stay where its HUD is, found by itself: what stands exactly still in the corners and along the top and
 * bottom while the picture around it moves. Known after about half a second. 0 [the default]: off. */
AmdnrResult amdnr_set_hud(AmdnrContext ctx, int keep);

/* Sharpening, 0 [the default]: off and free .. 1: only what the network adds, never the game's own picture.
 * Never on a HUD that amdnr_set_hud keeps. */
AmdnrResult amdnr_set_sharpen(AmdnrContext ctx, float amount);

/* The last touch on the finished picture; both 0 [the default]: off, free, and the picture is the same to the bit.
 *   grain 0 .. 1: fine grain over the network's change, as strong as that change is, new on every frame; hides flicker at small sizes.
 *     None in black, and none on a HUD: that is looked for as amdnr_set_hud(3) does it, whether or not it is kept.
 *   keep_lights 0 or 1: bright lights keep the game's own colour, where the network makes them paler. */
typedef struct AmdnrFinish { float grain; uint32_t keep_lights; } AmdnrFinish;
AmdnrResult amdnr_set_finish(AmdnrContext ctx, const AmdnrFinish* finish);

/* The game's own depth and motion of the frame the next amdnr_record_dispatch is for, and only of that one: call it before each.
 * The images are read by compute work of that dispatch, in the layouts given, behind a barrier the caller records; either view may be
 * null. Any size of the frame's shape. No data, or both amounts 0: the output is what it is without this call, bit for bit.
 * Works where the network's change is carried from frame to frame (spread 2 to 4, steady, or sharpening); otherwise it does nothing.
 *   depth: near: 0 the high end, 1 the low end of a depth buffer; 2 the image holds the distance itself.
 *     edge_guard 0 .. 1: how strictly places that have just come into view take their change from what is as far away.
 *     sky_less, far_less 0 .. 1: how much of the network's change is taken back in the sky (the far end of the depth buffer) and in the
 *     distance, more and more over the 3.5 doublings of distance from far_from on (log2 of near plane distances).
 *     near_more 0 .. 0.5: how much more of it on what is nearest: all of that up to 2.5 doublings before far_from, none from 1 before it on.
 *     Never on a HUD: looked for as amdnr_set_hud(3) does it, whether or not it is kept.
 *   motion: (value - motion_zero) * motion_x/y is where the pixel was one frame ago less where it is, in parts of the frame.
 *     game_motion 0 .. 1: how far those vectors take the place of the search, where they cover the pixel and the picture agrees. */
typedef struct AmdnrGameData {
    VkImageView depth; VkImageLayout depth_layout; uint32_t near_end; float edge_guard;
    VkImageView motion; VkImageLayout motion_layout; float motion_x, motion_y, motion_zero, game_motion;
    float sky_less, far_less, far_from, near_more;
} AmdnrGameData;
AmdnrResult amdnr_set_game_data(AmdnrContext ctx, const AmdnrGameData* data);

/* The motion the last recorded dispatch measures, for work recorded after it into the same command buffer (compute, behind a barrier;
 * read only). A vec4 per block, `first` on, `columns` x `rows` of them over the frame: xy times scale_x/y is where the block was one
 * frame ago less where it is, in parts of the frame; w how well its light agrees (0 .. 1). AMDNR_ERROR_UNSUPPORTED: it measured none. */
typedef struct AmdnrMotion { VkBuffer buffer; uint32_t first, columns, rows; float scale_x, scale_y; } AmdnrMotion;
AmdnrResult amdnr_get_motion(AmdnrContext ctx, AmdnrMotion* out);

/* Records the whole processing of one frame into cmd (recording, on the context's queue family). Submits from one
 * context must go to one queue, in order; the recorded work waits for earlier work on the frame and on the
 * context's own images. */
AmdnrResult amdnr_record_dispatch(AmdnrContext ctx, VkCommandBuffer cmd, const AmdnrFrame* frame);

/* GPU time of the latest recorded dispatch that has finished (all of it: shrink, network, enlargement), in
 * milliseconds; 0 until one has. Never waits. */
float amdnr_get_last_gpu_time_ms(AmdnrContext ctx);

/* The same dispatch's parts in ms: copy in, preparation (HDR, shrink), network, enlargement, copy out. */
void amdnr_get_last_gpu_split_ms(AmdnrContext ctx, float out[5]);

/* The work extent the network runs at (the frame's own extent at 100 %). */
void amdnr_get_work_extent(AmdnrContext ctx, uint32_t* width, uint32_t* height);
/* The size a preset would work at on a W x H frame, as amdnr_get_work_extent would give it; needs no context. Returns 1 when
 * `foveated` makes a difference for this preset and frame, 0 when it has no effect. */
uint32_t amdnr_get_preset_extent(AmdnrPreset preset, uint32_t foveated, uint32_t frame_width, uint32_t frame_height, uint32_t* width, uint32_t* height);
/* The same for AMDNR_MODEL_FULL, which has sizes of its own. offered 0: the preset is too small for that network on this frame and
 * runs as FASTER, whose size this gives. */
uint32_t amdnr_get_full_extent(AmdnrPreset preset, uint32_t foveated, uint32_t frame_width, uint32_t frame_height, uint32_t* width, uint32_t* height, uint32_t* offered);

/* The second pass's work extent; 0 x 0 with one pass. */
void amdnr_get_pass2_extent(AmdnrContext ctx, uint32_t* width, uint32_t* height);

/* The last error's description, for logs. Never null. */
const char* amdnr_last_error(AmdnrContext ctx);

/* The GPU must be done with everything recorded for the context. */
void amdnr_destroy(AmdnrContext ctx);

#ifdef __cplusplus
}
#endif
#endif
