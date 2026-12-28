#include "../env.hpp"
#include "input.hpp"
#include "pads.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <poll.h>
#include <unistd.h>
#include <linux/input-event-codes.h>
#include <wayland-client.h>
#include <xcb/xcb.h>
#include "relative-pointer-client.h"
#include "color-management-client.h"

namespace amdnr {
namespace {
struct Key { int code; const char* name; };
const Key kKeys[] = {
    {KEY_INSERT, "Insert"}, {KEY_DELETE, "Delete"}, {KEY_BACKSPACE, "Backspace"}, {KEY_HOME, "Home"}, {KEY_END, "End"},
    {KEY_PAGEUP, "Page Up"}, {KEY_PAGEDOWN, "Page Down"}, {KEY_TAB, "Tab"}, {KEY_CAPSLOCK, "Caps Lock"}, {KEY_SPACE, "Space"},
    {KEY_F1, "F1"}, {KEY_F2, "F2"}, {KEY_F3, "F3"}, {KEY_F4, "F4"}, {KEY_F5, "F5"}, {KEY_F6, "F6"}, {KEY_F7, "F7"}, {KEY_F8, "F8"},
    {KEY_F9, "F9"}, {KEY_F10, "F10"}, {KEY_F11, "F11"}, {KEY_F12, "F12"}, {KEY_SCROLLLOCK, "Scroll Lock"}, {KEY_PAUSE, "Pause"},
    {KEY_NUMLOCK, "Num Lock"}, {KEY_SYSRQ, "Print"}, {KEY_MENU, "Menu"}, {KEY_COMPOSE, "Menu key"}, {KEY_GRAVE, "Grave"}, {KEY_MINUS, "Minus"}, {KEY_EQUAL, "Equal"},
    {KEY_LEFTBRACE, "Left bracket"}, {KEY_RIGHTBRACE, "Right bracket"}, {KEY_BACKSLASH, "Backslash"}, {KEY_SEMICOLON, "Semicolon"},
    {KEY_APOSTROPHE, "Apostrophe"}, {KEY_COMMA, "Comma"}, {KEY_DOT, "Period"}, {KEY_SLASH, "Slash"}, {KEY_LEFTSHIFT, "Left Shift"},
    {KEY_RIGHTSHIFT, "Right Shift"}, {KEY_LEFTCTRL, "Left Ctrl"}, {KEY_RIGHTCTRL, "Right Ctrl"}, {KEY_LEFTALT, "Left Alt"}, {KEY_RIGHTALT, "Right Alt"},
    {KEY_A, "A"}, {KEY_B, "B"}, {KEY_C, "C"}, {KEY_D, "D"}, {KEY_E, "E"}, {KEY_F, "F"}, {KEY_G, "G"}, {KEY_H, "H"}, {KEY_I, "I"}, {KEY_J, "J"},
    {KEY_K, "K"}, {KEY_L, "L"}, {KEY_M, "M"}, {KEY_N, "N"}, {KEY_O, "O"}, {KEY_P, "P"}, {KEY_Q, "Q"}, {KEY_R, "R"}, {KEY_S, "S"}, {KEY_T, "T"},
    {KEY_U, "U"}, {KEY_V, "V"}, {KEY_W, "W"}, {KEY_X, "X"}, {KEY_Y, "Y"}, {KEY_Z, "Z"},
    {KEY_1, "1"}, {KEY_2, "2"}, {KEY_3, "3"}, {KEY_4, "4"}, {KEY_5, "5"}, {KEY_6, "6"}, {KEY_7, "7"}, {KEY_8, "8"}, {KEY_9, "9"}, {KEY_0, "0"},
    {KEY_KP0, "Num 0"}, {KEY_KP1, "Num 1"}, {KEY_KP2, "Num 2"}, {KEY_KP3, "Num 3"}, {KEY_KP4, "Num 4"}, {KEY_KP5, "Num 5"}, {KEY_KP6, "Num 6"},
    {KEY_KP7, "Num 7"}, {KEY_KP8, "Num 8"}, {KEY_KP9, "Num 9"}, {KEY_KPPLUS, "Num plus"}, {KEY_KPMINUS, "Num minus"}, {KEY_KPASTERISK, "Num star"}, {KEY_KPSLASH, "Num slash"},
    // a pad's buttons that the menu itself is not worked with
    {BTN_X, "Pad X"}, {BTN_Y, "Pad Y"}, {BTN_THUMBL, "Left stick click"}, {BTN_THUMBR, "Right stick click"}, {BTN_MODE, "Pad Guide"},
    {BTN_TRIGGER_HAPPY5, "Paddle 1"}, {BTN_TRIGGER_HAPPY6, "Paddle 2"}, {BTN_TRIGGER_HAPPY7, "Paddle 3"}, {BTN_TRIGGER_HAPPY8, "Paddle 4"},
};

struct Source {
    virtual ~Source() = default;
    virtual void poll(InputFrame& out) = 0;
};

struct Wayland : Source {
    wl_display* display; wl_event_queue* queue = nullptr; wl_registry* registry = nullptr;
    wl_seat* seat = nullptr; wl_keyboard* keyboard = nullptr; wl_pointer* pointer = nullptr;
    zwp_relative_pointer_manager_v1* manager = nullptr; zwp_relative_pointer_v1* relative = nullptr;
    InputFrame pending; bool left = false, entered = false;

    explicit Wayland(wl_display* d) : display(d) {
        queue = wl_display_create_queue(d);
        auto* wrap = static_cast<wl_display*>(wl_proxy_create_wrapper(d));
        wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(wrap), queue);
        registry = wl_display_get_registry(wrap);
        wl_proxy_wrapper_destroy(wrap);
        static const wl_registry_listener rl = {
            [](void* u, wl_registry* r, uint32_t name, const char* i, uint32_t v) {
                auto& s = *static_cast<Wayland*>(u);
                if (!std::strcmp(i, wl_seat_interface.name) && !s.seat) {
                    s.seat = static_cast<wl_seat*>(wl_registry_bind(r, name, &wl_seat_interface, v < 5 ? v : 5));
                    static const wl_seat_listener sl = {[](void* u2, wl_seat*, uint32_t caps) { static_cast<Wayland*>(u2)->caps(caps); }, [](void*, wl_seat*, const char*) {}};
                    wl_seat_add_listener(s.seat, &sl, u);
                } else if (!std::strcmp(i, zwp_relative_pointer_manager_v1_interface.name))
                    s.manager = static_cast<zwp_relative_pointer_manager_v1*>(wl_registry_bind(r, name, &zwp_relative_pointer_manager_v1_interface, 1));
            },
            [](void*, wl_registry*, uint32_t) {}};
        wl_registry_add_listener(registry, &rl, this);
        wl_display_roundtrip_queue(d, queue);
        wl_display_roundtrip_queue(d, queue);
    }
    void caps(uint32_t c) {
        if ((c & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard) {
            keyboard = wl_seat_get_keyboard(seat);
            static const wl_keyboard_listener kl = {
                [](void*, wl_keyboard*, uint32_t, int fd, uint32_t) { close(fd); },
                [](void* u, wl_keyboard*, uint32_t, wl_surface*, wl_array*) { static_cast<Wayland*>(u)->entered = true; }, [](void* u, wl_keyboard*, uint32_t, wl_surface*) { static_cast<Wayland*>(u)->entered = false; },
                [](void* u, wl_keyboard*, uint32_t, uint32_t, uint32_t key, uint32_t st) {
                    if (st <= 1) static_cast<Wayland*>(u)->pending.keys.push_back({int(key), st == 1}); },
                [](void*, wl_keyboard*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {}, [](void*, wl_keyboard*, int32_t, int32_t) {}};
            wl_keyboard_add_listener(keyboard, &kl, this);
        }
        if ((c & WL_SEAT_CAPABILITY_POINTER) && !pointer) {
            pointer = wl_seat_get_pointer(seat);
            static const wl_pointer_listener pl = {
                [](void*, wl_pointer*, uint32_t, wl_surface*, wl_fixed_t, wl_fixed_t) {}, [](void* u, wl_pointer*, uint32_t, wl_surface*) { static_cast<Wayland*>(u)->left = false; },
                [](void*, wl_pointer*, uint32_t, wl_fixed_t, wl_fixed_t) {},
                [](void* u, wl_pointer*, uint32_t, uint32_t, uint32_t b, uint32_t st) { if (b == BTN_LEFT) static_cast<Wayland*>(u)->left = st == 1; },
                [](void* u, wl_pointer*, uint32_t, uint32_t axis, wl_fixed_t v) { if (axis == 0) static_cast<Wayland*>(u)->pending.wheel -= float(wl_fixed_to_double(v)) / 15.0f; },
                [](void*, wl_pointer*) {}, [](void*, wl_pointer*, uint32_t) {}, [](void*, wl_pointer*, uint32_t, uint32_t) {}, [](void*, wl_pointer*, uint32_t, int32_t) {}};
            wl_pointer_add_listener(pointer, &pl, this);
        }
    }
    void poll(InputFrame& out) override {
        if (pointer && manager && !relative) {
            relative = zwp_relative_pointer_manager_v1_get_relative_pointer(manager, pointer);
            static const zwp_relative_pointer_v1_listener rl = {[](void* u, zwp_relative_pointer_v1*, uint32_t, uint32_t, wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t, wl_fixed_t) {
                auto& p = static_cast<Wayland*>(u)->pending; p.dx += float(wl_fixed_to_double(dx)); p.dy += float(wl_fixed_to_double(dy)); }};
            zwp_relative_pointer_v1_add_listener(relative, &rl, this);
        }
        // Read what has arrived without waiting; the game's own reader may be doing the same
        if (wl_display_prepare_read_queue(display, queue) == 0) {
            wl_display_flush(display);
            pollfd p{wl_display_get_fd(display), POLLIN, 0};
            if (::poll(&p, 1, 0) > 0) wl_display_read_events(display); else wl_display_cancel_read(display);
        }
        wl_display_dispatch_queue_pending(display, queue);
        out = pending; out.left = left; out.focus = !keyboard || entered;
        pending = {};
    }
    ~Wayland() override {
        if (relative) zwp_relative_pointer_v1_destroy(relative);
        if (manager) zwp_relative_pointer_manager_v1_destroy(manager);
        if (pointer) wl_pointer_destroy(pointer);
        if (keyboard) wl_keyboard_destroy(keyboard);
        if (seat) wl_seat_destroy(seat);
        if (registry) wl_registry_destroy(registry);
        if (queue) wl_event_queue_destroy(queue);
    }
};

template <class T> struct Free { void operator()(T* p) const { std::free(p); } };
template <class T> using Reply = std::unique_ptr<T, Free<T>>;

struct X11 : Source {
    xcb_connection_t* c; xcb_window_t window; std::vector<xcb_window_t> family; uint32_t age = 0;
    uint8_t old[32] = {}; bool have = false, moved = false; int px = 0, py = 0;
    explicit X11(xcb_window_t w) : c(xcb_connect(nullptr, nullptr)), window(w) {}
    ~X11() override { xcb_disconnect(c); }
    void refresh() {   // the window and those it sits in: Wine draws into a child of the focused one
        family = {window};
        for (xcb_window_t w = window; family.size() < 12;) {
            Reply<xcb_query_tree_reply_t> t(xcb_query_tree_reply(c, xcb_query_tree(c, w), nullptr));
            if (!t || !t->parent || t->parent == t->root) break;
            family.push_back(w = t->parent);
        }
    }
    void poll(InputFrame& out) override {
        if (xcb_connection_has_error(c)) return;
        if (age++ % 120 == 0) refresh();
        const auto kc = xcb_query_keymap(c); const auto fc = xcb_get_input_focus(c); const auto pc = xcb_query_pointer(c, window);
        Reply<xcb_query_keymap_reply_t> k(xcb_query_keymap_reply(c, kc, nullptr));
        Reply<xcb_get_input_focus_reply_t> f(xcb_get_input_focus_reply(c, fc, nullptr));
        Reply<xcb_query_pointer_reply_t> p(xcb_query_pointer_reply(c, pc, nullptr));
        while (xcb_generic_event_t* e = xcb_poll_for_event(c)) std::free(e);
        bool focus = false;
        if (f) for (xcb_window_t w : family) focus |= w == f->focus;
        out.focus = focus;
        if (!focus || !k) { have = moved = false; return; }
        if (have) for (int i = 8; i < 256; ++i) {
            const bool now = k->keys[i / 8] >> (i % 8) & 1, was = old[i / 8] >> (i % 8) & 1;
            if (now != was) out.keys.push_back({i - 8, now});
        }
        std::memcpy(old, k->keys, 32); have = true;
        if (p) {
            if (moved) { out.dx = float(p->win_x - px); out.dy = float(p->win_y - py); }
            px = p->win_x; py = p->win_y; moved = true; out.left = p->mask & XCB_BUTTON_MASK_1;
        }
    }
};

std::mutex g_lock;
struct Attached { wl_display* display = nullptr; uint32_t window = 0; std::unique_ptr<Source> source; };
std::map<VkSurfaceKHR, Attached> g_surfaces;

// EVERLIT_TEST_KEYS="Insert@30,Down@40,Move:20:10@50,Hold:30@60": presses, the pointer moved, its button held for so many frames, at those frames, for the tests
void scripted(InputFrame& out) {
    static const char* const script = own_env("TEST_KEYS");
    if (!script) return;
    static int frame = 0; ++frame;
    std::string s = script;
    for (size_t a = 0; a < s.size();) {
        size_t e = s.find(',', a); if (e == std::string::npos) e = s.size();
        const std::string one = s.substr(a, e - a); const size_t at = one.find('@'); a = e + 1;
        if (at == std::string::npos) continue;
        const std::string n = one.substr(0, at); const int when = std::atoi(one.c_str() + at + 1);
        float x, y; if (std::sscanf(n.c_str(), "Move:%f:%f", &x, &y) == 2) { if (frame == when) { out.dx += x; out.dy += y; } continue; }
        if (int n_; std::sscanf(n.c_str(), "Hold:%d", &n_) == 1) { out.left |= frame >= when && frame < when + n_; continue; }
        static const std::pair<const char*, int> kPad[] = {{"Pad open", kPadOpen}, {"Pad A", BTN_SOUTH}, {"Pad B", BTN_EAST}, {"Pad LB", BTN_TL}, {"Pad RB", BTN_TR}, {"Pad up", BTN_DPAD_UP}, {"Pad down", BTN_DPAD_DOWN}, {"Pad left", BTN_DPAD_LEFT}, {"Pad right", BTN_DPAD_RIGHT}, {"Pad X", BTN_X}};
        const size_t colon = n.find(':'); bool pad = false;   // "Pad right:40": held for so many frames
        for (const auto& [name, code] : kPad) if (n.substr(0, colon) == name) { pad = true; if (frame == when) out.pad.push_back({code, true}); if (frame == when + (colon == std::string::npos ? 2 : std::atoi(n.c_str() + colon + 1))) out.pad.push_back({code, false}); }
        if (pad) continue;
        const int code = n == "Up" ? KEY_UP : n == "Down" ? KEY_DOWN : n == "Left" ? KEY_LEFT : n == "Right" ? KEY_RIGHT : n == "Enter" ? KEY_ENTER : key_code(n);
        if (frame == when) out.keys.push_back({code, true});
        if (frame == when + 2) out.keys.push_back({code, false});
    }
}
}  // namespace

int key_code(const std::string& n) { for (const Key& k : kKeys) if (!strcasecmp(k.name, n.c_str())) return k.code; return 0; }
std::string key_name(int c) { for (const Key& k : kKeys) if (k.code == c) return k.name; return ""; }

void Input::attach_wayland(VkSurfaceKHR s, wl_display* d) { std::lock_guard g(g_lock); g_surfaces[s] = Attached{d, 0, nullptr}; }
void Input::attach_x11(VkSurfaceKHR s, uint32_t w) { std::lock_guard g(g_lock); g_surfaces[s] = Attached{nullptr, w, nullptr}; }
void Input::detach(VkSurfaceKHR s) { std::lock_guard g(g_lock); g_surfaces.erase(s); }
void Input::poll(VkSurfaceKHR s, InputFrame& out, bool select_alone) {
    std::lock_guard g(g_lock);
    if (const auto i = g_surfaces.find(s); i != g_surfaces.end()) {
        Attached& a = i->second;
        if (!a.source) { if (a.display) a.source = std::make_unique<Wayland>(a.display); else a.source = std::make_unique<X11>(a.window); }
        a.source->poll(out);
    }
    if (static const bool scripts = own_env("TEST_KEYS") != nullptr; !scripts) pads().take(out.pad, select_alone);   // a test is not to be played along with
    if (!out.focus) std::erase_if(out.pad, [](const auto& e) { return e.second; });   // meant for another window
    scripted(out);
}
// On a connection of its own. Outputs bound on the game's would make the desktop tell the game's windows about them, and a
// game may not expect an output it did not ask for.
float display_refresh() {
    if (std::getenv("WAYLAND_SOCKET")) return 0;   // a socket handed over for one connection: the game's
    wl_display* d = wl_display_connect(nullptr);
    if (!d) return 0;
    struct Found { int mhz = 0; std::vector<wl_output*> outputs; } found;
    static const wl_registry_listener rl = {
        [](void* u, wl_registry* r, uint32_t name, const char* i, uint32_t v) {
            if (std::strcmp(i, wl_output_interface.name)) return;
            auto* o = static_cast<wl_output*>(wl_registry_bind(r, name, &wl_output_interface, v < 2 ? v : 2));
            static_cast<Found*>(u)->outputs.push_back(o);
            static const wl_output_listener ol = [] {
                wl_output_listener l{};
                l.geometry = [](void*, wl_output*, int32_t, int32_t, int32_t, int32_t, int32_t, const char*, const char*, int32_t) {};
                l.mode = [](void* u2, wl_output*, uint32_t flags, int32_t, int32_t, int32_t mhz) { if (flags & WL_OUTPUT_MODE_CURRENT) { auto& f = *static_cast<Found*>(u2); if (mhz > f.mhz) f.mhz = mhz; } };
                l.done = [](void*, wl_output*) {}; l.scale = [](void*, wl_output*, int32_t) {};
                return l; }();
            wl_output_add_listener(o, &ol, u);
        },
        [](void*, wl_registry*, uint32_t) {}};
    wl_registry* r = wl_display_get_registry(d);
    wl_registry_add_listener(r, &rl, &found);
    wl_display_roundtrip(d); wl_display_roundtrip(d);
    for (wl_output* o : found.outputs) wl_output_destroy(o);
    wl_registry_destroy(r); wl_display_disconnect(d);
    return float(found.mhz) / 1000;
}
namespace {
struct Lights {   // a connection of its own too, kept: the desktop says when the brightness was changed
    struct Output { Lights* all; uint32_t name; wl_output* output = nullptr; wp_color_management_output_v1* colours = nullptr; wp_image_description_v1* image = nullptr; DisplayLight light, next; };
    wl_display* d = nullptr; wl_registry* registry = nullptr; wp_color_manager_v1* manager = nullptr; std::vector<std::unique_ptr<Output>> outputs;
    static void ask(Output& o) {
        if (o.image) wp_image_description_v1_destroy(o.image);
        o.image = wp_color_management_output_v1_get_image_description(o.colours);
        static const wp_image_description_v1_listener il = [] {
            wp_image_description_v1_listener l{};
            l.failed = [](void*, wp_image_description_v1*, uint32_t, const char*) {};
            l.ready = [](void* u, wp_image_description_v1* i, uint32_t) {
                static const wp_image_description_info_v1_listener nl = [] {
                    using Info = wp_image_description_info_v1; wp_image_description_info_v1_listener n{};
                    n.done = [](void* u2, Info* f) { auto& o2 = *static_cast<Output*>(u2); o2.light = o2.next; wp_image_description_info_v1_destroy(f); };
                    n.icc_file = [](void*, Info*, int32_t fd, uint32_t) { close(fd); };
                    n.primaries = n.target_primaries = [](void*, Info*, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t) {};
                    n.primaries_named = n.tf_power = n.tf_named = n.target_max_cll = n.target_max_fall = [](void*, Info*, uint32_t) {};
                    n.luminances = [](void* u2, Info*, uint32_t, uint32_t, uint32_t white) { static_cast<Output*>(u2)->next.white = float(white); };
                    n.target_luminance = [](void* u2, Info*, uint32_t, uint32_t peak) { static_cast<Output*>(u2)->next.peak = float(peak); };
                    return n; }();
                static_cast<Output*>(u)->next = {};
                wp_image_description_info_v1_add_listener(wp_image_description_v1_get_information(i), &nl, u);
            };
            return l; }();
        wp_image_description_v1_add_listener(o.image, &il, &o);
    }
    void watch(Output& o) {
        if (!manager || o.colours) return;
        o.colours = wp_color_manager_v1_get_output(manager, o.output);
        static const wp_color_management_output_v1_listener cl = {[](void* u, wp_color_management_output_v1*) { ask(*static_cast<Output*>(u)); }};
        wp_color_management_output_v1_add_listener(o.colours, &cl, &o); ask(o);
    }
    Lights() {
        if (std::getenv("WAYLAND_SOCKET") || !(d = wl_display_connect(nullptr))) return;
        static const wl_registry_listener rl = {
            [](void* u, wl_registry* r, uint32_t name, const char* i, uint32_t) {
                auto& s = *static_cast<Lights*>(u);
                if (!std::strcmp(i, wp_color_manager_v1_interface.name)) {
                    s.manager = static_cast<wp_color_manager_v1*>(wl_registry_bind(r, name, &wp_color_manager_v1_interface, 1));
                    static const wp_color_manager_v1_listener ml = {[](void*, wp_color_manager_v1*, uint32_t) {}, [](void*, wp_color_manager_v1*, uint32_t) {}, [](void*, wp_color_manager_v1*, uint32_t) {},
                                                                    [](void*, wp_color_manager_v1*, uint32_t) {}, [](void*, wp_color_manager_v1*) {}};
                    wp_color_manager_v1_add_listener(s.manager, &ml, u);
                    for (auto& o : s.outputs) s.watch(*o);
                } else if (!std::strcmp(i, wl_output_interface.name)) {
                    s.outputs.push_back(std::make_unique<Output>(Output{&s, name})); Output& o = *s.outputs.back();
                    o.output = static_cast<wl_output*>(wl_registry_bind(r, name, &wl_output_interface, 1));   // version 1: only geometry and modes, which nobody listens to
                    s.watch(o);
                }
            },
            [](void* u, wl_registry*, uint32_t name) {
                auto& all = static_cast<Lights*>(u)->outputs;
                for (size_t n = 0; n < all.size(); ++n) if (all[n]->name == name) {
                    Output& o = *all[n]; o.light = {};   // kept, unplugged: an answer may still be on its way to it
                }
            }};
        registry = wl_display_get_registry(d); wl_registry_add_listener(registry, &rl, this);
        for (int n = 0; n < 4; ++n) wl_display_roundtrip(d);   // the displays, their descriptions, what is in them
    }
    DisplayLight now() {
        DisplayLight best;
        if (!d || wl_display_get_error(d)) return best;
        if (wl_display_prepare_read(d) == 0) {
            wl_display_flush(d);
            pollfd p{wl_display_get_fd(d), POLLIN, 0};
            if (::poll(&p, 1, 0) > 0) wl_display_read_events(d); else wl_display_cancel_read(d);
        }
        wl_display_dispatch_pending(d); wl_display_flush(d);
        for (const auto& o : outputs) if (o->light.white > 0 && o->light.peak > best.peak) best = o->light;
        return best;
    }
};
}  // namespace
DisplayLight display_light() {
    static std::mutex lock; std::lock_guard g(lock);
    static Lights* const lights = new Lights;   // never closed: a game may still draw while it exits
    return lights->now();
}
Input& input() { static Input i; return i; }
}  // namespace amdnr
