// What the file in the game's folder (Windows side, src/gamefile) hands the layer (Linux side, src/layer/probe.cpp): one block in the game's
// own memory, which both see under one address. The address goes over once, as a text inside a tiny shader module the layer recognises.
#pragma once
#include <stdint.h>
#define EVERLIT_FILE_TEXT "everlit-game-file-1:"   // and the block's address, 16 hex digits
#define EVERLIT_FILE_MAGIC "EVERFILE"
enum { kFileRing = 32, kFileOpen = 4, kFileVersion = 1 };
enum { kFileInverted = 1, kFileInfinite = 2, kFileShownMotion = 4, kFileJitteredMotion = 8, kFileReset = 16 };   // ShownMotion: its vectors count in pixels of the upscaled picture
// One call of the upscaler. depth, motion: the VkImages as the layer sees them. A vector times scale: pixels, to where the place was one frame ago
struct EverlitFileFrame {
    volatile uint64_t seq;   // 0 while it is written
    uint64_t depth, motion; float scale[2], jitter[2], near_, far_, metres; uint32_t render[2], shown[2], flags;
};
// While the upscaler's own work is recorded: the thread at it, by its TEB, so that the layer knows the command buffer it goes to
struct EverlitFileOpen { volatile uint64_t thread, seq; };
struct EverlitFileBlock {
    char magic[8]; uint32_t version, size; volatile uint64_t latest; volatile int32_t opened; uint32_t unused;
    struct EverlitFileOpen open[kFileOpen]; struct EverlitFileFrame ring[kFileRing];
};
