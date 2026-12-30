// The in-game menu (Dear ImGui): top right, 10 px from the edges. Draws into the swapchain image with dynamic rendering.
#pragma once
#include <functional>
#include <set>
#include <string>
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#include "input.hpp"
#include "lsfg.hpp"

namespace amdnr {
struct MenuInfo {              // what the layer tells the menu each frame
    VkExtent2D extent{};
    int space = 0;             // ui.frag's SPACE
    VkColorSpaceKHR signal{};
    uint32_t work_w = 0, work_h = 0, pass2_w = 0, pass2_h = 0;
    float gpu_ms = 0, split[5] = {};
    bool running = false, building = false, hdr = false;
    float limit_fps = 0;       // the frame limit in use, 0: none
    float refresh = 0;         // the display's, Hz, 0: unknown
    float desk_peak = 0, desk_white = 0, peak = 0, paper_white = 0;   // the display's as the desktop has them (0: unknown), and what Auto HDR uses
    bool expanding = false, hdr_offered = false;   // Auto HDR is at work; the display takes HDR10
    bool by_fg = false;        // set by Auto FG
    float work_ms = 0, gpu_busy = 0, missed = 0;   // the pacer's numbers: a frame's need, and shares 0..1
    struct Level { uint32_t w = 0, h = 0; bool fovea = true, offered = true; } levels[5];   // each quality's work size on this screen, whether Foveated does anything for it, and whether the network is any use at it
    bool full = false;   // the Full network runs, chosen in the desktop app
    bool game_data = false, data_file = false, depth = false, motion = false, carried = false;   // asked for (EVERLIT_GAME_DATA=1); found and trusted; the network's light is carried between frames, which both work on
    const char* data_word = "none";   // how it stands with them (Probe::Status)
    bool data_decided = false;   // the game has been learned, if only that it has none
    int data_learned[2] = {-1, -1}, data_cuts = 0, data_cuts_needed = 0;   // depth and motion: how far learning is, %, -1: not learning
    int spread = 2;   // the schedule that runs
    std::string problem;       // why it is not running
};

class Menu {
public:
    struct Device {
        VkInstance instance; VkPhysicalDevice physical; VkDevice device; VkQueue queue; uint32_t family;
        PFN_vkGetInstanceProcAddr gipa; PFN_vkGetDeviceProcAddr gdpa;
        PFN_vkSetDeviceLoaderData set_loader_data;
    };
    ~Menu();
    // Prepares for this format; the GPU must be done with earlier frames when it changes.
    bool prepare(const Device& d, VkFormat format, int space);
    bool same(VkFormat format, int space) const { return ready_ && format == format_ && space == space_; }
    void shutdown();
    bool open() const { return open_; }
    void flush(const Settings& s);    // saves what is waiting to be saved
    // One frame of input and layout. True: there is something to draw (draw()).
    bool frame(const InputFrame& in, const MenuInfo& info, Settings& s, float dt);
    void draw(VkCommandBuffer cmd);   // inside a rendering scope on the image
    bool take_repace() { const bool r = repace_; repace_ = false; return r; }   // frame generation or Auto HDR went on or off: the game should make a new swapchain
    bool show = false;                // the game's depth and motion as pictures, while the button is held
    bool take_search() { const bool r = search_; search_ = false; return r; }   // Search again was pressed
    float peak_tried() const { return tuning_ && peaked_ ? try_peak_ : 0; }   // the calibration's white box, nits: what the display has to be told of
    float compare = 0.0f;             // the split's place, 0 (off) .. 1
private:
    void style(float scale);
    void window(const MenuInfo& i, Settings& s);
    void toast(const MenuInfo& i, const Settings& s);
    void calibrate(const MenuInfo& i, Settings& s);
    void changed(bool keys = false);
    void pad(const InputFrame& in, Settings& s, float dt);
    void walk();                      // the pad's move, over what this frame drew; the mark round what has the focus
    bool ready_ = false, search_ = false, sure_ = false, open_ = false, context_ = false;
    VkFormat format_ = VK_FORMAT_UNDEFINED; int space_ = 0; float scale_ = 0;
    bool custom_ = false;             // the limit is being chosen on the slider
    bool advanced_ = false;           // the Look page shows its advanced rows
    bool tuning_ = false, white_ = false, peaked_ = false; float try_peak_ = 0, try_white_ = 0;   // the calibration screen: which picture it shows, whether peak is asked for, and the values so far
    int page_ = 0, bind_ = 0;         // bind_: 1 menu key, 2 on/off key being chosen
    bool by_pad_ = false, enter_ = false;              // worked by pad last; to the page's first control
    std::set<int> down_, stale_;                       // the pad's buttons that are down, and those that were as the menu opened: nothing until let go
    int dir_ = 0; float dir_t_ = 0, dir_next_ = 0;     // the direction held, for how long, and when it counts again
    uint32_t back_to_ = 0;                             // the control to return to once the calibration closes
    float toast_ = 0, save_ = 0, saved_note_ = 0;
    bool save_fg_ = false, repace_ = false, hdr_was_ = false, fg_was_ = false, fg_seen_ = false;
    bool save_game_ = false, save_keys_ = false, failed_save_ = false;
    float history_[120] = {}; int head_ = 0;
    float cx_ = 0, cy_ = 0; bool cursor_ = false;
    float fps_ = 0, fps_shown_ = 0, fps_age_ = 1;
};
}  // namespace amdnr
