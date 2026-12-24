// expand_test: Auto HDR's colours. Draws known sRGB values through Expand and compares the light that comes out, in nits.
//   expand_test [W H]   also times the pass at that size
#include "../src/layer/expand.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#define CK(x) do { if (const VkResult r_ = (x); r_ < 0) { std::fprintf(stderr, "%s: %d\n", #x, int(r_)); return 1; } } while (0)
static double lin(double c) { return c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4); }
static double pq_dec(double v) { const double p = std::pow(v, 32. / 2523); return 10000 * std::pow(std::max(p - 3424. / 4096, 0.) / (2413. / 128 - 2392. / 128 * p), 16384. / 2610); }
int main(int argc, char** argv) {
    const uint32_t W = argc > 2 ? uint32_t(atoi(argv[1])) : 256, H = argc > 2 ? uint32_t(atoi(argv[2])) : 16;
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ii.pApplicationInfo = &app; VkInstance inst; CK(vkCreateInstance(&ii, nullptr, &inst));
    uint32_t n = 1; VkPhysicalDevice ph; CK(vkEnumeratePhysicalDevices(inst, &n, &ph)); if (!n) return 77;
    float pr = 1; VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qi.queueCount = 1; qi.pQueuePriorities = &pr;
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES}; f13.dynamicRendering = 1;
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f13}; di.queueCreateInfoCount = 1; di.pQueueCreateInfos = &qi;
    VkDevice d; CK(vkCreateDevice(ph, &di, nullptr, &d)); VkQueue q; vkGetDeviceQueue(d, 0, 0, &q);
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(ph, &mp); VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(ph, &pp);
    const auto type = [&](uint32_t bits, VkMemoryPropertyFlags w) { for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) if ((bits >> i & 1) && (mp.memoryTypes[i].propertyFlags & w) == w) return i; return 0u; };
    VkBuffer b; VkDeviceMemory bm; uint8_t* map; const VkDeviceSize size = VkDeviceSize(W) * H * 4;
    { VkBufferCreateInfo c{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; c.size = size; c.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT; CK(vkCreateBuffer(d, &c, nullptr, &b));
      VkMemoryRequirements r; vkGetBufferMemoryRequirements(d, b, &r); VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; a.allocationSize = r.size; a.memoryTypeIndex = type(r.memoryTypeBits, 6);
      CK(vkAllocateMemory(d, &a, nullptr, &bm)); vkBindBufferMemory(d, b, bm, 0); vkMapMemory(d, bm, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&map)); }
    VkImage out; VkDeviceMemory om; VkImageView ov;
    { VkImageCreateInfo c{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; c.imageType = VK_IMAGE_TYPE_2D; c.format = amdnr::Expand::kFormat; c.extent = {W, H, 1}; c.mipLevels = c.arrayLayers = 1; c.samples = VK_SAMPLE_COUNT_1_BIT;
      c.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT; CK(vkCreateImage(d, &c, nullptr, &out));
      VkMemoryRequirements r; vkGetImageMemoryRequirements(d, out, &r); VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; a.allocationSize = r.size; a.memoryTypeIndex = type(r.memoryTypeBits, 1);
      CK(vkAllocateMemory(d, &a, nullptr, &om)); vkBindImageMemory(d, out, om, 0);
      VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; v.image = out; v.viewType = VK_IMAGE_VIEW_TYPE_2D; v.format = c.format; v.subresourceRange = {1, 0, 1, 0, 1}; CK(vkCreateImageView(d, &v, nullptr, &ov)); }
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; VkCommandPool pool; CK(vkCreateCommandPool(d, &pi, nullptr, &pool));
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ca.commandPool = pool; ca.commandBufferCount = 1; VkCommandBuffer c; CK(vkAllocateCommandBuffers(d, &ca, &c));
    VkQueryPoolCreateInfo qp{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO}; qp.queryType = VK_QUERY_TYPE_TIMESTAMP; qp.queryCount = 2; VkQueryPool ts; CK(vkCreateQueryPool(d, &qp, nullptr, &ts));
    const auto bar = [&](VkImage i, VkImageLayout x, VkImageLayout y) { VkImageMemoryBarrier m{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; m.srcAccessMask = m.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; m.oldLayout = x; m.newLayout = y;
        m.srcQueueFamilyIndex = m.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; m.image = i; m.subresourceRange = {1, 0, 1, 0, 1}; vkCmdPipelineBarrier(c, 65536, 65536, 0, 0, nullptr, 0, nullptr, 1, &m); };
    amdnr::Expand e; if (!e.prepare(d, vkGetDeviceProcAddr)) { std::fprintf(stderr, "no pipeline\n"); return 1; }
    const double paper = 203, peak = 600, knee = 0.6; int bad = 0; double worst = 0, best_ms = 1e9;
    // column x: grey x, then pure red, green and blue at x, four rows each
    const auto colour = [&](uint32_t x, uint32_t y, int k) { const int v = int(x * 255 / (W - 1)), row = int(y / 4) % 4; return !row || k == row - 1 ? v : 0; };
    for (const VkFormat f : {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB}) {
        const bool bgr = f == VK_FORMAT_B8G8R8A8_UNORM || f == VK_FORMAT_B8G8R8A8_SRGB;
        VkSwapchainCreateInfoKHR sc{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR}; sc.imageFormat = f; sc.imageExtent = {W, H}; sc.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        amdnr::Expand::Pictures p; if (!e.make(p, 1, sc, nullptr, mp)) { std::fprintf(stderr, "no picture\n"); return 1; }
        for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) for (int k = 0; k < 4; ++k) map[4 * (y * W + x) + uint32_t(bgr && k < 3 ? 2 - k : k)] = k == 3 ? 255 : uint8_t(colour(x, y, k));
        VkBufferImageCopy bc{}; bc.imageSubresource = {1, 0, 0, 1}; bc.imageExtent = {W, H, 1};
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; const auto run = [&] { vkEndCommandBuffer(c); VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO}; s.commandBufferCount = 1; s.pCommandBuffers = &c; const VkResult r = vkQueueSubmit(q, 1, &s, VK_NULL_HANDLE); vkQueueWaitIdle(q); return r; };
        vkBeginCommandBuffer(c, &bi); bar(p.all[0].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL); vkCmdCopyBufferToImage(c, b, p.all[0].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bc);
        bar(p.all[0].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); CK(run());
        for (int i = 0; i < (argc > 2 ? 60 : 1); ++i) {
            vkBeginCommandBuffer(c, &bi); vkCmdResetQueryPool(c, ts, 0, 2); bar(out, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            vkCmdWriteTimestamp(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, ts, 0);
            e.record(c, p.all[0], ov, {W, H}, float(paper), float(peak), !amdnr::Expand::srgb(f));
            vkCmdWriteTimestamp(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, ts, 1);
            bar(out, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); vkCmdCopyImageToBuffer(c, out, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b, 1, &bc); CK(run());
            uint64_t t[2]; vkGetQueryPoolResults(d, ts, 0, 2, sizeof t, t, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT); best_ms = std::min(best_ms, double(t[1] - t[0]) * pp.limits.timestampPeriod / 1e6);
        }
        for (uint32_t y = 0; y < std::min(H, 16u); ++y) for (uint32_t x = 0; x < W; ++x) {
            uint32_t v; std::memcpy(&v, map + 4 * (y * W + x), 4); double l[3], m = 0;
            for (int k = 0; k < 3; ++k) { l[k] = lin(colour(x, y, k) / 255.); m = std::max(m, l[k]); }
            const double t = std::clamp((m - knee) / (1 - knee), 0., 1.), g = paper * (1 + (peak / paper - 1) * t * t * t);
            const double w[3] = {g * (.6274039 * l[0] + .329283 * l[1] + .0433131 * l[2]), g * (.0690973 * l[0] + .9195404 * l[1] + .0113623 * l[2]), g * (.0163914 * l[0] + .0880133 * l[1] + .8955953 * l[2])};
            for (int k = 0; k < 3; ++k) { const double got = pq_dec((v >> 10 * k & 1023) / 1023.); if (w[k] < 1) { bad += std::abs(got - w[k]) > .05; continue; } const double off = std::abs(got / w[k] - 1); worst = std::max(worst, off); bad += off > .02; }
        }
        if (argc < 3) { uint32_t v; std::memcpy(&v, map + 4 * 128, 4); const double grey = pq_dec((v >> 10 & 1023) / 1023.); std::memcpy(&v, map + 4 * 255, 4); std::printf("format %d: half grey %.1f nits, white %.1f nits\n", int(f), grey, pq_dec((v >> 10 & 1023) / 1023.)); }
        e.free(p);
    }
    std::printf("%s: %d values off, worst %.2f %%", bad ? "FAIL" : "ok", bad, worst * 100); if (argc > 2) std::printf(", %.3f ms at %ux%u", best_ms, W, H); std::printf("\n");
    e.shutdown(); vkDestroyQueryPool(d, ts, nullptr); vkDestroyCommandPool(d, pool, nullptr); vkDestroyImageView(d, ov, nullptr); vkDestroyImage(d, out, nullptr); vkFreeMemory(d, om, nullptr); vkDestroyBuffer(d, b, nullptr); vkFreeMemory(d, bm, nullptr); vkDestroyDevice(d, nullptr); vkDestroyInstance(inst, nullptr);
    return bad ? 1 : 0;
}
