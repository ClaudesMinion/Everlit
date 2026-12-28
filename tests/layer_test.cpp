// layer_test: a game stand-in. Shows a picture through a real swapchain and reads back what was presented.
//   layer_test <in.rgba8> <W> <H> [--space sdr|srgb|pq|scrgb] [--frames N] [--shot FRAME out.rgba8]... [--recreate FRAME] [--from sdr|pq] [--api 1.0] [--immediate] [--warm SECONDS] [--health: the shots' change is sane] [--look: holds the mouse and tells what comes in] [--stall FRAME SECONDS] [--cpu MS FROM TO] [--spikes S] [--cap FPS [--grid]]
// --spikes: that work uneven (spread S, one frame in 50 40 % longer). --cap: the game's own frame limit, from frame to frame or on a grid.
// --caps A,B,C: the run in equal parts, each held to its frame rate.
// --cpu: that much more work on the CPU in every frame from FROM up to TO.
// --from: opens in that space and goes over to --space at --recreate, as a game does that turns HDR on after its first pictures.
// Knows nothing of the layer: run it with EVERLIT=1 and the layer's manifest on the loader's path. In HDR the shot is
// tone-mapped back (paper white 203) so it can be looked at. GLFW_PLATFORM: EVERLIT_X11=1 asks for X11.
#define GLFW_INCLUDE_VULKAN
#include "health.hpp"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#define CK(x) do { const VkResult r_ = (x); if (r_ < 0) { std::fprintf(stderr, "%s: %d\n", #x, int(r_)); return 1; } } while (0)
static double pq_enc(double n) { const double p = std::pow(std::clamp(n / 10000, 0., 1.), 2610. / 16384); return std::pow((3424. / 4096 + 2413. / 128 * p) / (1 + 2392. / 128 * p), 2523. / 32); }
static double pq_dec(double v) { const double p = std::pow(v, 32. / 2523); return 10000 * std::pow(std::max(p - 3424. / 4096, 0.) / (2413. / 128 - 2392. / 128 * p), 16384. / 2610); }
static double lin(double c) { return c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4); }
static double enc(double c) { c = std::clamp(c, 0., 1.); return c <= .0031308 ? 12.92 * c : 1.055 * std::pow(c, 1 / 2.4) - .055; }
static uint16_t half(float f) { uint32_t x; std::memcpy(&x, &f, 4); const int e = int(x >> 23 & 255) - 112; if (e <= 0) return 0; return uint16_t((x >> 16 & 0x8000) | e << 10 | (x >> 13 & 1023)); }
static double unhalf(uint16_t h) { const int e = h >> 10 & 31, m = h & 1023; const double f = e ? std::ldexp(m | 1024, e - 25) : std::ldexp(m, -24); return h & 0x8000 ? -f : f; }
int main(int argc, char** argv) {
    if (argc < 4) return 2;
    const uint32_t W = atoi(argv[2]), H = atoi(argv[3]); std::string space = "sdr", from; double warm = 0, cpu = 0; int cpu_from = 0, cpu_to = 1 << 30; double cap = 0, spikes = 0; std::vector<double> caps; bool grid = false, health = false, bad = false; int frames = 120, recreate = -1; VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR; uint32_t api = VK_API_VERSION_1_3; std::map<int, std::string> shots;
    bool look = false; int stall = -1; double stall_s = 0;
    for (int i = 4; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--look") look = true; else if (a == "--stall") { stall = atoi(argv[++i]); stall_s = atof(argv[++i]); } else if (a == "--health") health = true; else if (a == "--cap") cap = atof(argv[++i]); else if (a == "--grid") grid = true; else if (a == "--caps") { std::string t; std::stringstream l(argv[++i]); while (std::getline(l, t, ',')) caps.push_back(atof(t.c_str())); } else if (a == "--spikes") spikes = atof(argv[++i]); else if (a == "--cpu") { cpu = atof(argv[++i]); cpu_from = atoi(argv[++i]); cpu_to = atoi(argv[++i]); } else if (a == "--space") space = argv[++i]; else if (a == "--from") from = argv[++i]; else if (a == "--frames") frames = atoi(argv[++i]); else if (a == "--recreate") recreate = atoi(argv[++i]);
        else if (a == "--warm") warm = atof(argv[++i]); else if (a == "--immediate") mode = VK_PRESENT_MODE_IMMEDIATE_KHR; else if (a == "--api") { ++i; api = VK_API_VERSION_1_0; } else if (a == "--shot") { const int f = atoi(argv[++i]); shots[f] = argv[++i]; }
    }
    std::ifstream file(argv[1], std::ios::binary); const std::vector<uint8_t> in((std::istreambuf_iterator<char>(file)), {}); if (in.size() != size_t(W) * H * 4) return 2;
    if (std::getenv("EVERLIT_X11")) glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11);
    if (!glfwInit()) return 77;   // no desktop
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API); glfwWindowHint(GLFW_DECORATED, 0); glfwWindowHint(GLFW_SCALE_FRAMEBUFFER, 0);
    GLFWwindow* win = glfwCreateWindow(int(W), int(H), "amdnr layer test", nullptr, nullptr);
    if (look) {   // the mouse held and read raw, as for looking round; what comes in is told
        glfwSetInputMode(win, GLFW_CURSOR, GLFW_CURSOR_DISABLED); if (glfwRawMouseMotionSupported()) glfwSetInputMode(win, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
        glfwSetKeyCallback(win, [](GLFWwindow*, int, int code, int act, int) { std::printf("game: key %d %s\n", code - 8, act == GLFW_PRESS ? "down" : act == GLFW_RELEASE ? "up" : "again"); std::fflush(stdout); });
        glfwSetMouseButtonCallback(win, [](GLFWwindow*, int b, int act, int) { std::printf("game: button %d %s\n", b, act ? "down" : "up"); std::fflush(stdout); });
        glfwSetCursorPosCallback(win, [](GLFWwindow*, double, double) { std::printf("game: moved\n"); std::fflush(stdout); });
        glfwSetWindowFocusCallback(win, [](GLFWwindow*, int f) { std::printf("game: focus %d\n", f); std::fflush(stdout); });
    }
    uint32_t n = 0; const char** ge = glfwGetRequiredInstanceExtensions(&n); std::vector<const char*> ie(ge, ge + n); if (!std::getenv("EVERLIT_TEST_PLAIN")) ie.push_back("VK_EXT_swapchain_colorspace");   // PLAIN: it doesn't ask, as Wine doesn't
    VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO}; ai.apiVersion = api;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ici.pApplicationInfo = &ai; ici.enabledExtensionCount = uint32_t(ie.size()); ici.ppEnabledExtensionNames = ie.data();
    VkInstance inst; CK(vkCreateInstance(&ici, nullptr, &inst));
    VkSurfaceKHR surf; CK(glfwCreateWindowSurface(inst, win, nullptr, &surf));
    n = 1; VkPhysicalDevice phys; CK(vkEnumeratePhysicalDevices(inst, &n, &phys));
    float pr = 1; VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qi.queueCount = 1; qi.pQueuePriorities = &pr;
    const char* de[] = {"VK_KHR_swapchain"}; VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; di.queueCreateInfoCount = 1; di.pQueueCreateInfos = &qi; di.enabledExtensionCount = 1; di.ppEnabledExtensionNames = de;
    VkDevice dev; CK(vkCreateDevice(phys, &di, nullptr, &dev)); VkQueue q; vkGetDeviceQueue(dev, 0, 0, &q);
    const bool wine = space == "wine-pq" || space == "wine-scrgb";   // as Wine's Wayland driver asks for them
    const bool pq = space == "pq" || space == "wine-pq", sc = space == "scrgb" || space == "wine-scrgb";
    VkSurfaceFormatKHR sf{pq ? VK_FORMAT_A2B10G10R10_UNORM_PACK32 : sc ? VK_FORMAT_R16G16B16A16_SFLOAT : space == "srgb" ? VK_FORMAT_B8G8R8A8_SRGB : VK_FORMAT_B8G8R8A8_UNORM,
                          wine ? VK_COLOR_SPACE_PASS_THROUGH_EXT : pq ? VK_COLOR_SPACE_HDR10_ST2084_EXT : sc ? VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT : VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    const VkSurfaceFormatKHR last = sf;
    if (from == "sdr") sf = {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}; else if (from == "pq") sf = {VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT};
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys, surf, &n, nullptr); std::vector<VkSurfaceFormatKHR> fs(n); vkGetPhysicalDeviceSurfaceFormatsKHR(phys, surf, &n, fs.data());
    bool found = false; for (auto& f : fs) found |= f.format == sf.format && f.colorSpace == sf.colorSpace;
    if (!found) { std::fprintf(stderr, "surface has no %s format\n", space.c_str()); return 77; }
    const size_t px = size_t(W) * H, bpp = sc ? 8 : 4; std::vector<uint8_t> data(px * bpp);
    for (size_t i = 0; i < px; ++i) {
        const uint8_t* s = &in[4 * i]; double l[3]; for (int k = 0; k < 3; ++k) l[k] = 203 * lin(s[k] / 255.);
        if (pq) { const double r = .6274039 * l[0] + .329283 * l[1] + .0433131 * l[2], g = .0690973 * l[0] + .9195404 * l[1] + .0113623 * l[2], b = .0163914 * l[0] + .0880133 * l[1] + .8955953 * l[2];
            const uint32_t v = uint32_t(std::lround(pq_enc(r) * 1023)) | uint32_t(std::lround(pq_enc(g) * 1023)) << 10 | uint32_t(std::lround(pq_enc(b) * 1023)) << 20 | 3u << 30; std::memcpy(&data[4 * i], &v, 4); }
        else if (sc) { uint16_t h[4] = {half(float(l[0] / 80)), half(float(l[1] / 80)), half(float(l[2] / 80)), 0x3C00}; std::memcpy(&data[8 * i], h, 8); }
        else { data[4 * i] = s[2]; data[4 * i + 1] = s[1]; data[4 * i + 2] = s[0]; data[4 * i + 3] = 255; }
    }
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    VkBuffer buf[2]; VkDeviceMemory mem[2]; void* map[2];
    for (int i = 0; i < 2; ++i) {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = data.size(); bi.usage = i ? VK_BUFFER_USAGE_TRANSFER_DST_BIT : VK_BUFFER_USAGE_TRANSFER_SRC_BIT; CK(vkCreateBuffer(dev, &bi, nullptr, &buf[i]));
        VkMemoryRequirements r; vkGetBufferMemoryRequirements(dev, buf[i], &r); VkMemoryAllocateInfo m{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; m.allocationSize = r.size;
        const VkMemoryPropertyFlags w = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | (i ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT : 0);
        for (uint32_t k = mp.memoryTypeCount; k-- > 0;) if ((r.memoryTypeBits >> k & 1) && (mp.memoryTypes[k].propertyFlags & w) == w) m.memoryTypeIndex = k;
        CK(vkAllocateMemory(dev, &m, nullptr, &mem[i])); vkBindBufferMemory(dev, buf[i], mem[i], 0); vkMapMemory(dev, mem[i], 0, VK_WHOLE_SIZE, 0, &map[i]);
    }
    std::memcpy(map[0], data.data(), data.size());
    VkSwapchainKHR swap = VK_NULL_HANDLE; std::vector<VkImage> im;
    const auto make = [&]() -> VkResult {
        VkSwapchainCreateInfoKHR c{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR}; c.surface = surf; c.minImageCount = 4; c.imageFormat = sf.format; c.imageColorSpace = sf.colorSpace; c.imageExtent = {W, H}; c.imageArrayLayers = 1;
        c.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT; c.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR; c.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        c.presentMode = mode; c.clipped = 1; c.oldSwapchain = swap; VkSwapchainKHR old = swap; const VkResult r = vkCreateSwapchainKHR(dev, &c, nullptr, &swap); if (old) vkDestroySwapchainKHR(dev, old, nullptr);
        if (r) return r; uint32_t k; vkGetSwapchainImagesKHR(dev, swap, &k, nullptr); im.resize(k); return vkGetSwapchainImagesKHR(dev, swap, &k, im.data()); };
    CK(make());
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; VkCommandPool pool; CK(vkCreateCommandPool(dev, &pi, nullptr, &pool));
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ca.commandPool = pool; ca.commandBufferCount = 1; VkCommandBuffer cmd; CK(vkAllocateCommandBuffers(dev, &ca, &cmd));
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; VkFence fence; vkCreateFence(dev, &fi, nullptr, &fence); VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; std::vector<VkSemaphore> done(8); for (auto& s : done) vkCreateSemaphore(dev, &si, nullptr, &s);
    const auto bar = [&](VkImage i, VkImageLayout a, VkImageLayout b) { VkImageMemoryBarrier m{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; m.srcAccessMask = m.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; m.oldLayout = a; m.newLayout = b;
        m.srcQueueFamilyIndex = m.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; m.image = i; m.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}; vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &m); };
    VkBufferImageCopy bc{}; bc.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; bc.imageExtent = {W, H, 1};
    const auto submit = [&](bool sem, uint32_t i) { VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO}; s.commandBufferCount = 1; s.pCommandBuffers = &cmd; if (sem) { s.signalSemaphoreCount = 1; s.pSignalSemaphores = &done[i]; }
        VkResult r = vkQueueSubmit(q, 1, &s, fence); vkWaitForFences(dev, 1, &fence, 1, UINT64_MAX); vkResetFences(dev, 1, &fence); return r; };
    VkCommandBufferBeginInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; std::map<uint32_t, std::string> want; double longest = 0; std::vector<double> times; auto t0 = std::chrono::steady_clock::now(), start = t0; int shown = 0;
    for (int f = 1; f <= frames && !glfwWindowShouldClose(win); ++f) {
        glfwPollEvents();
        if (f == stall) { std::puts("game: stands still"); std::fflush(stdout); std::this_thread::sleep_for(std::chrono::duration<double>(stall_s)); std::puts("game: goes on"); std::fflush(stdout); }
        if (cpu > 0 && warm <= 0 && (f == cpu_from || f == cpu_to)) std::fprintf(stderr, "frame %d: %s CPU work\n", f, f == cpu_from ? "more" : "less");
        if (f >= cpu_from && f < cpu_to) { double ms = cpu; if (spikes > 0) { static std::mt19937 rnd(1); static std::normal_distribution<double> n(0, 1); static std::uniform_real_distribution<double> u(0, 1); ms *= std::exp(spikes * n(rnd)) * (u(rnd) < 0.02 ? 1.4 : 1); }
            for (const auto c = std::chrono::steady_clock::now(); std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c).count() < ms;) {} }
        if (!caps.empty()) cap = caps[size_t(f - 1) * caps.size() / size_t(frames)];   // the frame rates one after another
        if (cap > 0) { using C = std::chrono::steady_clock; static auto next = C::now(); const auto step = std::chrono::duration_cast<C::duration>(std::chrono::duration<double>(1 / cap)); std::this_thread::sleep_until(next); next = grid ? std::max(next, C::now() - step) + step : C::now() + step; }
        if (f == recreate) { sf = last; vkDeviceWaitIdle(dev); want.clear(); CK(make()); }
        uint32_t i; VkResult r = vkAcquireNextImageKHR(dev, swap, UINT64_MAX, VK_NULL_HANDLE, fence, &i); if (r < 0) { std::fprintf(stderr, "acquire %d\n", r); return 1; }
        vkWaitForFences(dev, 1, &fence, 1, UINT64_MAX); vkResetFences(dev, 1, &fence);
        if (const auto w = want.find(i); w != want.end()) {   // back from the screen: what was presented is still in it
            vkBeginCommandBuffer(cmd, &cb); bar(im[i], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); vkCmdCopyImageToBuffer(cmd, im[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf[1], 1, &bc); vkEndCommandBuffer(cmd); CK(submit(false, 0));
            std::vector<uint8_t> o(px * 4, 255); const auto* m = static_cast<const uint8_t*>(map[1]);
            for (size_t p = 0; p < px; ++p) { double l[3];
                if (pq) { uint32_t v; std::memcpy(&v, m + 4 * p, 4); const double a = pq_dec((v & 1023) / 1023.), b = pq_dec((v >> 10 & 1023) / 1023.), c = pq_dec((v >> 20 & 1023) / 1023.);
                    l[0] = 1.660491 * a - .5876411 * b - .0728499 * c; l[1] = -.1245505 * a + 1.1328999 * b - .0083494 * c; l[2] = -.0181508 * a - .1005789 * b + 1.1187297 * c; }
                else if (sc) { uint16_t h[3]; std::memcpy(h, m + 8 * p, 6); for (int k = 0; k < 3; ++k) l[k] = 80 * unhalf(h[k]); }
                if (pq || sc) for (int k = 0; k < 3; ++k) o[4 * p + k] = uint8_t(std::lround(255 * enc(l[k] / 203))); else for (int k = 0; k < 3; ++k) o[4 * p + k] = m[4 * p + 2 - k]; }
            if (health) {   // the shown picture against the one handed over, in its own encoding (scRGB: white is 1); an 8-bit format cannot hold a broken value
                Health h; for (size_t p = 0; p < px; ++p) for (int k = 0; k < 3; ++k) {
                    if (sc) { uint16_t a, b; std::memcpy(&a, &data[8 * p + 2 * size_t(k)], 2); std::memcpy(&b, m + 8 * p + 2 * k, 2); h.add((b >> 10 & 31) == 31 ? 0.0f : float(unhalf(a) / 2.5375), (b >> 10 & 31) == 31 ? INFINITY : float(unhalf(b) / 2.5375)); }
                    else if (pq) { uint32_t a, b; std::memcpy(&a, &data[4 * p], 4); std::memcpy(&b, m + 4 * p, 4); h.add(float(a >> 10 * k & 1023) / 1023.0f, float(b >> 10 * k & 1023) / 1023.0f); }
                    else h.add(float(data[4 * p + size_t(k)]) / 255.0f, float(m[4 * p + size_t(k)]) / 255.0f); }
                h.print(space.c_str()); bad |= !h.good();
            }
            std::ofstream(w->second, std::ios::binary).write(reinterpret_cast<const char*>(o.data()), std::streamsize(o.size())); want.erase(w); ++shown;
        }
        vkBeginCommandBuffer(cmd, &cb); bar(im[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL); vkCmdCopyBufferToImage(cmd, buf[0], im[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bc); bar(im[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR); vkEndCommandBuffer(cmd); CK(submit(true, i));
        VkPresentInfoKHR p{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR}; p.waitSemaphoreCount = 1; p.pWaitSemaphores = &done[i]; p.swapchainCount = 1; p.pSwapchains = &swap; p.pImageIndices = &i; r = vkQueuePresentKHR(q, &p); if (r < 0) { std::fprintf(stderr, "present %d\n", r); return 1; }
        if (r == VK_SUBOPTIMAL_KHR) { std::printf("suboptimal at frame %d: new swapchain\n", f); vkDeviceWaitIdle(dev); want.clear(); CK(make()); t0 = std::chrono::steady_clock::now(); continue; }
        if (shots.count(f)) want[i] = shots[f];
        const auto t = std::chrono::steady_clock::now(); if (warm > 0) { t0 = t; if (std::chrono::duration<double>(t - start).count() < warm) f = 0; else { warm = 0; f = 0; start = t; } continue; }
        if (f > 5) { times.push_back(std::chrono::duration<double, std::milli>(t - t0).count()); longest = std::max(longest, times.back()); } t0 = t;
    }
    std::sort(times.begin(), times.end()); const auto at = [&](double q) { return times.empty() ? 0 : times[size_t(q * double(times.size() - 1))]; };
    std::printf("%s: %d frames, %.2f ms mean, 1st to 99th percentile %.2f to %.2f, %.1f ms longest, %d of %zu shots\n", space.c_str(), frames, std::chrono::duration<double, std::milli>(t0 - start).count() / frames, at(.01), at(.99), longest, shown, shots.size());
    vkDeviceWaitIdle(dev); vkDestroySwapchainKHR(dev, swap, nullptr); for (int i = 0; i < 2; ++i) { vkDestroyBuffer(dev, buf[i], nullptr); vkFreeMemory(dev, mem[i], nullptr); } for (auto s : done) vkDestroySemaphore(dev, s, nullptr); vkDestroyFence(dev, fence, nullptr); vkDestroyCommandPool(dev, pool, nullptr);
    vkDestroyDevice(dev, nullptr); vkDestroySurfaceKHR(inst, surf, nullptr); vkDestroyInstance(inst, nullptr); glfwDestroyWindow(win); glfwTerminate();
    return shown == int(shots.size()) && !bad ? 0 : 1;
}
