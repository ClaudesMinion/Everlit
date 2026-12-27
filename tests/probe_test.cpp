// probe_test: a game stand-in whose depth and motion are known, for the game data probe (src/layer/probe.cpp; probe_check.py judges).
//   probe_test [--size W H] [--frames N] [--depth d32|d32s8|d16|r32] [--linear] [--via barrier|barrier2|pass|dynamic] [--motion uv|half|pixels] [--flip 0..3]
//              [--clear] [--still] [--no-real] [--drop FRAME] [--churn] [--half] [--shot FRAME FILE] [--caps A,B,C: the run in equal parts, each held to its frame rate]
// A camera slides and turns over a floor with boxes. Beside the real depth and motion there are images that are neither: the picture's
// brightness, noise, vectors at random, one flat value. --clear: the depth is cleared before present. --no-real: only the wrong ones.
// --drop: from that frame on the real ones hold noise. --churn: an image made and destroyed every frame. --many N: one more of each kind every frame until there are N, drawn once and then left lying about. --half: depth and motion at half size.
// --back FRAME: with --drop, real again from there. --doubt A B: between these half of the motion's blocks are wrong. --pause A B: the camera stands.
// --load A B: a black picture, the depth cleared, no motion. --mask: the "depth" is one flat value for each thing, its edges the picture's.
// --every N: --drop and --back again in every N frames. --away A B: depth and motion are destroyed at A and made anew at B. --menu A B: another picture, and they are not drawn. --turns: two motion images in turn.
// --over A B: that picture over a scene that is still drawn, best with --pause A B: a map or a menu.
// --speed X: the camera's, 1 the usual; it turns back before it is past the boxes.
// --shot: the picture as it was last presented, with everything on it, RGBA8.
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#include <algorithm>
#include <chrono>
#include <sstream>
#include <thread>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#define CK(x) do { const VkResult r_ = (x); if (r_ < 0) { std::fprintf(stderr, "%s: %d\n", #x, int(r_)); std::exit(1); } } while (0)
struct V { float x, y, z; };
static uint32_t hash(uint32_t a, uint32_t b, uint32_t c) { uint32_t h = a * 0x9E3779B1u ^ b * 0x85EBCA77u ^ c * 0xC2B2AE3Du; h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; return h ^ h >> 15; }
static float unit(uint32_t h) { return float(h >> 8) / 16777216.f; }
static float noise(float x, float y, uint32_t s) {   // smooth
    const float fx = std::floor(x), fy = std::floor(y); const int X = int(fx), Y = int(fy); float u = x - fx, v = y - fy; u = u * u * (3 - 2 * u); v = v * v * (3 - 2 * v);
    const auto h = [&](int a, int b) { return unit(hash(uint32_t(a), uint32_t(b), s)); };
    return (h(X, Y) * (1 - u) + h(X + 1, Y) * u) * (1 - v) + (h(X, Y + 1) * (1 - u) + h(X + 1, Y + 1) * u) * v;
}
struct Box { V lo, hi; uint32_t id; };
struct Camera { V at; float yaw; };
static float g_speed = 1;   // of the camera
static Camera camera(int f, bool still) { const float t = still ? 0.f : float(f) * g_speed; return {{1.5f * std::sin(t * 0.021f), 1.7f, 18 - std::fabs(18 - std::fmod(t * 0.03f, 36.f))}, 0.12f * std::sin(t * 0.017f)}; }
static uint16_t half(float f) { uint32_t x; std::memcpy(&x, &f, 4); const int e = int(x >> 23 & 255) - 112; if (e <= 0) return uint16_t(x >> 16 & 0x8000); return uint16_t((x >> 16 & 0x8000) | uint32_t(e) << 10 | (x >> 13 & 1023)); }

int main(int argc, char** argv) {
    uint32_t W = 1280, H = 800; int frames = 200, shot = 0, flip = 0, drop = 1 << 30, back = 1 << 30, doubt[2] = {}, pause[2] = {}, load[2] = {}, menu[2] = {}, over[2] = {}, away[2] = {}, every = 0, many = 0; bool turns = false; bool clear = false, still = false, real = true, linear = false, churn = false, small = false, mask = false; std::vector<double> caps; auto next = std::chrono::steady_clock::now(); std::string shot_to, depth = "d32", via = "barrier", motion = "uv";
    for (int i = 1; i < argc; ++i) { const std::string a = argv[i];
        if (a == "--size") { W = uint32_t(atoi(argv[++i])); H = uint32_t(atoi(argv[++i])); } else if (a == "--frames") frames = atoi(argv[++i]); else if (a == "--depth") depth = argv[++i]; else if (a == "--via") via = argv[++i]; else if (a == "--motion") motion = argv[++i];
        else if (a == "--shot") { shot = atoi(argv[++i]); shot_to = argv[++i]; } else if (a == "--flip") flip = atoi(argv[++i]); else if (a == "--drop") drop = atoi(argv[++i]); else if (a == "--back") back = atoi(argv[++i]); else if (a == "--mask") mask = true; else if (a == "--turns") turns = true; else if (a == "--every") every = atoi(argv[++i]); else if (a == "--many") many = atoi(argv[++i]); else if (a == "--menu" || a == "--away" || a == "--over") { int* const to = a == "--menu" ? menu : a == "--over" ? over : away; to[0] = atoi(argv[++i]); to[1] = atoi(argv[++i]); } else if (a == "--speed") g_speed = float(atof(argv[++i])); else if (a == "--doubt" || a == "--pause" || a == "--load") { int* const to = a == "--doubt" ? doubt : a == "--pause" ? pause : load; to[0] = atoi(argv[++i]); to[1] = atoi(argv[++i]); } else if (a == "--clear") clear = true; else if (a == "--still") still = true; else if (a == "--no-real") real = false; else if (a == "--linear") linear = true; else if (a == "--churn") churn = true; else if (a == "--caps") { std::stringstream l(argv[++i]); for (std::string t; std::getline(l, t, ',');) caps.push_back(atof(t.c_str())); } else if (a == "--half") small = true; else return 2; }
    const uint32_t dw = small ? W / 2 : W, dh = small ? H / 2 : H;
    if (!glfwInit()) return 77;
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API); glfwWindowHint(GLFW_DECORATED, 0); glfwWindowHint(GLFW_SCALE_FRAMEBUFFER, 0);
    GLFWwindow* win = glfwCreateWindow(int(W), int(H), "everlit probe test", nullptr, nullptr);
    uint32_t n = 0; const char** ie = glfwGetRequiredInstanceExtensions(&n); VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO}; ai.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ici.pApplicationInfo = &ai; ici.enabledExtensionCount = n; ici.ppEnabledExtensionNames = ie; VkInstance inst; CK(vkCreateInstance(&ici, nullptr, &inst));
    VkSurfaceKHR surf; CK(glfwCreateWindowSurface(inst, win, nullptr, &surf)); n = 1; VkPhysicalDevice phys; CK(vkEnumeratePhysicalDevices(inst, &n, &phys));
    float pr = 1; VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qi.queueCount = 1; qi.pQueuePriorities = &pr; VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES}; f13.synchronization2 = f13.dynamicRendering = VK_TRUE;
    const char* de[] = {"VK_KHR_swapchain"}; VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f13}; di.queueCreateInfoCount = 1; di.pQueueCreateInfos = &qi; di.enabledExtensionCount = 1; di.ppEnabledExtensionNames = de;
    VkDevice dev; CK(vkCreateDevice(phys, &di, nullptr, &dev)); VkQueue q; vkGetDeviceQueue(dev, 0, 0, &q);
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    const auto memory = [&](VkMemoryRequirements r, VkMemoryPropertyFlags w) { VkMemoryAllocateInfo m{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; m.allocationSize = r.size; for (uint32_t k = mp.memoryTypeCount; k-- > 0;) if ((r.memoryTypeBits >> k & 1) && (mp.memoryTypes[k].propertyFlags & w) == w) m.memoryTypeIndex = k; VkDeviceMemory o; CK(vkAllocateMemory(dev, &m, nullptr, &o)); return o; };
    struct Image { VkImage image; VkDeviceMemory mem; VkImageView view; VkFormat format; uint32_t w, h, bytes; bool deep; VkImageLayout at = VK_IMAGE_LAYOUT_UNDEFINED; VkDeviceSize offset = 0; };
    const auto make = [&](VkFormat f, uint32_t w, uint32_t h, uint32_t bytes, bool deep) { Image o{}; o.format = f; o.w = w; o.h = h; o.bytes = bytes; o.deep = deep;
        VkImageCreateInfo c{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; c.imageType = VK_IMAGE_TYPE_2D; c.format = f; c.extent = {w, h, 1}; c.mipLevels = c.arrayLayers = 1; c.samples = VK_SAMPLE_COUNT_1_BIT;
        c.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | (deep ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT); CK(vkCreateImage(dev, &c, nullptr, &o.image));   // not SAMPLED: the layer adds it
        VkMemoryRequirements r; vkGetImageMemoryRequirements(dev, o.image, &r); o.mem = memory(r, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT); CK(vkBindImageMemory(dev, o.image, o.mem, 0));
        VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; v.image = o.image; v.viewType = VK_IMAGE_VIEW_TYPE_2D; v.format = f; v.subresourceRange = {VkImageAspectFlags(deep ? VK_IMAGE_ASPECT_DEPTH_BIT | (f == VK_FORMAT_D32_SFLOAT_S8_UINT ? VK_IMAGE_ASPECT_STENCIL_BIT : 0) : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1}; CK(vkCreateImageView(dev, &v, nullptr, &o.view)); return o; };
    const VkFormat df = depth == "d32" ? VK_FORMAT_D32_SFLOAT : depth == "d32s8" ? VK_FORMAT_D32_SFLOAT_S8_UINT : depth == "d16" ? VK_FORMAT_D16_UNORM : VK_FORMAT_R32_SFLOAT; const uint32_t db = df == VK_FORMAT_D16_UNORM ? 2 : 4;
    enum { kDepth, kMotion, kLuma, kNoise, kRandom, kFlat, kCount };
    std::vector<Image> im; im.push_back(make(df, dw, dh, db, depth != "r32")); im.push_back(make(VK_FORMAT_R16G16_SFLOAT, dw, dh, 4, false)); im.push_back(make(VK_FORMAT_R16_SFLOAT, W, H, 2, false)); im.push_back(make(VK_FORMAT_R16_UNORM, W, H, 2, false)); im.push_back(make(VK_FORMAT_R32G32_SFLOAT, W, H, 8, false)); im.push_back(make(VK_FORMAT_R16G16_SNORM, W, H, 4, false));
    VkDeviceSize total = VkDeviceSize(W) * H * 4; for (Image& i : im) { i.offset = total; total += VkDeviceSize(i.w) * i.h * i.bytes; total = (total + 15) & ~VkDeviceSize(15); }
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = total; bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT; VkBuffer buf; CK(vkCreateBuffer(dev, &bi, nullptr, &buf)); VkMemoryRequirements br; vkGetBufferMemoryRequirements(dev, buf, &br);
    const VkDeviceMemory bm = memory(br, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT); CK(vkBindBufferMemory(dev, buf, bm, 0)); uint8_t* map; CK(vkMapMemory(dev, bm, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&map)));
    VkSwapchainCreateInfoKHR sc{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR}; sc.surface = surf; sc.minImageCount = 4; sc.imageFormat = VK_FORMAT_B8G8R8A8_UNORM; sc.imageExtent = {W, H}; sc.imageArrayLayers = 1; sc.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT; sc.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR; sc.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR; sc.presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR; sc.clipped = 1;
    VkSwapchainKHR swap; CK(vkCreateSwapchainKHR(dev, &sc, nullptr, &swap)); vkGetSwapchainImagesKHR(dev, swap, &n, nullptr); std::vector<VkImage> si(n); vkGetSwapchainImagesKHR(dev, swap, &n, si.data());
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; VkCommandPool pool; CK(vkCreateCommandPool(dev, &pi, nullptr, &pool));
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ca.commandPool = pool; ca.commandBufferCount = 1; VkCommandBuffer cmd; CK(vkAllocateCommandBuffers(dev, &ca, &cmd));
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; VkFence fence; vkCreateFence(dev, &fi, nullptr, &fence); VkSemaphoreCreateInfo se{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; std::vector<VkSemaphore> done(si.size()); for (auto& s : done) vkCreateSemaphore(dev, &se, nullptr, &s);
    // the real depth's last use as a render pass or as dynamic rendering
    VkRenderPass pass = VK_NULL_HANDLE; VkFramebuffer fb = VK_NULL_HANDLE;
    if (im[kDepth].deep && via == "pass") {
        VkAttachmentDescription a{}; a.format = df; a.samples = VK_SAMPLE_COUNT_1_BIT; a.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; a.storeOp = VK_ATTACHMENT_STORE_OP_STORE; a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD; a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE; a.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL; a.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        const VkAttachmentReference r{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}; VkSubpassDescription s{}; s.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; s.pDepthStencilAttachment = &r;
        VkRenderPassCreateInfo c{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO}; c.attachmentCount = 1; c.pAttachments = &a; c.subpassCount = 1; c.pSubpasses = &s; CK(vkCreateRenderPass(dev, &c, nullptr, &pass));
        VkFramebufferCreateInfo f{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO}; f.renderPass = pass; f.attachmentCount = 1; f.pAttachments = &im[kDepth].view; f.width = dw; f.height = dh; f.layers = 1; CK(vkCreateFramebuffer(dev, &f, nullptr, &fb));
    }
    const VkAccessFlags any = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    const auto bar = [&](VkImage i, VkImageAspectFlags asp, VkImageLayout a, VkImageLayout b, bool two) {
        if (two) { VkImageMemoryBarrier2 m{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2}; m.srcStageMask = m.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT; m.srcAccessMask = m.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT; m.oldLayout = a; m.newLayout = b; m.image = i; m.subresourceRange = {asp, 0, 1, 0, 1}; VkDependencyInfo d{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; d.imageMemoryBarrierCount = 1; d.pImageMemoryBarriers = &m; vkCmdPipelineBarrier2(cmd, &d); return; }
        VkImageMemoryBarrier m{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; m.srcAccessMask = m.dstAccessMask = any; m.oldLayout = a; m.newLayout = b; m.srcQueueFamilyIndex = m.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; m.image = i; m.subresourceRange = {asp, 0, 1, 0, 1}; vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &m); };
    std::vector<Box> boxes; for (uint32_t i = 0; i < 60; ++i) { const float x = (unit(hash(i, 1, 7)) - 0.5f) * 26, z = 4 + float(i) * 0.9f, s = 0.4f + unit(hash(i, 2, 7)) * 1.2f, h = 0.6f + unit(hash(i, 3, 7)) * 3.5f; if (std::fabs(x) > 2) boxes.push_back({{x - s, 0, z - s}, {x + s, h, z + s}, i + 1}); }
    const float fov = 0.75f, aspect = float(W) / float(H), near = 0.1f;
    Image twin{}; if (turns) twin = make(VK_FORMAT_R16G16_SFLOAT, dw, dh, 4, false);
    const auto render = [&](int f) {
        const auto when = [&](int g) { return g < pause[0] || !pause[1] ? g : g < pause[1] ? pause[0] : g - (pause[1] - pause[0]); }; const auto in = [&](const int (&x)[2]) { return f >= x[0] && f < x[1]; }; const bool black = in(load), half_wrong = in(doubt);
        const Camera c = camera(when(f), still), l = camera(when(f - 1), still); const float cs = std::cos(c.yaw), sn = std::sin(c.yaw), lc = std::cos(l.yaw), ls = std::sin(l.yaw); const int fe = every ? f % every : f; const bool gone = (fe >= drop && fe < back) || !real;
        std::vector<const Box*> seen; for (const Box& b : boxes) { const float z0 = c.at.z; const float w = std::fmod(b.lo.z - z0 + 5400.f, 54.f); (void)w; seen.push_back(&b); }
        const uint32_t T = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u); std::vector<std::thread> t;
        for (uint32_t k = 0; k < T; ++k) t.emplace_back([&, k] { for (uint32_t y = k; y < H; y += T) for (uint32_t x = 0; x < W; ++x) {
            const float u = (float(x) + .5f) / float(W), v = (float(y) + .5f) / float(H), rx = (2 * u - 1) * fov * aspect, ry = (1 - 2 * v) * fov; const V d{rx * cs + sn, ry, cs - rx * sn};
            float best = 1e9f; uint32_t id = 0; V nrm{0, 1, 0};
            if (d.y < -1e-5f) { best = -c.at.y / d.y; if (best > 200) best = 1e9f; }
            for (const Box* b : seen) { float a = 1e-3f, e = best; int ax = 0; bool hit = true; const float o[3] = {c.at.x, c.at.y, c.at.z}, D[3] = {d.x, d.y, d.z}, lo[3] = {b->lo.x, b->lo.y, b->lo.z}, hi[3] = {b->hi.x, b->hi.y, b->hi.z};
                for (int i = 0; i < 3 && hit; ++i) { const float inv = 1 / (std::fabs(D[i]) < 1e-8f ? 1e-8f : D[i]); float p = (lo[i] - o[i]) * inv, r = (hi[i] - o[i]) * inv; if (p > r) std::swap(p, r); if (p > a) { a = p; ax = i; } e = std::min(e, r); hit = a < e; }
                if (hit && a > 2e-3f) { best = a; id = b->id; nrm = {ax == 0 ? 1.f : 0, ax == 1 ? 1.f : 0, ax == 2 ? 1.f : 0}; } }
            const size_t i = size_t(y) * W + x; const V p{c.at.x + d.x * best, c.at.y + d.y * best, c.at.z + d.z * best}; float r, g, bl, mx = 0, my = 0, z = 1e9f;
            if (best > 1e8f) { r = .45f + .2f * v; g = .6f + .15f * v; bl = .85f; const float far = 1e5f; const V w{c.at.x + d.x * far - l.at.x, c.at.y + d.y * far - l.at.y, c.at.z + d.z * far - l.at.z}; const float zz = w.x * ls + w.z * lc, xx = w.x * lc - w.z * ls; mx = (xx / zz / (fov * aspect) + 1) / 2 - u; my = (1 - w.y / zz / fov) / 2 - v; }
            else { const float a = nrm.y > 0 ? p.x : nrm.x > 0 ? p.z : p.x, b = nrm.y > 0 ? p.z : p.y; const float lod = std::min(1.f, 6 / best), tx = .5f + (noise(a * 3, b * 3, id) - .5f) * .7f + (noise(a * 14, b * 14, id + 99) - .5f) * .7f * lod; const float s = nrm.y > 0 ? 1.f : nrm.x > 0 ? .55f : .75f;
                r = tx * s * (.35f + .6f * unit(hash(id, 5, 1))); g = tx * s * (.35f + .6f * unit(hash(id, 6, 1))); bl = tx * s * (.35f + .6f * unit(hash(id, 7, 1))); z = best;
                const V w{p.x - l.at.x, p.y - l.at.y, p.z - l.at.z}; const float zz = w.x * ls + w.z * lc, xx = w.x * lc - w.z * ls; mx = (xx / zz / (fov * aspect) + 1) / 2 - u; my = (1 - w.y / zz / fov) / 2 - v; }
            if ((f >= menu[0] && f < menu[1]) || (f >= over[0] && f < over[1])) { r = g = bl = .2f + .6f * float((x / 40 + y / 25) & 1); } if (black) r = g = bl = 0;
            uint8_t* o = map + 4 * i; o[0] = uint8_t(255 * std::clamp(bl, 0.f, 1.f)); o[1] = uint8_t(255 * std::clamp(g, 0.f, 1.f)); o[2] = uint8_t(255 * std::clamp(r, 0.f, 1.f)); o[3] = 255;
            const uint32_t h = hash(x, y, uint32_t(f)); const uint16_t lum = half(.2126f * r + .7152f * g + .0722f * bl), ns = uint16_t(h);
            std::memcpy(map + im[kLuma].offset + 2 * i, &lum, 2); std::memcpy(map + im[kNoise].offset + 2 * i, &ns, 2); const float rd[2] = {(unit(h) - .5f) * .02f, (unit(h * 31) - .5f) * .02f}; std::memcpy(map + im[kRandom].offset + 8 * i, rd, 8); const int16_t fl[2] = {1200, -700}; std::memcpy(map + im[kFlat].offset + 4 * i, fl, 4);
            if (small && ((x | y) & 1)) continue;
            const size_t j = small ? size_t(y / 2) * dw + x / 2 : i; float dv = linear ? std::min(z, 1000.f) : z > 1e8f ? 0.f : near / z; if (gone) dv = unit(h); else if (mask) dv = float(id) / 64.f; else if (black) dv = 0;
            if (db == 2) { const uint16_t d16 = uint16_t(std::lround(65535 * std::clamp(dv, 0.f, 1.f))); std::memcpy(map + im[kDepth].offset + 2 * j, &d16, 2); } else std::memcpy(map + im[kDepth].offset + 4 * j, &dv, 4);
            float vx = mx * (flip & 1 ? -1.f : 1.f), vy = my * (flip & 2 ? -1.f : 1.f); if (motion == "half") { vx *= 2; vy *= 2; } else if (motion == "pixels") { vx *= float(dw); vy *= float(dh); } if (gone || (half_wrong && hash(x / 24, y / 24, 5) % 100 < 52)) { vx = rd[0]; vy = rd[1]; } else if (black) vx = vy = 0;
            const uint16_t hv[2] = {half(vx), half(vy)}; std::memcpy(map + im[kMotion].offset + 4 * j, hv, 4);
        } });
        for (auto& x : t) x.join();
    };
    VkCommandBufferBeginInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    std::vector<Image> idle;
    for (int f = 1; f <= frames && !glfwWindowShouldClose(win); ++f) {
        if (!caps.empty()) { const auto now = std::chrono::steady_clock::now(); next = std::max(next, now - std::chrono::milliseconds(50)) + std::chrono::nanoseconds(int64_t(1e9 / caps[size_t(f - 1) * caps.size() / size_t(frames)])); std::this_thread::sleep_until(next); }
        glfwPollEvents(); render(f);
        uint32_t i; CK(vkAcquireNextImageKHR(dev, swap, UINT64_MAX, VK_NULL_HANDLE, fence, &i)); vkWaitForFences(dev, 1, &fence, 1, UINT64_MAX); vkResetFences(dev, 1, &fence);
        if (f == shot) {   // the image's last picture is still in it
            CK(vkBeginCommandBuffer(cmd, &cb)); bar(si[i], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, false);
            VkBufferImageCopy c{}; c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; c.imageExtent = {W, H, 1}; vkCmdCopyImageToBuffer(cmd, si[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &c);
            bar(si[i], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, false); CK(vkEndCommandBuffer(cmd));
            VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO}; s.commandBufferCount = 1; s.pCommandBuffers = &cmd; CK(vkQueueSubmit(q, 1, &s, fence)); vkWaitForFences(dev, 1, &fence, 1, UINT64_MAX); vkResetFences(dev, 1, &fence);
            if (FILE* o = std::fopen(shot_to.c_str(), "wb")) { for (size_t k = 0; k < size_t(W) * H; ++k) { const uint8_t px[4] = {map[4 * k + 2], map[4 * k + 1], map[4 * k], 255}; std::fwrite(px, 1, 4, o); } std::fclose(o); }
            render(f);
        }
        const bool absent = f >= away[0] && f < away[1], covered = f >= menu[0] && f < menu[1];
        if (away[1] && f == away[0]) { vkDeviceWaitIdle(dev); for (const int k : {kDepth, kMotion}) { vkDestroyImageView(dev, im[size_t(k)].view, nullptr); vkDestroyImage(dev, im[size_t(k)].image, nullptr); vkFreeMemory(dev, im[size_t(k)].mem, nullptr); } }
        if (away[1] && f == away[1]) for (const int k : {kDepth, kMotion}) { Image& o = im[size_t(k)]; const VkDeviceSize at = o.offset; o = make(o.format, o.w, o.h, o.bytes, o.deep); o.offset = at; }
        Image extra{}; if (churn) extra = make(VK_FORMAT_R16_SFLOAT, W, H, 2, false);
        CK(vkBeginCommandBuffer(cmd, &cb));
        const auto up = [&](Image& m) { VkBufferImageCopy c{}; c.bufferOffset = m.offset; c.imageSubresource = {VkImageAspectFlags(m.deep ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 0, 1}; c.imageExtent = {m.w, m.h, 1}; const VkImageAspectFlags asp = c.imageSubresource.aspectMask | (m.format == VK_FORMAT_D32_SFLOAT_S8_UINT ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
            bar(m.image, asp, m.at, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, via == "barrier2"); vkCmdCopyBufferToImage(cmd, buf, m.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
            VkImageLayout end = m.deep ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; bar(m.image, asp, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, end, via == "barrier2");
            if (m.deep && pass) { VkClearValue z{}; VkRenderPassBeginInfo b{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO}; b.renderPass = pass; b.framebuffer = fb; b.renderArea.extent = {m.w, m.h}; b.clearValueCount = 1; b.pClearValues = &z; vkCmdBeginRenderPass(cmd, &b, VK_SUBPASS_CONTENTS_INLINE); vkCmdEndRenderPass(cmd); end = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL; }
            else if (m.deep && (via == "dynamic" || clear)) { VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; a.imageView = m.view; a.imageLayout = end; a.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; a.storeOp = VK_ATTACHMENT_STORE_OP_STORE; VkRenderingInfo r{VK_STRUCTURE_TYPE_RENDERING_INFO}; r.renderArea.extent = {m.w, m.h}; r.layerCount = 1; r.pDepthAttachment = &a; vkCmdBeginRendering(cmd, &r); vkCmdEndRendering(cmd); }
            m.at = end; };
        if (!covered) for (size_t k = 0; k < im.size(); ++k) { if (absent && k <= kMotion) continue; if (turns && k == kMotion && f % 2) { twin.offset = im[k].offset; up(twin); } else up(im[k]); }
        if (churn) { extra.offset = im[kLuma].offset; up(extra); }
        if (f >= 5 && int(idle.size()) < 2 * many) { idle.push_back(make(VK_FORMAT_R16_SFLOAT, W, H, 2, false)); idle.back().offset = im[kLuma].offset; up(idle.back()); idle.push_back(make(VK_FORMAT_R16G16_SFLOAT, W, H, 4, false)); idle.back().offset = im[kFlat].offset; up(idle.back()); }
        VkBufferImageCopy c{}; c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; c.imageExtent = {W, H, 1}; bar(si[i], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, false); vkCmdCopyBufferToImage(cmd, buf, si[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c); bar(si[i], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, false);
        CK(vkEndCommandBuffer(cmd)); VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO}; s.commandBufferCount = 1; s.pCommandBuffers = &cmd; s.signalSemaphoreCount = 1; s.pSignalSemaphores = &done[i]; CK(vkQueueSubmit(q, 1, &s, fence));
        VkPresentInfoKHR p{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR}; p.waitSemaphoreCount = 1; p.pWaitSemaphores = &done[i]; p.swapchainCount = 1; p.pSwapchains = &swap; p.pImageIndices = &i; CK(vkQueuePresentKHR(q, &p));
        vkWaitForFences(dev, 1, &fence, 1, UINT64_MAX); vkResetFences(dev, 1, &fence);
        if (churn) { vkDestroyImageView(dev, extra.view, nullptr); vkDestroyImage(dev, extra.image, nullptr); vkFreeMemory(dev, extra.mem, nullptr); }   // the game is done with it, whoever else reads it
    }
    vkDeviceWaitIdle(dev); if (fb) vkDestroyFramebuffer(dev, fb, nullptr); if (pass) vkDestroyRenderPass(dev, pass, nullptr);
    if (turns) im.push_back(twin);
    im.insert(im.end(), idle.begin(), idle.end());
    for (Image& m : im) { vkDestroyImageView(dev, m.view, nullptr); vkDestroyImage(dev, m.image, nullptr); vkFreeMemory(dev, m.mem, nullptr); }
    vkDestroySwapchainKHR(dev, swap, nullptr); vkDestroyBuffer(dev, buf, nullptr); vkFreeMemory(dev, bm, nullptr); for (auto s : done) vkDestroySemaphore(dev, s, nullptr); vkDestroyFence(dev, fence, nullptr); vkDestroyCommandPool(dev, pool, nullptr);
    vkDestroyDevice(dev, nullptr); vkDestroySurfaceKHR(inst, surf, nullptr); vkDestroyInstance(inst, nullptr); glfwDestroyWindow(win); glfwTerminate();
    return 0;
}
