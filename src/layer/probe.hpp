// The game data probe, EVERLIT_GAME_DATA=1: which of the images a game makes are its depth and its motion? Follows the state of those
// that could be, reads a few of them at present and compares them with the picture; the ones it is sure of go to the network's carry step
// (Edge guard, Game motion).
// Where the desktop app has put its file into the game's folder (src/gamefile), that names them instead, and the probe rests.
// Without the variable and without the file no function here is hooked and nothing runs.
#pragma once
#include <memory>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>
#include "amdnr_vk.h"

namespace amdnr {
class Probe {
public:
    static bool on();       // asked for
    static bool logs();     // EVERLIT_GAME_DATA_LOG alone: only the frame times, to compare with
    static std::shared_ptr<Probe> make(VkDevice device, VkPhysicalDevice physical, PFN_vkGetDeviceProcAddr gdpa, VkInstance instance, PFN_vkGetInstanceProcAddr gipa);   // null: neither
    struct Own { Own(); ~Own(); };   // while one lives, images this thread makes are ours, not the game's (the library's calls come through the loader)
    static PFN_vkVoidFunction hook(const char* name);   // what a device's function is replaced by, null: nothing
    ~Probe();
    void stop();   // the GPU is idle: everything of its own goes
    // All under the device's queue lock, which `lock` and `unlock` take for a game thread that destroys an image we may be reading
    void queue_lock(void (*lock)(void*), void (*unlock)(void*), void* user);
    void submitted(VkQueue q, uint32_t family, const VkCommandBuffer* cmds, uint32_t n);
    bool wants(VkExtent2D screen, bool shown, VkQueue q, uint32_t family);   // a frame of ours is needed even where nothing else is to be done. The first call of a frame; shown: Show is held
    void picture(VkCommandBuffer cmd, VkImage image, VkFormat format, VkExtent2D screen, VkQueue q, uint32_t family, VkFence fence);   // in PRESENT_SRC, as the game left it
    void compare(VkCommandBuffer cmd, const AmdnrMotion* ours);   // after the network's work
    // The locked ones, ready to be read by the work recorded after this into `cmd`, and how far each is let in: 0 .. 1, so that nothing
    // switches while the player looks. A null view: not this frame. give_back() after that work, before compare().
    // depth, motion: whether they are wanted. One that is not is left alone: nothing of it is waited for or turned
    AmdnrGameData take(VkCommandBuffer cmd, VkQueue q, uint32_t family, VkFence fence, bool depth = true, bool motion = true);
    void cost(float ms);             // the network's last frame, all of our GPU time: for the log
    void give_back(VkCommandBuffer cmd);
    // Both as pictures over the lower half of `to` (in TRANSFER_DST): depth left, near bright; motion right, its way the colour, its speed the
    // brightness. space: ui.frag's SPACE. The locked ones, or those EVERLIT_SHOW_GAME_DATA=#12,#31 names by the log's number
    // EVERLIT_GAME_DATA_CLIP=<folder>: clip() asks for the next 90 frames of picture, depth and motion, record() takes each, after picture()
    bool clip();
    void record(VkCommandBuffer cmd, VkImage image, VkFormat format, int space, VkQueue q, uint32_t family, VkFence fence);
    static bool shows();             // EVERLIT_SHOW_GAME_DATA
    void show(VkCommandBuffer cmd, VkImage to, VkExtent2D size, int space, VkQueue q, uint32_t family, VkFence fence);
    struct Status { bool depth = false, motion = false, file = false; float motion_used = 0; const char* word = "none"; bool decided = false; int learned[2] = {-1, -1}, cuts = 0, cuts_needed = 0; };   // decided: there is a verdict on both, if only that there is none. learned: how far learning is, %, -1: not learning
      // motion_used: 0..1, while it fades in
    Status status();                 // what is locked
    // What was locked in this game before, "" for nothing: tried first, and sooner sure. remembered() gives what to keep for the next start
    // Where nothing is remembered it learns first: watches, uses nothing, and decides after enough play
    void remember(const std::string& depth, const std::string& motion, const std::string& about, const std::string& note);
    std::string note();              // "often lost": too many hard failures in this session
    std::string about();             // the scores, the day and the tests of what is remembered
    int file_word() const;           // the game's file: 0 not there, 1 there and silent, 2 used in this session
    void forget();                   // Search again
    std::string remembered(int kind);   // 0 depth, 1 motion
    void sent(bool ok);              // the command buffer went to the queue, or was thrown away
    void done(VkFence fence);        // signalled, before it is reset
    void presented();                // one frame: its time
    struct State; State* s;
private:
    Probe();
};
}  // namespace amdnr
