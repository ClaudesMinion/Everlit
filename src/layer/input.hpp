// Keys and pointer of the game's own window: a second keyboard and pointer on its Wayland connection, or its own xcb
// connection polled once a frame; and every game pad (pads.hpp). Key codes are evdev's on both (X11's minus 8). Nothing is taken from the game.
#pragma once
#include <string>
#include <strings.h>
#include <vector>
#include <vulkan/vulkan.h>
struct wl_display;
struct wl_surface;

namespace amdnr {
int key_code(const std::string& name);    // 0: unknown
std::string key_name(int code);

struct InputFrame {
    std::vector<std::pair<int, bool>> keys;   // code, down; in order
    float dx = 0, dy = 0, wheel = 0;
    bool left = false;
    std::vector<std::pair<int, bool>> pad;    // evdev's buttons, directions as BTN_DPAD_*, and kPadOpen
    bool focus = true;         // the game's window has the keyboard: a pad is read whoever has it
};

class Input {
public:
    void attach_wayland(VkSurfaceKHR s, wl_display* d);
    void attach_x11(VkSurfaceKHR s, uint32_t window);
    void detach(VkSurfaceKHR s);
    void poll(VkSurfaceKHR s, InputFrame& out, bool select_alone = false);   // select_alone: Settings::pad_open
};
Input& input();
// The fastest display's refresh rate in Hz, 0: unknown. Asks the desktop: not for every frame.
float display_refresh();
// The brightest display's peak and its white for SDR programs, in nits, as the desktop has them now; 0: unknown.
// The first call asks and waits for the answer, later ones only take in what the desktop sent since.
struct DisplayLight { float peak = 0, white = 0; };
DisplayLight display_light();
}  // namespace amdnr
