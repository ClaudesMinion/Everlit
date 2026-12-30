// VK_LAYER_EVERLIT_neural: libamdnr_vk.so at vkQueuePresentKHR, every frame, plus the menu.
//   vkNegotiateLoaderLayerInterfaceVersion declines in every process not asked for (EVERLIT=1, or enabled in its profile)
//   vkCreateDevice adds what the network needs; a device that cannot have it is created as asked and left alone
//   vkCreateSwapchainKHR adds TRANSFER_SRC / DST and COLOR_ATTACHMENT usage
//   vkQueuePresentKHR: [game's frame] -> network -> compare split -> menu -> next layer (frame generation, HUD, driver)
// Networks are built on a worker thread; its submits and the game's take one lock (queue_mutex). Until one is ready the
// previous one, or the game's own picture, is shown.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

typedef struct _XDisplay Display;
typedef unsigned long XWindow;
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#include "amdnr_vk.h"
#include "expand.hpp"
#include "menu.hpp"
#include "pacer.hpp"
#include "probe.hpp"

using namespace amdnr;

// vulkan_xlib.h without Xlib's headers and macros
typedef struct { VkStructureType sType; const void* pNext; VkFlags flags; Display* dpy; XWindow window; } XlibSurfaceInfo;
typedef VkResult (VKAPI_PTR* PFN_XlibSurface)(VkInstance, const XlibSurfaceInfo*, const VkAllocationCallbacks*, VkSurfaceKHR*);

namespace {
// Also kept as the last game's log, for the desktop app's Report: begun anew by the first line of each game
static std::FILE* last_log() {
    static std::FILE* const f = [] { std::error_code ec; const fs::path d = data_dir(); return fs::is_directory(d, ec) ? std::fopen((d / "last-game.log").c_str(), "we") : nullptr; }(); return f;
}
#define LOG(...) (std::fprintf(stderr, "[everlit] " __VA_ARGS__), std::fputc('\n', stderr), last_log() ? (std::fprintf(last_log(), __VA_ARGS__), std::fputc('\n', last_log()), std::fflush(last_log())) : 0)

void* key(const void* h) { return *reinterpret_cast<void* const*>(h); }

struct Instance { VkInstance handle; PFN_vkGetInstanceProcAddr gipa; };

#define DEVICE_FUNCTIONS(X) X(DestroyDevice) X(GetDeviceQueue) X(GetDeviceQueue2) X(DeviceWaitIdle) X(QueueWaitIdle) X(QueueSubmit) \
    X(QueueSubmit2) X(QueueSubmit2KHR) X(QueueBindSparse) X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(QueuePresentKHR) \
    X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(ResetCommandPool) \
    X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) X(GetFenceStatus) X(CreateSemaphore) X(DestroySemaphore) X(CreateImageView) \
    X(DestroyImageView) X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindImageMemory) \
    X(CmdPipelineBarrier) X(CmdCopyImage) X(CmdBeginRendering) X(CmdEndRendering) X(CmdClearAttachments)

struct Slot {   // one swapchain image's
    VkImage image; VkImageView view = VK_NULL_HANDLE, whole = VK_NULL_HANDLE; VkCommandPool pool = VK_NULL_HANDLE; VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE; VkSemaphore done = VK_NULL_HANDLE; bool pending = false;
};
struct Swapchain {
    VkSwapchainKHR handle; VkSurfaceKHR surface; VkFormat format; VkColorSpaceKHR space; VkExtent2D extent; bool usable = false;
    std::vector<Slot> slots; uint32_t family = UINT32_MAX;
    bool straight = false;   // the network's work goes straight into its images
    bool expand = false, hdr_offered = false; VkFormat game_format = VK_FORMAT_UNDEFINED; Expand::Pictures pictures;   // Auto HDR: what the game draws into
    VkImage kept = VK_NULL_HANDLE; VkDeviceMemory kept_memory = VK_NULL_HANDLE;   // the game's own picture, for Compare
};
constexpr AmdnrPreset kPreset[5] = {AMDNR_PRESET_NATIVE, AMDNR_PRESET_HIGH, AMDNR_PRESET_BALANCED, AMDNR_PRESET_FASTER, AMDNR_PRESET_FASTEST};   // kQuality's
struct Network { AmdnrContext ctx = nullptr; uint32_t w = 0, h = 0; int quality = -1; bool foveated = false; int passes = 1; bool performance = false; VkFormat format = VK_FORMAT_UNDEFINED; };

struct Device {
    VkDevice handle; VkPhysicalDevice physical; Instance instance; PFN_vkGetDeviceProcAddr gdpa; PFN_vkSetDeviceLoaderData set_loader_data = nullptr;
#define X(f) PFN_vk##f f = nullptr;
    DEVICE_FUNCTIONS(X)
#undef X
    bool ready = false; std::string problem;
    std::vector<VkQueueFamilyProperties> families;
    VkPhysicalDeviceMemoryProperties memory{};
    std::recursive_mutex queue_mutex;   // every submit, present and wait of the game's, ours and the worker's
    std::mutex lock;          // queues, swapchains
    std::unordered_map<VkQueue, uint32_t> queues;
    std::unordered_map<VkSwapchainKHR, std::unique_ptr<Swapchain>> swapchains;

    Settings settings; Menu menu; VkSwapchainKHR menu_on = VK_NULL_HANDLE; uint32_t menu_family = UINT32_MAX;
    Network now; std::vector<std::pair<Network, std::vector<VkFence>>> retired;
    std::thread worker; std::atomic<bool> busy{false}, finished{false}; Network made; std::string made_problem; std::string no_full;
    Network failed;           // the request that did not work: not tried again until it changes
    std::chrono::steady_clock::time_point last{};

    int spread = 0; bool played = false;   // the schedule last logged; its file has this start's time
    std::shared_ptr<Probe> probe;   // null unless asked for (probe.hpp)
    Expand expand; bool expand_failed = false, expand_repace = false; int expand_missed = 0;   // Auto HDR
    PFN_vkSetHdrMetadataEXT SetHdrMetadataEXT = nullptr; float told_peak = 0; int file_told = 0;
    float refresh = 0;                 // the display's, 0: unknown
    int upto(int fps) const { return refresh > 0 ? std::min(fps, int(std::lround(refresh))) : fps; }   // more than the display shows is no use
    // The frame limiter. All but pacer.pace() under queue_mutex
    Pacer pacer; Smoother smoother; Ladder ladder; unsigned turn = 0; const void* measured = nullptr;   // the network the pacer's numbers are for, null: none ran
    std::atomic<bool> fg_can{false};   // lsfg-vk is there
    bool fg_auto() const { return settings.fg && settings.fg_auto && fg_can; }
    double limit_now() const { return fg_auto() ? double(upto(settings.fg_target)) / settings.fg_now : settings.smooth ? smoother.fps : upto(settings.limit); }   // frames per second to hold the game to, 0: none
    void steer() {   // takes the pacer's new numbers in
        unsigned t; const Pacer::Stats s = pacer.stats(&t);
        const bool fg = fg_auto(), smooth = settings.smooth && !fg;
        if (!smooth) smoother = {};
        if (!fg) ladder = {};
        if (t == turn) return;
        turn = t;
        static const bool log = [] { const char* e = own_env("PACE_LOG"); return e && *e == '1'; }();   // a line every five seconds, for measuring
        if (log && t % 10 == 0 && s.period_ms > 0) LOG("pace: limit %.1f, %.1f fps, frame %.2f ms (mean %.2f), GPU %.0f%%, late %.1f%%, could hold %.1f", limit_now(), 1000 / s.period_ms, s.work_ms, s.work_mean, 100 * s.busy, 100 * s.missed, s.sustain);
        if (fg) if (const int m = ladder.step(s, upto(settings.fg_target), settings.fg_now, Pacer::clock::now()); m != settings.fg_now) {
            settings.fg_now = m; lsfg().write(settings);
            pacer.reset();   // the numbers so far are the old multiplier's
            LOG("frame generation %dx for %d fps (could hold %.0f: frame %.1f ms, GPU %.0f%%)", m, upto(settings.fg_target), s.sustain, s.work_ms, 100 * s.busy);
        }
        if (smooth && smoother.step(s, Pacer::clock::now()) && smoother.fps)
            LOG("frame limit %d (frame %.1f ms, GPU %.0f%%, %.1f%% late)", smoother.fps, s.work_ms, 100 * s.busy, 100 * s.missed);
    }
};

std::mutex g_lock;
std::unordered_map<void*, Instance> g_instances;
auto& g_devices = *new std::unordered_map<void*, std::shared_ptr<Device>>;   // never freed: many games end without destroying their device, and then its work is still under way and nothing of it may be touched

Instance instance_of(const void* h) { std::lock_guard g(g_lock); const auto i = g_instances.find(key(h)); return i == g_instances.end() ? Instance{} : i->second; }
std::shared_ptr<Device> device_of(const void* h) { std::lock_guard g(g_lock); const auto i = g_devices.find(key(h)); return i == g_devices.end() ? nullptr : i->second; }

template <class T> T* link_of(const void* chain, VkStructureType type, VkLayerFunction fn) {
    for (auto* p = static_cast<const VkBaseInStructure*>(chain); p; p = p->pNext)
        if (p->sType == type && reinterpret_cast<const T*>(p)->function == fn) return const_cast<T*>(reinterpret_cast<const T*>(p));
    return nullptr;
}

// The next layer's vkGetInstanceProcAddr with its answers kept. Looking a function up takes the loader's own lock, which
// vkDestroyDevice holds while it waits for the worker: the worker must find everything here (CreateDevice asks first).
std::mutex g_names_lock;
std::unordered_map<std::string, PFN_vkVoidFunction> g_names;   // "<instance> <function>"
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL kept_proc(VkInstance i, const char* n) {
    const std::string k = std::to_string(reinterpret_cast<uintptr_t>(i)) + " " + n;
    { std::lock_guard g(g_names_lock); if (const auto f = g_names.find(k); f != g_names.end()) return f->second; }
    const Instance in = instance_of(i);
    const PFN_vkVoidFunction f = in.gipa ? in.gipa(i, n) : nullptr;
    std::lock_guard g(g_names_lock); g_names[k] = f;
    return f;
}
const char* const kWorkerAsks[] = {"vkGetPhysicalDeviceProperties", "vkGetPhysicalDeviceProperties2", "vkGetPhysicalDeviceFeatures2", "vkGetPhysicalDeviceMemoryProperties",
    "vkGetPhysicalDeviceQueueFamilyProperties", "vkGetPhysicalDeviceFormatProperties", "vkGetPhysicalDeviceFormatProperties2", "vkEnumerateDeviceExtensionProperties",
    "vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR"};

// ---- instance -----------------------------------------------------------------------------------------------------
VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* ci, const VkAllocationCallbacks* a, VkInstance* out) {
    auto* link = link_of<VkLayerInstanceCreateInfo>(ci->pNext, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO, VK_LAYER_LINK_INFO);
    if (!link || !link->u.pLayerInfo) return VK_ERROR_INITIALIZATION_FAILED;
    const auto gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    VkInstanceCreateInfo mine = *ci;
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    if (ci->pApplicationInfo) app = *ci->pApplicationInfo;
    if (app.apiVersion < VK_API_VERSION_1_3) app.apiVersion = VK_API_VERSION_1_3;   // the network's own calls are 1.3
    mine.pApplicationInfo = &app;
    // An HDR10 swapchain, the game's or Auto HDR's, needs this extension by the rules. The surface's formats stay as the driver gives them:
    // RADV offers HDR10 to those who don't ask too, and Wine doesn't ask. Hiding it there left HDR games with an SDR label on their picture
    std::vector<const char*> ext(ci->ppEnabledExtensionNames, ci->ppEnabledExtensionNames + ci->enabledExtensionCount);
    const auto has = [&](const char* n) { return std::any_of(ext.begin(), ext.end(), [&](const char* e) { return !std::strcmp(e, n); }); };
    const auto create = reinterpret_cast<PFN_vkCreateInstance>(gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    VkResult r = VK_ERROR_EXTENSION_NOT_PRESENT;
    if (has(VK_KHR_SURFACE_EXTENSION_NAME) && !has(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME)) {
        const auto kept = link->u.pLayerInfo;
        ext.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME); mine.enabledExtensionCount = uint32_t(ext.size()); mine.ppEnabledExtensionNames = ext.data();
        r = create(&mine, a, out);
        mine.enabledExtensionCount = ci->enabledExtensionCount; mine.ppEnabledExtensionNames = ci->ppEnabledExtensionNames; link->u.pLayerInfo = kept;
    }
    if (r == VK_ERROR_EXTENSION_NOT_PRESENT) r = create(&mine, a, out);
    if (r == VK_SUCCESS) { std::lock_guard g(g_lock); g_instances[key(*out)] = {*out, gipa}; }
    return r;
}
VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance i, const VkAllocationCallbacks* a) {
    if (!i) return;
    Instance in;
    { std::lock_guard g(g_lock); const auto it = g_instances.find(key(i)); if (it == g_instances.end()) return; in = it->second; g_instances.erase(it); }
    { std::lock_guard g(g_names_lock); const std::string mine = std::to_string(reinterpret_cast<uintptr_t>(i)) + " "; std::erase_if(g_names, [&](const auto& n) { return n.first.rfind(mine, 0) == 0; }); }
    reinterpret_cast<PFN_vkDestroyInstance>(in.gipa(i, "vkDestroyInstance"))(i, a);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateWaylandSurface(VkInstance i, const VkWaylandSurfaceCreateInfoKHR* ci, const VkAllocationCallbacks* a, VkSurfaceKHR* out) {
    const auto f = reinterpret_cast<PFN_vkCreateWaylandSurfaceKHR>(instance_of(i).gipa(i, "vkCreateWaylandSurfaceKHR"));
    if (!f) return VK_ERROR_EXTENSION_NOT_PRESENT;
    const VkResult r = f(i, ci, a, out);
    if (r == VK_SUCCESS) input().attach_wayland(*out, ci->display);
    return r;
}
VKAPI_ATTR VkResult VKAPI_CALL CreateXcbSurface(VkInstance i, const VkXcbSurfaceCreateInfoKHR* ci, const VkAllocationCallbacks* a, VkSurfaceKHR* out) {
    const auto f = reinterpret_cast<PFN_vkCreateXcbSurfaceKHR>(instance_of(i).gipa(i, "vkCreateXcbSurfaceKHR"));
    if (!f) return VK_ERROR_EXTENSION_NOT_PRESENT;
    const VkResult r = f(i, ci, a, out);
    if (r == VK_SUCCESS) input().attach_x11(*out, ci->window);
    return r;
}
VKAPI_ATTR VkResult VKAPI_CALL CreateXlibSurface(VkInstance i, const XlibSurfaceInfo* ci, const VkAllocationCallbacks* a, VkSurfaceKHR* out) {
    const auto f = reinterpret_cast<PFN_XlibSurface>(instance_of(i).gipa(i, "vkCreateXlibSurfaceKHR"));
    if (!f) return VK_ERROR_EXTENSION_NOT_PRESENT;
    const VkResult r = f(i, ci, a, out);
    if (r == VK_SUCCESS) input().attach_x11(*out, uint32_t(ci->window));
    return r;
}
VKAPI_ATTR void VKAPI_CALL DestroySurface(VkInstance i, VkSurfaceKHR s, const VkAllocationCallbacks* a) {
    input().detach(s);
    reinterpret_cast<PFN_vkDestroySurfaceKHR>(instance_of(i).gipa(i, "vkDestroySurfaceKHR"))(i, s, a);
}

// ---- device --------------------------------------------------------------------------------------------------------
// The features the network needs, set in the game's own structures where it has them (put back after the call), else in
// structures of ours in front of its chain.
class Needs {
public:
    explicit Needs(const VkDeviceCreateInfo& ci) : ci_(ci), head_(static_cast<const VkBaseOutStructure*>(ci.pNext)) {}
    ~Needs() { for (auto i = undo_.rbegin(); i != undo_.rend(); ++i) *i->first = i->second; }
    template <class T> T* find(VkStructureType t) {
        for (auto* p = head_; p; p = p->pNext) if (p->sType == t) return const_cast<T*>(reinterpret_cast<const T*>(p));
        return nullptr;
    }
    template <class T> T* own(VkStructureType t) {
        if (T* p = find<T>(t)) return p;
        auto mem = std::make_unique<char[]>(sizeof(T)); std::memset(mem.get(), 0, sizeof(T));
        T* p = reinterpret_cast<T*>(mem.get()); mem_.push_back(std::move(mem));
        p->sType = t; p->pNext = const_cast<VkBaseOutStructure*>(head_); head_ = reinterpret_cast<const VkBaseOutStructure*>(p);
        return p;
    }
    void on(VkBool32& f) { if (!f) { undo_.push_back({&f, f}); f = VK_TRUE; } }
    void extension(const char* n) { for (const char* e : ext_) if (!std::strcmp(e, n)) return; ext_.push_back(n); }
    const VkDeviceCreateInfo* finish() {
        for (uint32_t i = 0; i < ci_.enabledExtensionCount; ++i) extension(ci_.ppEnabledExtensionNames[i]);
        ci_.pNext = head_; ci_.enabledExtensionCount = uint32_t(ext_.size()); ci_.ppEnabledExtensionNames = ext_.data();
        return &ci_;
    }
    VkDeviceCreateInfo ci_; VkPhysicalDeviceFeatures basic_{}; bool hdr_metadata = false;
private:
    const VkBaseOutStructure* head_; std::vector<std::unique_ptr<char[]>> mem_; std::vector<const char*> ext_;
    std::vector<std::pair<VkBool32*, VkBool32>> undo_;
};

// "" when `n` now asks for all of it, else what is missing
std::string add_needs(Needs& n, const Instance& in, VkPhysicalDevice phys) {
    const auto ask = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(in.gipa(in.handle, "vkGetPhysicalDeviceFeatures2"));
    const auto list = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(in.gipa(in.handle, "vkEnumerateDeviceExtensionProperties"));
    const auto props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(in.gipa(in.handle, "vkGetPhysicalDeviceProperties"));
    VkPhysicalDeviceProperties pp; props(phys, &pp);
    if (pp.vendorID != 0x1002) return "not an AMD GPU";
    if (pp.apiVersion < VK_API_VERSION_1_3) return "the driver has no Vulkan 1.3";
    uint32_t c = 0; list(phys, nullptr, &c, nullptr); std::vector<VkExtensionProperties> have(c); list(phys, nullptr, &c, have.data());
    const auto has = [&](const char* e) { for (const auto& h : have) if (!std::strcmp(h.extensionName, e)) return true; return false; };
    if (!has(VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME)) return "the driver has no cooperative matrices";

    VkPhysicalDeviceVulkan11Features h11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceVulkan12Features h12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &h11};
    VkPhysicalDeviceVulkan13Features h13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &h12};
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR hc{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR, &h13};
    VkPhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR hw{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_WORKGROUP_MEMORY_EXPLICIT_LAYOUT_FEATURES_KHR, &hc};
    VkPhysicalDevicePipelineRobustnessFeaturesEXT hr{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_ROBUSTNESS_FEATURES_EXT, &hw};
    VkPhysicalDevicePipelineBinaryFeaturesKHR hb{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_BINARY_FEATURES_KHR, &hr};
    VkPhysicalDeviceMaintenance5FeaturesKHR h5{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR, &hb};
    VkPhysicalDeviceFeatures2 h2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &h5};
    ask(phys, &h2);
    if (!(h2.features.shaderInt16 && h11.storageBuffer16BitAccess && h12.storageBuffer8BitAccess && h12.shaderFloat16 && h12.shaderInt8 &&
          h12.vulkanMemoryModel && h12.vulkanMemoryModelDeviceScope && h13.subgroupSizeControl && h13.synchronization2 && h13.dynamicRendering && hc.cooperativeMatrix))
        return "a device feature the network needs is missing";

    if (auto* f = n.find<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)) n.on(f->features.shaderInt16);
    else { if (n.ci_.pEnabledFeatures) n.basic_ = *n.ci_.pEnabledFeatures; n.basic_.shaderInt16 = VK_TRUE; n.ci_.pEnabledFeatures = &n.basic_; }
    if (auto* f = n.find<VkPhysicalDeviceVulkan11Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES)) n.on(f->storageBuffer16BitAccess);
    else n.on(n.own<VkPhysicalDevice16BitStorageFeatures>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES)->storageBuffer16BitAccess);
    if (auto* f = n.find<VkPhysicalDeviceVulkan12Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES)) {
        for (VkBool32* b : {&f->storageBuffer8BitAccess, &f->shaderFloat16, &f->shaderInt8, &f->vulkanMemoryModel, &f->vulkanMemoryModelDeviceScope}) n.on(*b);
    } else {
        n.on(n.own<VkPhysicalDevice8BitStorageFeatures>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES)->storageBuffer8BitAccess);
        auto* t = n.own<VkPhysicalDeviceShaderFloat16Int8Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES); n.on(t->shaderFloat16); n.on(t->shaderInt8);
        auto* m = n.own<VkPhysicalDeviceVulkanMemoryModelFeatures>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES); n.on(m->vulkanMemoryModel); n.on(m->vulkanMemoryModelDeviceScope);
    }
    if (auto* f = n.find<VkPhysicalDeviceVulkan13Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES)) { n.on(f->subgroupSizeControl); n.on(f->synchronization2); n.on(f->dynamicRendering); }
    else {
        n.on(n.own<VkPhysicalDeviceSubgroupSizeControlFeatures>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES)->subgroupSizeControl);
        n.on(n.own<VkPhysicalDeviceSynchronization2Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES)->synchronization2);
        n.on(n.own<VkPhysicalDeviceDynamicRenderingFeatures>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES)->dynamicRendering);
    }
    n.extension(VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME);
    n.on(n.own<VkPhysicalDeviceCooperativeMatrixFeaturesKHR>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR)->cooperativeMatrix);
    if (has(VK_KHR_WORKGROUP_MEMORY_EXPLICIT_LAYOUT_EXTENSION_NAME) && hw.workgroupMemoryExplicitLayout && hw.workgroupMemoryExplicitLayout8BitAccess && hw.workgroupMemoryExplicitLayout16BitAccess) {
        n.extension(VK_KHR_WORKGROUP_MEMORY_EXPLICIT_LAYOUT_EXTENSION_NAME);
        auto* f = n.own<VkPhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_WORKGROUP_MEMORY_EXPLICIT_LAYOUT_FEATURES_KHR);
        n.on(f->workgroupMemoryExplicitLayout); n.on(f->workgroupMemoryExplicitLayout8BitAccess); n.on(f->workgroupMemoryExplicitLayout16BitAccess);
    }
    if (has(VK_EXT_HDR_METADATA_EXTENSION_NAME) && has(VK_KHR_SWAPCHAIN_EXTENSION_NAME)) n.hdr_metadata = true;
    auto* v14 = n.find<VkPhysicalDeviceVulkan14Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES);
    if (has(VK_EXT_PIPELINE_ROBUSTNESS_EXTENSION_NAME) && hr.pipelineRobustness) {
        n.extension(VK_EXT_PIPELINE_ROBUSTNESS_EXTENSION_NAME);
        n.on(v14 ? v14->pipelineRobustness : n.own<VkPhysicalDevicePipelineRobustnessFeaturesEXT>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_ROBUSTNESS_FEATURES_EXT)->pipelineRobustness);
    }
    if (has(VK_KHR_PIPELINE_BINARY_EXTENSION_NAME) && has(VK_KHR_MAINTENANCE_5_EXTENSION_NAME) && hb.pipelineBinaries && h5.maintenance5) {
        n.extension(VK_KHR_PIPELINE_BINARY_EXTENSION_NAME); n.extension(VK_KHR_MAINTENANCE_5_EXTENSION_NAME);
        n.on(n.own<VkPhysicalDevicePipelineBinaryFeaturesKHR>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_BINARY_FEATURES_KHR)->pipelineBinaries);
        n.on(v14 ? v14->maintenance5 : n.own<VkPhysicalDeviceMaintenance5FeaturesKHR>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR)->maintenance5);
    }
    return "";
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice phys, const VkDeviceCreateInfo* ci, const VkAllocationCallbacks* a, VkDevice* out) {
    auto* link = link_of<VkLayerDeviceCreateInfo>(ci->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, VK_LAYER_LINK_INFO);
    auto* data = link_of<VkLayerDeviceCreateInfo>(ci->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, VK_LOADER_DATA_CALLBACK);
    if (!link || !link->u.pLayerInfo) return VK_ERROR_INITIALIZATION_FAILED;
    VkLayerDeviceLink* const chain = link->u.pLayerInfo;
    const Instance in = instance_of(phys);
    const auto create = reinterpret_cast<PFN_vkCreateDevice>(chain->pfnNextGetInstanceProcAddr(in.handle, "vkCreateDevice"));
    const Instance next{in.handle, chain->pfnNextGetInstanceProcAddr};
    std::string problem; VkResult r = VK_ERROR_UNKNOWN; bool metadata = false;
    {
        Needs n(*ci);
        problem = add_needs(n, next, phys);
        if (problem.empty()) {
            link->u.pLayerInfo = chain->pNext;
            if (n.hdr_metadata) for (uint32_t i = 0; i < ci->enabledExtensionCount; ++i) if (!std::strcmp(ci->ppEnabledExtensionNames[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME)) metadata = true;
            if (metadata) n.extension(VK_EXT_HDR_METADATA_EXTENSION_NAME);
            r = create(phys, n.finish(), a, out);
            if (r != VK_SUCCESS) problem = "the driver refused the features the network needs (" + std::to_string(int(r)) + ")";
        }
    }
    if (r != VK_SUCCESS) { metadata = false; link->u.pLayerInfo = chain->pNext; r = create(phys, ci, a, out); }
    if (r != VK_SUCCESS) return r;

    auto d = std::make_shared<Device>();
    d->handle = *out; d->physical = phys; d->instance = next; d->gdpa = chain->pfnNextGetDeviceProcAddr;
    if (data) d->set_loader_data = data->u.pfnSetDeviceLoaderData;
#define X(f) d->f = reinterpret_cast<PFN_vk##f>(d->gdpa(*out, "vk" #f));
    DEVICE_FUNCTIONS(X)
#undef X
    if (metadata) d->SetHdrMetadataEXT = reinterpret_cast<PFN_vkSetHdrMetadataEXT>(d->gdpa(*out, "vkSetHdrMetadataEXT"));
    uint32_t c = 0;
    const auto families = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(next.gipa(next.handle, "vkGetPhysicalDeviceQueueFamilyProperties"));
    families(phys, &c, nullptr); d->families.resize(c); families(phys, &c, d->families.data());
    reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(next.gipa(next.handle, "vkGetPhysicalDeviceMemoryProperties"))(phys, &d->memory);
    for (const char* n : kWorkerAsks) kept_proc(next.handle, n);
    d->ready = problem.empty() && d->set_loader_data; d->problem = problem;
    if (d->ready && (d->probe = Probe::make(*out, phys, d->gdpa, next.handle, next.gipa)))
        d->probe->queue_lock([](void* u) { static_cast<Device*>(u)->queue_mutex.lock(); }, [](void* u) { static_cast<Device*>(u)->queue_mutex.unlock(); }, d.get());
    lsfg().load(d->settings);
    if (d->settings.full && !full_here()) { d->settings.full = false; LOG("the Full network is not installed: Efficient runs. Set Everlit up again to add it"); }
    if (d->probe) d->probe->remember(d->settings.depth_image, d->settings.motion_image, d->settings.game_data, d->settings.game_data_note);
    if (d->ready) LOG(EVERLIT_VERSION " on in %s: quality %s, %s%s", game_name().c_str(), kQuality[d->settings.quality], d->settings.on ? "on" : "off", d->settings.full ? ", the Full network" : "");
    else LOG(EVERLIT_VERSION " not running in %s: %s", game_name().c_str(), problem.c_str());
    std::lock_guard g(g_lock); g_devices[key(*out)] = d;
    return r;
}

void free_swapchain(Device& d, Swapchain& s) {
    for (Slot& x : s.slots) {
        if (x.pending) { d.WaitForFences(d.handle, 1, &x.fence, VK_TRUE, UINT64_MAX); if (d.probe) d.probe->done(x.fence); }
        if (x.view) d.DestroyImageView(d.handle, x.view, nullptr);
        if (x.whole) d.DestroyImageView(d.handle, x.whole, nullptr);
        if (x.pool) d.DestroyCommandPool(d.handle, x.pool, nullptr);
        if (x.fence) d.DestroyFence(d.handle, x.fence, nullptr);
        if (x.done) d.DestroySemaphore(d.handle, x.done, nullptr);
        x = Slot{x.image};
    }
    if (s.kept) d.DestroyImage(d.handle, s.kept, nullptr);
    if (s.kept_memory) d.FreeMemory(d.handle, s.kept_memory, nullptr);
    s.kept = VK_NULL_HANDLE; s.kept_memory = VK_NULL_HANDLE; s.family = UINT32_MAX;
}

VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice h, const VkAllocationCallbacks* a) {
    if (!h) return;
    std::shared_ptr<Device> d;
    { std::lock_guard g(g_lock); const auto i = g_devices.find(key(h)); if (i == g_devices.end()) return; d = i->second; }
    if (d->worker.joinable()) d->worker.join();
    d->DeviceWaitIdle(h);
    for (auto& [k, s] : d->swapchains) { free_swapchain(*d, *s); d->expand.free(s->pictures); }
    d->swapchains.clear();
    d->menu.flush(d->settings); d->menu.shutdown(); d->expand.shutdown();
    if (d->finished && d->made.ctx) amdnr_destroy(d->made.ctx);
    for (auto& [n, f] : d->retired) amdnr_destroy(n.ctx);
    if (d->now.ctx) amdnr_destroy(d->now.ctx);
    if (d->probe) d->probe->stop();   // last: the library's calls pass through its hooks
    { std::lock_guard g(g_lock); g_devices.erase(key(h)); }   // after amdnr_destroy: its calls come through the loader
    d->DestroyDevice(h, a);
}

// ---- queues: one lock for all of them -----------------------------------------------------------------------------
VKAPI_ATTR void VKAPI_CALL GetDeviceQueue(VkDevice h, uint32_t family, uint32_t index, VkQueue* q) {
    auto d = device_of(h); d->GetDeviceQueue(h, family, index, q);
    if (*q) { std::lock_guard g(d->lock); d->queues[*q] = family; }
}
VKAPI_ATTR void VKAPI_CALL GetDeviceQueue2(VkDevice h, const VkDeviceQueueInfo2* i, VkQueue* q) {
    auto d = device_of(h); d->GetDeviceQueue2(h, i, q);
    if (*q) { std::lock_guard g(d->lock); d->queues[*q] = i->queueFamilyIndex; }
}
void seen(Device& d, VkQueue q, const VkCommandBuffer* c, uint32_t n) {   // for the probe
    uint32_t family; { std::lock_guard g(d.lock); const auto f = d.queues.find(q); if (f == d.queues.end()) return; family = f->second; }
    d.probe->submitted(q, family, c, n);
}
void seen2(Device& d, VkQueue q, uint32_t n, const VkSubmitInfo2* s) { for (uint32_t i = 0; i < n; ++i) for (uint32_t k = 0; k < s[i].commandBufferInfoCount; ++k) seen(d, q, &s[i].pCommandBufferInfos[k].commandBuffer, 1); }
VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo* s, VkFence f) { auto d = device_of(q); std::lock_guard<std::recursive_mutex> g(d->queue_mutex); if (d->probe) { for (uint32_t i = 0; i < n; ++i) seen(*d, q, s[i].pCommandBuffers, s[i].commandBufferCount); } return d->QueueSubmit(q, n, s, f); }
VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2* s, VkFence f) { auto d = device_of(q); std::lock_guard<std::recursive_mutex> g(d->queue_mutex); if (d->probe) { seen2(*d, q, n, s); } return d->QueueSubmit2(q, n, s, f); }
VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit2KHR(VkQueue q, uint32_t n, const VkSubmitInfo2* s, VkFence f) { auto d = device_of(q); std::lock_guard<std::recursive_mutex> g(d->queue_mutex); if (d->probe) { seen2(*d, q, n, s); } return d->QueueSubmit2KHR(q, n, s, f); }
VKAPI_ATTR VkResult VKAPI_CALL QueueBindSparse(VkQueue q, uint32_t n, const VkBindSparseInfo* s, VkFence f) { auto d = device_of(q); std::lock_guard<std::recursive_mutex> g(d->queue_mutex); return d->QueueBindSparse(q, n, s, f); }
VKAPI_ATTR VkResult VKAPI_CALL QueueWaitIdle(VkQueue q) { auto d = device_of(q); std::lock_guard<std::recursive_mutex> g(d->queue_mutex); return d->QueueWaitIdle(q); }
VKAPI_ATTR VkResult VKAPI_CALL DeviceWaitIdle(VkDevice h) { auto d = device_of(h); std::lock_guard<std::recursive_mutex> g(d->queue_mutex); return d->DeviceWaitIdle(h); }

// The library's submits arrive through the loader, so through QueueSubmit above, which takes the lock itself. The menu
// and the present path use the next layer's functions with the lock held.

// ---- swapchain ----------------------------------------------------------------------------------------------------
VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchain(VkDevice h, const VkSwapchainCreateInfoKHR* ci, const VkAllocationCallbacks* a, VkSwapchainKHR* out) {
    auto d = device_of(h);
    if (!d->ready) return d->CreateSwapchainKHR(h, ci, a, out);
    const auto caps_of = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(d->instance.gipa(d->instance.handle, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"));
    VkSurfaceCapabilitiesKHR caps{};
    const VkImageUsageFlags need = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    VkSwapchainCreateInfoKHR mine = *ci;
    const bool can = caps_of && caps_of(d->physical, ci->surface, &caps) == VK_SUCCESS && (caps.supportedUsageFlags & need) == need && ci->imageArrayLayers == 1;
    if (can) mine.imageUsage |= need;
    // Read and written by compute as well: then no copy in and out (0.09 ms, HDR10 0.22, at 2560x1600). Drawing into such an image takes
    // the same time as before (docs/GATES.md, outside the network). Not for sRGB images, which compute cannot write
    constexpr VkImageUsageFlags kStraight = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
    const auto takes = [&](VkFormat f) {
        const auto of = reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(d->instance.gipa(d->instance.handle, "vkGetPhysicalDeviceFormatProperties"));
        VkFormatProperties q{}; if (of) of(d->physical, f, &q);
        constexpr VkFormatFeatureFlags both = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
        const char* const no = std::getenv("EVERLIT_COPY");   // for comparing
        return can && !(no && *no == '1') && (caps.supportedUsageFlags & kStraight) == kStraight && (q.optimalTilingFeatures & both) == both;
    };
    bool straight = false;
    VkResult r = VK_ERROR_UNKNOWN; bool expand = false, offered = false;
    Expand::Pictures pictures;
    if (can) {   // does the display take HDR10?
        const auto formats_of = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceFormatsKHR>(d->instance.gipa(d->instance.handle, "vkGetPhysicalDeviceSurfaceFormatsKHR"));
        uint32_t c = 0; std::vector<VkSurfaceFormatKHR> f;
        if (formats_of && formats_of(d->physical, ci->surface, &c, nullptr) == VK_SUCCESS) { f.resize(c); if (formats_of(d->physical, ci->surface, &c, f.data()) < 0) c = 0; f.resize(c); }
        for (const auto& x : f) offered |= x.format == Expand::kFormat && x.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT;
    }
    // Flags about presenting (id 2, wait 2, timing: DXVK sets them) are the real swapchain's; any other says something about images we don't make
    const VkSwapchainCreateFlagsKHR timing = ci->flags & 0x2C0, others = ci->flags & ~(timing | VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR);
    if (d->settings.auto_hdr && offered && others) LOG("Auto HDR: not with these swapchain flags (0x%x)", others);
    if (d->settings.auto_hdr && offered && !d->expand_failed && !others && ci->imageColorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR && Expand::takes(ci->imageFormat) &&
        ci->imageExtent.width >= 640 && ci->imageExtent.height >= 360 && d->expand.prepare(h, d->gdpa)) {
        VkSwapchainCreateInfoKHR hdr = mine; hdr.imageFormat = Expand::kFormat; hdr.imageColorSpace = VK_COLOR_SPACE_HDR10_ST2084_EXT; hdr.flags = timing;
        const bool too = takes(Expand::kFormat);
        hdr.imageUsage = need | (too ? kStraight : 0);   // whatever else the game does with its images, it does with ours
        // the game's list of view formats is for its own images: out of the chain while the real swapchain is made
        const VkImageFormatListCreateInfo* list = nullptr; const void** before = &hdr.pNext;
        for (auto* p = static_cast<const VkBaseInStructure*>(ci->pNext); p; p = p->pNext) {
            if (p->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO) { list = reinterpret_cast<const VkImageFormatListCreateInfo*>(p); break; }
            before = reinterpret_cast<const void**>(const_cast<const VkBaseInStructure**>(&p->pNext));
        }
        const void* const was = *before;
        if (list) *before = list->pNext;
        r = d->CreateSwapchainKHR(h, &hdr, a, out);
        if (too && r != VK_SUCCESS && r != VK_ERROR_NATIVE_WINDOW_IN_USE_KHR) { hdr.imageUsage = need; r = d->CreateSwapchainKHR(h, &hdr, a, out); }
        if (r == VK_SUCCESS) straight = hdr.imageUsage != need;
        if (list) *before = was;
        if (r == VK_SUCCESS) {
            uint32_t n = 0; d->GetSwapchainImagesKHR(h, *out, &n, nullptr);
            expand = d->expand.make(pictures, n, *ci, list, d->memory);
            if (!expand) { LOG("Auto HDR: no memory for the game's images"); d->expand.free(pictures); d->DestroySwapchainKHR(h, *out, a); *out = VK_NULL_HANDLE; mine.oldSwapchain = VK_NULL_HANDLE; d->expand_failed = true; }
        } else { LOG("Auto HDR: the HDR10 swapchain was refused (%d)", int(r)); d->expand_failed = true; }
    }
    if (!expand) {
        straight = takes(ci->imageFormat);
        VkSwapchainCreateInfoKHR more = mine; if (straight) more.imageUsage |= kStraight;
        r = d->CreateSwapchainKHR(h, &more, a, out);
        if (straight && r != VK_SUCCESS && r != VK_ERROR_NATIVE_WINDOW_IN_USE_KHR) { straight = false; r = d->CreateSwapchainKHR(h, &mine, a, out); }
    }
    bool usable = can && r == VK_SUCCESS;
    if (can && r != VK_SUCCESS && r != VK_ERROR_NATIVE_WINDOW_IN_USE_KHR) r = d->CreateSwapchainKHR(h, ci, a, out);
    if (r != VK_SUCCESS) return r;
    auto s = std::make_unique<Swapchain>();
    s->handle = *out; s->surface = ci->surface; s->format = ci->imageFormat; s->space = ci->imageColorSpace; s->extent = ci->imageExtent; s->usable = usable;
    s->hdr_offered = offered; s->game_format = ci->imageFormat;
    if (expand) { s->expand = true; s->format = Expand::kFormat; s->space = VK_COLOR_SPACE_HDR10_ST2084_EXT; s->pictures = std::move(pictures); d->told_peak = 0; d->expand_missed = 0; }
    d->refresh = display_refresh();
    if (!d->played) if (const std::string in = game_folder().string(); !in.empty() && in.find('"') == std::string::npos) {   // for the desktop app, written once
        const fs::path f = Settings::game_file(); std::error_code ec; const Toml g = read_toml(f); const auto i = g.find("game_folder");
        if (i == g.end() || i->second != in) { if (!fs::exists(f, ec)) d->settings.save_game(); edit_toml(f, "", {{"game_folder", "\"" + in + "\""}}); }
    }
    { std::error_code ec; const fs::path f = Settings::game_file(); if (!fs::exists(f, ec)) d->settings.save_game(); else if (!d->played) fs::last_write_time(f, fs::file_time_type::clock::now(), ec); d->played = true; }   // it shows pictures: from now on it is in the desktop app's list, the last played first
    if (expand) display_light();   // asks now, not while a frame is made
    // Wine's Wayland driver asks for "pass through" in place of scRGB and HDR10, and only of those: it tells the compositor
    // the real space itself (winewayland.so, wayland_vulkan_map_colorspace). The format says which of the two it was.
    if (s->space == VK_COLOR_SPACE_PASS_THROUGH_EXT) {
        if (s->format == VK_FORMAT_R16G16B16A16_SFLOAT) s->space = VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
        else if (s->format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || s->format == VK_FORMAT_A2R10G10B10_UNORM_PACK32) s->space = VK_COLOR_SPACE_HDR10_ST2084_EXT;
    }
    uint32_t n = 0; d->GetSwapchainImagesKHR(h, *out, &n, nullptr); std::vector<VkImage> im(n); d->GetSwapchainImagesKHR(h, *out, &n, im.data());
    for (VkImage i : im) s->slots.push_back(Slot{i});
    s->straight = straight && usable && n <= 16;   // AmdnrFrame.view: no more frames under way than that
    LOG("swapchain %ux%u, format %d, colour space %d (%s)%s%s", s->extent.width, s->extent.height, int(ci->imageFormat), int(ci->imageColorSpace),
        expand ? "SDR" : s->space == VK_COLOR_SPACE_HDR10_ST2084_EXT ? "HDR10" : s->space == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT ? "scRGB" : "SDR", expand ? ", shown as HDR10 by Auto HDR" : usable ? "" : ": cannot be processed", s->straight ? "" : ", by copies");
    { std::lock_guard<std::recursive_mutex> g(d->queue_mutex); if (lsfg().signal(s->space)) lsfg().write(d->settings); }   // takes effect at the first frame, as a change in the menu does
    d->pacer.reset(); d->fg_can = lsfg().problem().empty();
    std::lock_guard g(d->lock); d->menu_on = *out; d->swapchains[*out] = std::move(s);
    return r;
}
VKAPI_ATTR void VKAPI_CALL DestroySwapchain(VkDevice h, VkSwapchainKHR s, const VkAllocationCallbacks* a) {
    auto d = device_of(h);
    { std::lock_guard g(d->lock); if (const auto i = d->swapchains.find(s); i != d->swapchains.end()) { free_swapchain(*d, *i->second); if (i->second->expand) d->expand.free(i->second->pictures); d->swapchains.erase(i); } }
    d->DestroySwapchainKHR(h, s, a);
}

// With Auto HDR the game gets the images it draws into, not the ones that are shown
VKAPI_ATTR VkResult VKAPI_CALL GetSwapchainImages(VkDevice h, VkSwapchainKHR s, uint32_t* n, VkImage* out) {
    auto d = device_of(h);
    {
        std::lock_guard g(d->lock);
        if (const auto i = d->swapchains.find(s); i != d->swapchains.end() && i->second->expand) {
            const auto& all = i->second->pictures.all; const uint32_t have = uint32_t(all.size());
            if (!out) { *n = have; return VK_SUCCESS; }
            const uint32_t give = std::min(*n, have);
            for (uint32_t k = 0; k < give; ++k) out[k] = all[k].image;
            *n = give;
            return give < have ? VK_INCOMPLETE : VK_SUCCESS;
        }
    }
    return d->GetSwapchainImagesKHR(h, s, n, out);
}

// ---- present ------------------------------------------------------------------------------------------------------
void barrier(Device& d, VkCommandBuffer c, VkImage im, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; b.dstAccessMask = b.srcAccessMask;
    b.oldLayout = from; b.newLayout = to; b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = im; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    d.CmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}
void copy(Device& d, VkCommandBuffer c, VkImage from, VkImage to, uint32_t w, uint32_t h) {
    VkImageCopy r{}; r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.extent = {w, h, 1};
    d.CmdCopyImage(c, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
}

bool make_slots(Device& d, Swapchain& s, uint32_t family) {
    if (s.family == family) return true;
    free_swapchain(d, s);
    for (Slot& x : s.slots) {
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pi.queueFamilyIndex = family;
        if (d.CreateCommandPool(d.handle, &pi, nullptr, &x.pool)) return false;
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ai.commandPool = x.pool; ai.commandBufferCount = 1;
        if (d.AllocateCommandBuffers(d.handle, &ai, &x.cmd) || d.set_loader_data(d.handle, x.cmd)) return false;
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (d.CreateFence(d.handle, &fi, nullptr, &x.fence) || d.CreateSemaphore(d.handle, &si, nullptr, &x.done)) return false;
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = x.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = s.format; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageViewUsageCreateInfo vu{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, nullptr, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT}; vi.pNext = &vu;
        if (d.CreateImageView(d.handle, &vi, nullptr, &x.view)) return false;
        vu.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
        if (s.straight && d.CreateImageView(d.handle, &vi, nullptr, &x.whole)) { x.whole = VK_NULL_HANDLE; s.straight = false; }
    }
    s.family = family;
    return true;
}
bool make_kept(Device& d, Swapchain& s) {
    if (s.kept) return true;
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D; ii.format = s.format; ii.extent = {s.extent.width, s.extent.height, 1}; ii.mipLevels = ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (d.CreateImage(d.handle, &ii, nullptr, &s.kept)) { s.kept = VK_NULL_HANDLE; return false; }
    VkMemoryRequirements q; d.GetImageMemoryRequirements(d.handle, s.kept, &q);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = q.size; ai.memoryTypeIndex = UINT32_MAX;
    for (uint32_t i = 0; i < d.memory.memoryTypeCount && ai.memoryTypeIndex == UINT32_MAX; ++i)
        if ((q.memoryTypeBits >> i & 1) && (d.memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) ai.memoryTypeIndex = i;
    if (ai.memoryTypeIndex != UINT32_MAX && !d.AllocateMemory(d.handle, &ai, nullptr, &s.kept_memory) && !d.BindImageMemory(d.handle, s.kept, s.kept_memory, 0)) return true;
    d.DestroyImage(d.handle, s.kept, nullptr); s.kept = VK_NULL_HANDLE;
    return false;
}

void retire(Device& d) {
    std::vector<VkFence> f; for (auto& [k, c] : d.swapchains) for (Slot& x : c->slots) if (x.pending) f.push_back(x.fence);
    d.retired.push_back({d.now, f});
}

// Swaps in a finished network, drops old ones the GPU is done with, starts a build when the settings ask for another.
void networks(Device& d, const Swapchain& s, VkQueue q, uint32_t family) {
    if (d.finished) {
        d.worker.join(); d.finished = false; d.busy = false;
        if (!d.no_full.empty()) { LOG("%s; Efficient runs", d.no_full.c_str()); d.no_full.clear(); d.settings.full = false; }
        if (d.made.ctx) {
            if (d.now.ctx) {
                retire(d);
            }
            d.now = d.made; d.failed = {}; d.problem.clear();
            uint32_t w, h; amdnr_get_work_extent(d.now.ctx, &w, &h);
            LOG("%s%s%s ready: %ux%u works at %ux%u", d.settings.full ? "Full, " : "", kQuality[d.now.quality], d.now.foveated ? ", foveated," : "", d.now.w, d.now.h, w, h);
            if (d.now.passes > 1) { amdnr_get_pass2_extent(d.now.ctx, &w, &h); LOG("%d passes, the further ones work at %ux%u", d.now.passes, w, h); }
        } else { d.failed = d.made; d.problem = d.made_problem; LOG("cannot run: %s", d.problem.c_str()); }
        d.made = {};
    }
    // A retired one goes once every frame submitted since has come round: its slots' fences were waited for or are signalled
    for (size_t i = 0; i < d.retired.size();) {
        bool idle = true;
        for (auto& [k, c] : d.swapchains) for (Slot& x : c->slots)
            if (x.pending && std::find(d.retired[i].second.begin(), d.retired[i].second.end(), x.fence) != d.retired[i].second.end())
                idle &= d.GetFenceStatus(d.handle, x.fence) == VK_SUCCESS;
        if (idle) { amdnr_destroy(d.retired[i].first.ctx); d.retired.erase(d.retired.begin() + long(i)); } else ++i;
    }
    const Settings& t = d.settings;
    const auto is = [&](const Network& n) { return n.w == s.extent.width && n.h == s.extent.height && n.format == s.format && n.quality == t.quality && n.foveated == t.foveated && n.passes == t.passes && (n.passes == 1 || n.performance == t.pass2_performance); };
    if (!t.on || d.busy || (d.now.ctx && is(d.now)) || is(d.failed)) return;
    d.busy = true; d.made = {nullptr, s.extent.width, s.extent.height, t.quality, t.foveated, t.passes, t.pass2_performance, s.format};
    d.worker = std::thread([&d, q, family, full = d.settings.full] {
        const Probe::Own own;
        const std::string root = (data_dir() / "root").string(), weights = (data_dir() / "weights/310.9.16").string();
        AmdnrDevice v{}; v.instance = d.instance.handle; v.physical_device = d.physical; v.device = d.handle; v.queue = q; v.queue_family = family;
        v.get_instance_proc_addr = kept_proc;
        AmdnrConfig c{}; c.weights_dir = weights.c_str(); c.shaders_dir = root.c_str(); c.temporal_cadence = 1; c.preset = kPreset[d.made.quality]; c.foveated = d.made.foveated;
        c.passes = uint32_t(d.made.passes); c.pass2_performance = uint32_t(d.made.performance); c.frame_format = d.made.format; c.game_data = d.probe && Probe::on();
        if (full) {
            c.model_id = AMDNR_MODEL_FULL;
            if (amdnr_create(&v, &c, d.made.w, d.made.h, &d.made.ctx) == AMDNR_OK) { d.finished = true; return; }
            d.made.ctx = nullptr; d.no_full = amdnr_last_error(nullptr); c.model_id = AMDNR_MODEL_OPT_ULTRA;   // files damaged or of another version, no memory for it
        }
        if (amdnr_create(&v, &c, d.made.w, d.made.h, &d.made.ctx) != AMDNR_OK) { d.made.ctx = nullptr; d.made_problem = amdnr_last_error(nullptr); }
        d.finished = true;
    });
}

// Records and submits our work for image `index`. False: nothing was submitted, present the frame as it is.
bool process(Device& d, Swapchain& s, uint32_t index, VkQueue q, uint32_t family, const VkPresentInfoKHR& pi) {
    const Probe::Own own;
    const VkQueueFlags flags = d.families[family].queueFlags;
    if (!s.usable || !(flags & VK_QUEUE_COMPUTE_BIT) || index >= s.slots.size() || s.extent.width < 640 || s.extent.height < 360) return false;
    if (s.expand && !(flags & VK_QUEUE_GRAPHICS_BIT)) return false;   // drawn, not computed
    if (!make_slots(d, s, family)) return false;
    networks(d, s, q, family);

    const bool pq = s.space == VK_COLOR_SPACE_HDR10_ST2084_EXT, scrgb = s.space == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
    const bool srgb = s.format == VK_FORMAT_B8G8R8A8_SRGB || s.format == VK_FORMAT_R8G8B8A8_SRGB;
    const bool known = pq || scrgb || s.space == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR || s.space == VK_COLOR_SPACE_PASS_THROUGH_EXT;
    const bool run = d.settings.on && known && d.now.ctx && d.now.w == s.extent.width && d.now.h == s.extent.height
        && d.now.format == s.format;   // not one built before the game turned HDR on or off: its successor is on the way
    if (const void* net = run ? d.now.ctx : nullptr; s.handle == d.menu_on && net != d.measured) {   // NR on, off or another quality: measure again
        d.measured = net; d.smoother = {}; d.pacer.reset();
    }

    // Auto HDR as bright as the desktop's settings say. The desktop shows a signal of 203 nits (BT.2408's white) at its own white for
    // SDR programs, so that is what the game's white gets, whatever the desktop's is, and the peak is counted from there
    const DisplayLight desk = s.expand ? display_light() : DisplayLight{};
    const bool told = desk.white > 0 && desk.peak > 1.2f * desk.white;
    const auto lights = [&] { return told && d.settings.desktop_light ? DisplayLight{std::clamp(desk.peak / desk.white * 203.0f, 300.0f, 2000.0f), 203.0f} : DisplayLight{d.settings.peak, d.settings.paper_white}; };

    bool menu = false;
    if (s.handle == d.menu_on && (flags & VK_QUEUE_GRAPHICS_BIT)) {
        const int space = pq ? 2 : scrgb ? 3 : srgb ? 1 : 0;
        if (!d.menu.same(s.format, space) || d.menu_family != family) {
            for (auto& [k, c] : d.swapchains) for (Slot& x : c->slots) if (x.pending) d.WaitForFences(d.handle, 1, &x.fence, VK_TRUE, UINT64_MAX);
            if (d.menu_family != family) d.menu.shutdown();
            if (!d.menu.prepare({d.instance.handle, d.physical, d.handle, q, family, d.instance.gipa, d.gdpa, d.set_loader_data}, s.format, space)) LOG("the menu could not start");
            d.menu_family = family;
        }
        if (d.menu.same(s.format, space)) {
            const auto t = std::chrono::steady_clock::now();
            const float dt = d.last.time_since_epoch().count() ? std::chrono::duration<float>(t - d.last).count() : 0.016f; d.last = t;
            InputFrame in; input().poll(s.surface, in, d.settings.pad_open == 1);
            if (d.probe && Probe::on()) {   // a clip for the bench (probe.hpp)
                static const int key = [] { const char* e = own_env("GAME_DATA_CLIP_KEY"); const int k = e ? key_code(e) : 0; return k ? k : key_code("F9"); }();
                for (const auto& [code, down] : in.keys) if (down && code == key) d.probe->clip();
            }
            MenuInfo i; i.extent = s.extent; i.space = space; i.signal = s.space; i.hdr = pq || scrgb; i.running = run; i.building = d.busy; i.limit_fps = float(d.limit_now()); i.by_fg = d.fg_auto(); i.refresh = d.refresh; i.expanding = s.expand; if (told) { i.desk_peak = desk.peak; i.desk_white = desk.white; i.peak = lights().peak; i.paper_white = lights().white; } i.hdr_offered = s.hdr_offered && !d.expand_failed;
            { const Pacer::Stats p = d.pacer.stats(); i.work_ms = p.work_ms; i.gpu_busy = p.busy; i.missed = p.missed; }
            if (d.probe && Probe::on()) { const Probe::Status t = d.probe->status(); i.game_data = true; i.data_file = t.file; i.depth = t.depth; i.motion = t.motion; i.data_word = t.word; i.data_decided = t.decided; for (int k = 0; k < 2; ++k) i.data_learned[k] = t.learned[k]; i.data_cuts = t.cuts; i.data_cuts_needed = t.cuts_needed; i.carried = d.settings.spread > 1 || d.settings.steady || d.settings.sharpen > 0; }
            i.problem = !known ? "This game's colour format isn't supported." : d.problem;
            if (run) { i.gpu_ms = amdnr_get_last_gpu_time_ms(d.now.ctx); amdnr_get_last_gpu_split_ms(d.now.ctx, i.split); amdnr_get_work_extent(d.now.ctx, &i.work_w, &i.work_h); amdnr_get_pass2_extent(d.now.ctx, &i.pass2_w, &i.pass2_h); }
            if (d.menu.open() || d.settings.full) {   // what each quality works at here: once for a screen
                static VkExtent2D of{}; static bool squeezed = false, full = false; static MenuInfo::Level levels[5];
                if (of.width != s.extent.width || of.height != s.extent.height || squeezed != d.settings.foveated || full != d.settings.full) {
                    of = s.extent; squeezed = d.settings.foveated; full = d.settings.full;
                    for (int n = 0; n < 5; ++n) {
                        uint32_t yes = 1; MenuInfo::Level& l = levels[n];
                        l.fovea = full ? amdnr_get_full_extent(kPreset[n], squeezed, of.width, of.height, &l.w, &l.h, &yes) : amdnr_get_preset_extent(kPreset[n], squeezed, of.width, of.height, &l.w, &l.h);
                        l.offered = yes;
                    }
                }
                std::copy(levels, levels + 5, i.levels);
            }
            i.spread = d.settings.spread; i.full = d.settings.full;
            menu = d.menu.frame(in, i, d.settings, dt); input().hold(s.surface, d.menu.open()); if (d.menu.take_search() && d.probe) d.probe->forget();
        }
    }
    const bool probing = d.probe && s.handle == d.menu_on && d.probe->wants(s.extent, Probe::shows() || (menu && d.menu.show), q, family);
    if (!run && !menu && !s.expand && !probing) return false;
    const DisplayLight light = lights();

    Slot& x = s.slots[index];
    if (x.pending) { d.WaitForFences(d.handle, 1, &x.fence, VK_TRUE, UINT64_MAX); x.pending = false; if (d.probe) d.probe->done(x.fence); }
    d.ResetFences(d.handle, 1, &x.fence); d.ResetCommandPool(d.handle, x.pool, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    d.BeginCommandBuffer(x.cmd, &bi);
    if (probing) d.probe->picture(x.cmd, s.expand ? s.pictures.all[index].image : x.image, s.expand ? s.game_format : s.format, s.extent, q, family, x.fence);
    if (probing) d.probe->record(x.cmd, s.expand ? s.pictures.all[index].image : x.image, s.expand ? s.game_format : s.format, s.expand ? 0 : pq ? 2 : scrgb ? 3 : 0, q, family, x.fence);
    VkImageLayout at = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    const auto to = [&](VkImageLayout l) { barrier(d, x.cmd, x.image, at, l); at = l; };
    if (s.expand) {
        const Expand::Picture& game = s.pictures.all[index];
        barrier(d, x.cmd, game.image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        at = VK_IMAGE_LAYOUT_UNDEFINED; to(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        d.expand.record(x.cmd, game, x.view, s.extent, light.white, light.peak, !Expand::srgb(s.game_format));
        barrier(d, x.cmd, game.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);   // as the game left it
        const float tried = s.handle == d.menu_on ? d.menu.peak_tried() : 0, top = tried > 0 ? tried : std::max(light.peak, light.white);
        if (d.SetHdrMetadataEXT && d.told_peak != top) {   // so that the desktop doesn't expect 10000 nits and darken it
            d.told_peak = top;
            VkHdrMetadataEXT m{VK_STRUCTURE_TYPE_HDR_METADATA_EXT};
            m.displayPrimaryRed = {0.708f, 0.292f}; m.displayPrimaryGreen = {0.170f, 0.797f}; m.displayPrimaryBlue = {0.131f, 0.046f}; m.whitePoint = {0.3127f, 0.3290f};
            m.maxLuminance = top; m.minLuminance = 0.001f; m.maxContentLightLevel = top; m.maxFrameAverageLightLevel = std::min(top, light.white);
            d.SetHdrMetadataEXT(d.handle, 1, &s.handle, &m);
        }
    }
    const uint32_t cut = run ? uint32_t(d.menu.compare * float(s.extent.width)) : 0;
    const bool split = cut > 0 && make_kept(d, s);
    if (split) {
        to(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        barrier(d, x.cmd, s.kept, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        copy(d, x.cmd, x.image, s.kept, cut, s.extent.height);
        barrier(d, x.cmd, s.kept, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    }
    if (run) {
        if (const int n = d.settings.spread; d.spread != n)   // the one chosen, at any frame rate, with the game's motion data or without
            { d.spread = n; LOG("per frame: %s", d.spread == 1 ? "all" : d.spread == 2 ? "1/2" : d.spread == 3 ? "1/3" : "1/4"); }
        const AmdnrControls k{d.settings.strength, light.white, d.settings.steady ? 1.0f : 0.0f, uint32_t(d.spread), d.settings.pass2_strength, d.settings.pass2_colours ? 1.0f : 0.0f}; amdnr_set_controls(d.now.ctx, &k);
        const AmdnrLook look{AmdnrStyle(d.settings.style), d.settings.light, d.settings.detail, d.settings.skin, d.settings.colour}; amdnr_set_look(d.now.ctx, &look);
        amdnr_set_hud(d.now.ctx, d.settings.hud ? d.settings.hud + 1 : 0); amdnr_set_sharpen(d.now.ctx, d.settings.sharpen);
        const AmdnrFinish finish{d.settings.grain, d.settings.keep_lights ? 1u : 0u}; amdnr_set_finish(d.now.ctx, &finish);
        const bool guided = d.probe && Probe::on() && s.handle == d.menu_on;
        if (guided) {   // the game's own depth and motion, for this frame only
            AmdnrGameData u = d.probe->take(x.cmd, q, family, x.fence, d.settings.edge_guard > 0 || d.settings.sky < 1 || d.settings.distance < 1 || d.settings.subject > 1, d.settings.game_motion); d.probe->cost(amdnr_get_last_gpu_time_ms(d.now.ctx)); u.sky_less = u.edge_guard * (1 - d.settings.sky); u.far_less = u.edge_guard * (1 - d.settings.distance); u.near_more = u.edge_guard * (d.settings.subject - 1); u.edge_guard *= d.settings.edge_guard; u.game_motion *= d.settings.game_motion ? 1.0f : 0.0f; amdnr_set_game_data(d.now.ctx, &u);
            std::string now[2] = {d.probe->remembered(0), d.probe->remembered(1)}; const std::string note = d.probe->note();
            if (note != d.settings.game_data_note || now[0] != d.settings.depth_image || now[1] != d.settings.motion_image) { d.settings.depth_image = now[0]; d.settings.motion_image = now[1]; d.settings.game_data = d.probe->about(); d.settings.game_data_note = note; d.settings.save_game(); }
            if (const int w = d.probe->file_word(); w > d.file_told) { d.file_told = w; edit_toml(Settings::game_file(), "# Everlit, settings of this game (written by its menu)", {{"game_file_state", w == 2 ? "\"used\"" : "\"silent\""}}); }   // the desktop app's hint goes by it
        }
        AmdnrFrame f{}; f.image = x.image; f.view = x.whole; f.format = s.format; f.width = s.extent.width; f.height = s.extent.height;
        f.layout_before = at; f.layout_after = VK_IMAGE_LAYOUT_GENERAL;
        f.colour_space = pq ? AMDNR_COLOUR_HDR10 : scrgb ? AMDNR_COLOUR_SCRGB : AMDNR_COLOUR_SDR;
        if (amdnr_record_dispatch(d.now.ctx, x.cmd, &f) == AMDNR_OK) at = VK_IMAGE_LAYOUT_GENERAL;
        else {   // nothing of this recording can be trusted: throw it away and stop trying
            d.problem = amdnr_last_error(d.now.ctx); LOG("cannot run: %s", d.problem.c_str());
            d.EndCommandBuffer(x.cmd); d.failed = d.now; d.failed.ctx = nullptr;
            retire(d); d.now = {};
            if (d.probe) d.probe->sent(false);
            return false;
        }
        if (guided) d.probe->give_back(x.cmd);
    }
    if (probing) { AmdnrMotion m; d.probe->compare(x.cmd, run && amdnr_get_motion(d.now.ctx, &m) == AMDNR_OK ? &m : nullptr); }
    if (split) { to(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL); copy(d, x.cmd, s.kept, x.image, cut, s.extent.height); }
    if (probing && (Probe::shows() || (menu && d.menu.show))) { to(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL); d.probe->show(x.cmd, x.image, s.extent, pq ? 2 : scrgb ? 3 : srgb ? 1 : 0, q, family, x.fence); }
    if (menu || split) {
        to(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingAttachmentInfo ra{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        ra.imageView = x.view; ra.imageLayout = at; ra.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; ra.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO}; ri.renderArea.extent = s.extent; ri.layerCount = 1; ri.colorAttachmentCount = 1; ri.pColorAttachments = &ra;
        d.CmdBeginRendering(x.cmd, &ri);
        if (split && cut < s.extent.width) {   // the line of the split
            VkClearAttachment c{VK_IMAGE_ASPECT_COLOR_BIT, 0, {}}; const float o[4] = {pq ? 0.55f : 1.0f, pq ? 0.45f : scrgb || srgb ? 0.1f : 0.345f, pq ? 0.25f : 0.0f, 1.0f};
            std::memcpy(c.clearValue.color.float32, o, sizeof o);
            VkClearRect r{{{int32_t(cut), 0}, {std::min(2u, s.extent.width - cut), s.extent.height}}, 0, 1};
            d.CmdClearAttachments(x.cmd, 1, &c, 1, &r);
        }
        if (menu) d.menu.draw(x.cmd);
        d.CmdEndRendering(x.cmd);
    }
    to(VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    // A recording that never runs may hold half of a network run: that network's counters are no longer true, so it goes
    const auto lost = [&] { if (d.probe) d.probe->sent(false); if (run) { LOG("a frame's work was not taken; the network starts again"); retire(d); d.now = {}; } return false; };
    if (d.EndCommandBuffer(x.cmd) != VK_SUCCESS) return lost();
    const std::vector<VkPipelineStageFlags> stages(pi.waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = pi.waitSemaphoreCount; si.pWaitSemaphores = pi.pWaitSemaphores; si.pWaitDstStageMask = stages.data();
    si.commandBufferCount = 1; si.pCommandBuffers = &x.cmd; si.signalSemaphoreCount = 1; si.pSignalSemaphores = &x.done;
    if (d.QueueSubmit(q, 1, &si, x.fence) != VK_SUCCESS) return lost();
    x.pending = true;
    if (d.probe) d.probe->sent(true);
    return true;
}

VKAPI_ATTR VkResult VKAPI_CALL QueuePresent(VkQueue q, const VkPresentInfoKHR* pi) {
    auto d = device_of(q);
    std::unique_lock queue(d->queue_mutex);
    if (!d->ready || pi->swapchainCount != 1) return d->QueuePresentKHR(q, pi);
    bool paced = false;   // only the game's main swapchain
    VkPresentInfoKHR mine = *pi; VkSemaphore done = VK_NULL_HANDLE;
    {
        std::lock_guard g(d->lock);
        paced = pi->pSwapchains[0] == d->menu_on;
        const auto s = d->swapchains.find(pi->pSwapchains[0]); const auto f = d->queues.find(q);
        const bool expands = s != d->swapchains.end() && s->second->expand;
        if (s != d->swapchains.end() && f != d->queues.end() && process(*d, *s->second, pi->pImageIndices[0], q, f->second, *pi)) {
            done = s->second->slots[pi->pImageIndices[0]].done;
            mine.waitSemaphoreCount = 1; mine.pWaitSemaphores = &done; d->expand_missed = 0;
        } else if (expands && ++d->expand_missed == 3) {   // nothing to show in HDR: the game gets a swapchain as it asked for
            LOG("Auto HDR: the frames cannot be converted here"); d->expand_failed = d->expand_repace = true;
        }
    }
    if (d->probe && paced) d->probe->presented();
    const VkResult r = d->QueuePresentKHR(q, &mine);   // lsfg-vk takes changed settings in here
    // a new swapchain gives it the present mode it paces with; "suboptimal" asks the game for one without failing anything
    const bool repace = r == VK_SUCCESS && (d->menu.take_repace() | std::exchange(d->expand_repace, false));
    d->steer();
    const double fps = d->limit_now(); const bool gpu = d->settings.smooth || fps > 0;
    queue.unlock();   // never sleep with it: the worker waits for it
    if (paced) d->pacer.pace(fps, gpu);
    return repace ? VK_SUBOPTIMAL_KHR : r;
}

PFN_vkVoidFunction device_hook(const char* n) {
#define H(name, f) if (!std::strcmp(n, name)) return reinterpret_cast<PFN_vkVoidFunction>(&f)
    H("vkDestroyDevice", DestroyDevice); H("vkGetDeviceQueue", GetDeviceQueue); H("vkGetDeviceQueue2", GetDeviceQueue2);
    H("vkQueueSubmit", QueueSubmit); H("vkQueueSubmit2", QueueSubmit2); H("vkQueueSubmit2KHR", QueueSubmit2KHR); H("vkQueueBindSparse", QueueBindSparse);
    H("vkQueueWaitIdle", QueueWaitIdle); H("vkDeviceWaitIdle", DeviceWaitIdle); H("vkCreateSwapchainKHR", CreateSwapchain);
    H("vkDestroySwapchainKHR", DestroySwapchain); H("vkGetSwapchainImagesKHR", GetSwapchainImages); H("vkQueuePresentKHR", QueuePresent);
    return Probe::hook(n);
}
}  // namespace

extern "C" {
#define EXPORT __attribute__((visibility("default")))
EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL amdnr_layer_GetDeviceProcAddr(VkDevice h, const char* n) {
    if (!std::strcmp(n, "vkGetDeviceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(&amdnr_layer_GetDeviceProcAddr);
    const auto d = device_of(h);
    if (!d) return nullptr;
    const PFN_vkVoidFunction next = d->gdpa(h, n);
    if (!next) return nullptr;   // not enabled on this device: do not pretend it is
    PFN_vkVoidFunction f = device_hook(n);
    if (f && !d->probe && f == Probe::hook(n)) f = nullptr;   // a device the probe does not follow
    return f ? f : next;
}
EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL amdnr_layer_GetInstanceProcAddr(VkInstance i, const char* n) {
    H("vkGetInstanceProcAddr", amdnr_layer_GetInstanceProcAddr); H("vkGetDeviceProcAddr", amdnr_layer_GetDeviceProcAddr);
    H("vkCreateInstance", CreateInstance); H("vkDestroyInstance", DestroyInstance); H("vkCreateDevice", CreateDevice);
    if (!i) return nullptr;
    const Instance in = instance_of(i);
    if (!in.gipa) return nullptr;
    const PFN_vkVoidFunction next = in.gipa(i, n);
    if (!next) return nullptr;
    H("vkCreateWaylandSurfaceKHR", CreateWaylandSurface); H("vkCreateXcbSurfaceKHR", CreateXcbSurface); H("vkCreateXlibSurfaceKHR", CreateXlibSurface);
    H("vkDestroySurfaceKHR", DestroySurface);
    const PFN_vkVoidFunction f = device_hook(n);
    return f ? f : next;
}
// Asked by games before vkCreateInstance, and so before lsfg-vk is loaded: the loader loads layers from the driver up, so
// by our vkNegotiate... it has read its config already.
EXPORT VKAPI_ATTR VkResult VKAPI_CALL everlit_layer_EnumerateInstanceExtensionProperties(const VkEnumerateInstanceExtensionPropertiesChain* c, const char* layer, uint32_t* n, VkExtensionProperties* p) {
    if (wanted_here()) lsfg().start();
    return c->pfnNextLayer(c->pNextLink, layer, n, p);
}
EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* v) {
    if (!v || v->loaderLayerInterfaceVersion < 2 || !wanted_here()) return VK_ERROR_INITIALIZATION_FAILED;
    v->loaderLayerInterfaceVersion = 2;
    lsfg().start();
    v->pfnGetInstanceProcAddr = amdnr_layer_GetInstanceProcAddr; v->pfnGetDeviceProcAddr = amdnr_layer_GetDeviceProcAddr; v->pfnGetPhysicalDeviceProcAddr = nullptr;
    return VK_SUCCESS;
}
}
