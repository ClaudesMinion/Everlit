// A test layer for below lsfg-vk: writes what is really presented, generated frames included. SHOWN_OUT=<folder>, SHOWN_FROM=<present>, SHOWN_N=<how many>.
// As an explicit layer (VK_INSTANCE_LAYERS=VK_LAYER_EVERLIT_shown) it is the last before the driver. One device, one swapchain at a time.
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>
namespace {
std::mutex lock; PFN_vkGetInstanceProcAddr gipa; PFN_vkGetDeviceProcAddr gdpa; VkInstance inst; VkDevice dev; VkPhysicalDevice phys;
std::map<VkQueue, uint32_t> family; VkSwapchainKHR chain; std::vector<VkImage> images; VkSwapchainCreateInfoKHR info; int count = 0;
int number(const char* n, int d) { const char* e = std::getenv(n); return e ? atoi(e) : d; }
template <class F> F fn(const char* n) { return reinterpret_cast<F>(gdpa(dev, n)); }
#define D(name) const auto name = fn<PFN_##name>(#name)

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* c, const VkAllocationCallbacks* a, VkInstance* o) {
    auto* l = static_cast<VkLayerInstanceCreateInfo*>(const_cast<void*>(c->pNext)); while (l && !(l->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && l->function == VK_LAYER_LINK_INFO)) l = static_cast<VkLayerInstanceCreateInfo*>(const_cast<void*>(l->pNext));
    gipa = l->u.pLayerInfo->pfnNextGetInstanceProcAddr; l->u.pLayerInfo = l->u.pLayerInfo->pNext;
    const VkResult r = reinterpret_cast<PFN_vkCreateInstance>(gipa(nullptr, "vkCreateInstance"))(c, a, o); inst = *o; return r;
}
VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice p, const VkDeviceCreateInfo* c, const VkAllocationCallbacks* a, VkDevice* o) {
    auto* l = static_cast<VkLayerDeviceCreateInfo*>(const_cast<void*>(c->pNext)); while (l && !(l->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && l->function == VK_LAYER_LINK_INFO)) l = static_cast<VkLayerDeviceCreateInfo*>(const_cast<void*>(l->pNext));
    const auto g = l->u.pLayerInfo->pfnNextGetInstanceProcAddr; const auto gd = l->u.pLayerInfo->pfnNextGetDeviceProcAddr; l->u.pLayerInfo = l->u.pLayerInfo->pNext;
    const VkResult r = reinterpret_cast<PFN_vkCreateDevice>(g(inst, "vkCreateDevice"))(p, c, a, o);
    bool shows = false; for (uint32_t i = 0; i < c->enabledExtensionCount; ++i) shows |= !std::strcmp(c->ppEnabledExtensionNames[i], "VK_KHR_swapchain");
    if (shows || !gdpa) { gdpa = gd; dev = *o; phys = p; }   // lsfg-vk makes a device of its own beside the game's
    return r;
}
VKAPI_ATTR void VKAPI_CALL GetDeviceQueue(VkDevice d, uint32_t f, uint32_t i, VkQueue* q) { reinterpret_cast<PFN_vkGetDeviceQueue>(gdpa(d, "vkGetDeviceQueue"))(d, f, i, q); std::lock_guard g(lock); family[*q] = f; }
VKAPI_ATTR void VKAPI_CALL GetDeviceQueue2(VkDevice d, const VkDeviceQueueInfo2* c, VkQueue* q) { reinterpret_cast<PFN_vkGetDeviceQueue2>(gdpa(d, "vkGetDeviceQueue2"))(d, c, q); std::lock_guard g(lock); family[*q] = c->queueFamilyIndex; }
VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchain(VkDevice d, const VkSwapchainCreateInfoKHR* c, const VkAllocationCallbacks* a, VkSwapchainKHR* o) {
    VkSwapchainCreateInfoKHR m = *c; m.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT; D(vkCreateSwapchainKHR); D(vkGetSwapchainImagesKHR);
    const VkResult r = vkCreateSwapchainKHR(d, &m, a, o); if (r) return r;
    std::lock_guard g(lock); chain = *o; info = *c; uint32_t n = 0; vkGetSwapchainImagesKHR(d, chain, &n, nullptr); images.resize(n); vkGetSwapchainImagesKHR(d, chain, &n, images.data());
    return r;
}
bool write(VkQueue q, const VkPresentInfoKHR* p) {
    D(vkCreateBuffer); D(vkGetBufferMemoryRequirements); D(vkAllocateMemory); D(vkBindBufferMemory); D(vkMapMemory); D(vkCreateCommandPool); D(vkAllocateCommandBuffers); D(vkBeginCommandBuffer); D(vkCmdPipelineBarrier); D(vkCmdCopyImageToBuffer);
    D(vkEndCommandBuffer); D(vkQueueSubmit); D(vkQueueWaitIdle); D(vkDestroyCommandPool); D(vkDestroyBuffer); D(vkFreeMemory);
    const uint32_t W = info.imageExtent.width, H = info.imageExtent.height; const VkDeviceSize size = VkDeviceSize(W) * H * (info.imageFormat == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4);
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = size; bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT; VkBuffer b; if (vkCreateBuffer(dev, &bi, nullptr, &b)) return false;
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(dev, b, &mr); VkPhysicalDeviceMemoryProperties mp; reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(gipa(inst, "vkGetPhysicalDeviceMemoryProperties"))(phys, &mp);
    VkMemoryAllocateInfo ma{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ma.allocationSize = mr.size; const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) if (mr.memoryTypeBits >> i & 1 && (mp.memoryTypes[i].propertyFlags & want) == want) { ma.memoryTypeIndex = i; break; }
    VkDeviceMemory m; if (vkAllocateMemory(dev, &ma, nullptr, &m)) return false;
    vkBindBufferMemory(dev, b, m, 0); void* at; vkMapMemory(dev, m, 0, size, 0, &at);
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pi.queueFamilyIndex = family.count(q) ? family[q] : 0; VkCommandPool pool; vkCreateCommandPool(dev, &pi, nullptr, &pool);
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ca.commandPool = pool; ca.commandBufferCount = 1; VkCommandBuffer cmd; vkAllocateCommandBuffers(dev, &ca, &cmd); *reinterpret_cast<void**>(cmd) = *reinterpret_cast<void**>(dev);
    VkCommandBufferBeginInfo be{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; vkBeginCommandBuffer(cmd, &be);
    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; ib.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; ib.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT; ib.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR; ib.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; ib.image = images[p->pImageIndices[0]]; ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &ib);
    VkBufferImageCopy c{}; c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; c.imageExtent = {W, H, 1}; vkCmdCopyImageToBuffer(cmd, ib.image, ib.newLayout, b, 1, &c);
    std::swap(ib.oldLayout, ib.newLayout); vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &ib); vkEndCommandBuffer(cmd);
    const std::vector<VkPipelineStageFlags> st(p->waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.waitSemaphoreCount = p->waitSemaphoreCount; si.pWaitSemaphores = p->pWaitSemaphores; si.pWaitDstStageMask = st.data(); si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
    const bool ok = vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS; vkQueueWaitIdle(q);
    char n[64]; std::snprintf(n, sizeof n, "/%03d_%ux%u_%d.raw", count, W, H, int(info.imageFormat)); std::ofstream(std::getenv("SHOWN_OUT") + std::string(n), std::ios::binary).write(static_cast<char*>(at), long(size));
    vkDestroyCommandPool(dev, pool, nullptr); vkDestroyBuffer(dev, b, nullptr); vkFreeMemory(dev, m, nullptr); return ok;
}
VKAPI_ATTR VkResult VKAPI_CALL QueuePresent(VkQueue q, const VkPresentInfoKHR* p) {
    std::lock_guard g(lock); D(vkQueuePresentKHR); VkPresentInfoKHR m = *p; static const int from = number("SHOWN_FROM", 60), n = number("SHOWN_N", 6);
    if (std::getenv("SHOWN_OUT") && p->swapchainCount == 1 && p->pSwapchains[0] == chain && count >= from && count < from + n && write(q, p)) m.waitSemaphoreCount = 0;
    ++count; return vkQueuePresentKHR(q, &m);
}
PFN_vkVoidFunction mine(const char* n) {
#define H(s, f) if (!std::strcmp(n, s)) return reinterpret_cast<PFN_vkVoidFunction>(f);
    H("vkCreateDevice", CreateDevice) H("vkGetDeviceQueue", GetDeviceQueue) H("vkGetDeviceQueue2", GetDeviceQueue2) H("vkCreateSwapchainKHR", CreateSwapchain) H("vkQueuePresentKHR", QueuePresent)
    return nullptr;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL DeviceProc(VkDevice d, const char* n) { H("vkGetDeviceProcAddr", DeviceProc) if (d == dev) if (auto f = mine(n)) return f; return gdpa(d, n); }
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL InstanceProc(VkInstance i, const char* n) { H("vkGetInstanceProcAddr", InstanceProc) H("vkGetDeviceProcAddr", DeviceProc) H("vkCreateInstance", CreateInstance) if (auto f = mine(n)) return f; return gipa(i, n); }
}  // namespace
extern "C" __attribute__((visibility("default"))) VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* v) {
    v->loaderLayerInterfaceVersion = 2; v->pfnGetInstanceProcAddr = InstanceProc; v->pfnGetDeviceProcAddr = DeviceProc; v->pfnGetPhysicalDeviceProcAddr = nullptr; return VK_SUCCESS;
}
