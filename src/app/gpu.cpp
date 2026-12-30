// everlit-gpu: what the desktop app asks of the graphics card, in a process of its own: a driver that fails takes only this one with it.
//   everlit-gpu check           card=, driver=, problem= (none: it can run the network). Exit 0, or 2 with a problem
//   everlit-gpu warm WxH        the default's shaders built for this screen, SDR and HDR10, so that the first game starts without the wait
#include "amdnr_vk.h"
#include "nrvk.hpp"
#include "../layer/profile.hpp"
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

static std::FILE* said;
static int check() {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_3; VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ci.pApplicationInfo = &app; VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&ci, nullptr, &instance) != VK_SUCCESS) { std::fprintf(said, "problem=no-vulkan\n"); return 2; }
    uint32_t n = 0; vkEnumeratePhysicalDevices(instance, &n, nullptr); std::vector<VkPhysicalDevice> all(n); vkEnumeratePhysicalDevices(instance, &n, all.data());
    std::string first, driver; bool radv = false;
    for (VkPhysicalDevice d : all) {
        VkPhysicalDeviceDriverProperties how{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES}; VkPhysicalDeviceProperties2 p{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &how, {}}; vkGetPhysicalDeviceProperties2(d, &p);
        if (p.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) continue;
        const bool ours = how.driverID == VK_DRIVER_ID_MESA_RADV; if (!first.empty() && (radv || !ours)) continue;
        first = p.properties.deviceName; driver = how.driverInfo; radv = ours;
    }
    vkDestroyInstance(instance, nullptr);
    std::fprintf(said, "card=%s\ndriver=%s\n", first.c_str(), driver.c_str());
    if (first.empty()) { std::fprintf(said, "problem=no-card\n"); return 2; }
    if (!radv) { std::fprintf(said, "problem=not-radv\n"); return 2; }
    try { nrvk::Context c; c.create(); } catch (const std::exception& e) { std::fprintf(said, "problem=feature %s\n", e.what()); return 2; }
    return 0;
}
static int warm(uint32_t W, uint32_t H) {
    nrvk::Context ctx; ctx.create(); AmdnrDevice dev{}; dev.instance = ctx.instance; dev.physical_device = ctx.physical; dev.device = ctx.device; dev.queue = ctx.queue; dev.queue_family = ctx.family;
    const std::string root = (amdnr::data_dir() / "root").string(), weights = (amdnr::data_dir() / "weights/310.9.16").string();
    const struct { VkFormat format; AmdnrColourSpace space; } kinds[] = {{VK_FORMAT_B8G8R8A8_UNORM, AMDNR_COLOUR_SDR}, {VK_FORMAT_A2B10G10R10_UNORM_PACK32, AMDNR_COLOUR_HDR10}};
    for (const auto& k : kinds) {
        auto image = ctx.image(W, H, k.format, true, true, true); AmdnrContext nr = nullptr; AmdnrConfig cfg{}; const amdnr::Settings s;
        cfg.weights_dir = weights.c_str(); cfg.shaders_dir = root.c_str(); cfg.temporal_cadence = 1; cfg.preset = AMDNR_PRESET_FASTER; cfg.foveated = s.foveated; cfg.passes = 1; cfg.frame_format = k.format;
        if (amdnr_create(&dev, &cfg, W, H, &nr) != AMDNR_OK) { std::fprintf(said, "problem=%s\n", amdnr_last_error(nullptr)); return 2; }
        const AmdnrControls c{1, 203, 1, uint32_t(s.spread), s.pass2_strength, 1}; amdnr_set_controls(nr, &c); const AmdnrFinish finish{0, s.keep_lights ? 1u : 0u}; amdnr_set_finish(nr, &finish);
        AmdnrFrame f{}; f.image = image.handle; f.format = k.format; f.width = W; f.height = H; f.layout_before = f.layout_after = image.layout; f.colour_space = k.space; AmdnrResult r = AMDNR_OK;
        for (int i = 0; i < 4 && r == AMDNR_OK; ++i) ctx.one_shot([&](VkCommandBuffer cmd) { r = amdnr_record_dispatch(nr, cmd, &f); });
        if (r != AMDNR_OK) std::fprintf(said, "problem=%s\n", amdnr_last_error(nr));
        amdnr_destroy(nr); if (r != AMDNR_OK) return 2;
    }
    return 0;
}
int main(int argc, char** argv) try {
    setenv("EVERLIT_DISABLE", "1", 1); said = fdopen(dup(1), "w"); setvbuf(said, nullptr, _IOLBF, 0); dup2(open("/dev/null", O_WRONLY), 1);   // the engine talks on stdout
    uint32_t w = 0, h = 0;
    if (argc == 2 && !std::strcmp(argv[1], "check")) return check();
    if (argc == 3 && !std::strcmp(argv[1], "warm") && std::sscanf(argv[2], "%ux%u", &w, &h) == 2 && w >= 640 && h >= 360) return warm(w, h);
    std::fprintf(said, "usage: everlit-gpu check | warm WxH\n"); return 1;
} catch (const std::exception& e) { std::fprintf(said, "problem=%s\n", e.what()); return 2; }
