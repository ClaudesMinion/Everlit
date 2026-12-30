// default_cost: what a player who changed nothing pays, and what each option adds. Settings as the layer passes them on, from its own defaults.
//   default_cost                    the default at 2560x1600, HDR10: GPU ms a frame, start to the first finished frame, GPU memory, against
//                                   tests/default_cost.txt. More than 3 % over: fails. No figures for this machine: says what it measured.
//   default_cost --pin              writes this machine's line
//   default_cost --levels [WxH]    GPU memory and time of every level, of both networks where the Full one is there (EVERLIT_DATA: another folder with root and weights)
//   default_cost --options [WxH] [SECONDS]   every option by itself, turn about with the default
#include "amdnr_vk.h"
#include "nrvk.hpp"
#include "../src/layer/profile.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <vector>
#include <fcntl.h>
#include <unistd.h>
using amdnr::Settings; using Clock = std::chrono::steady_clock;
static double since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }
static uint16_t half(float f) { uint32_t x; std::memcpy(&x, &f, 4); const int e = int(x >> 23 & 255) - 112; return uint16_t((x >> 16 & 0x8000) | (e <= 0 ? 0 : uint32_t(e) << 10 | (x >> 13 & 1023))); }
static std::string first_line(const std::string& p) { std::ifstream f(p); std::string s; std::getline(f, s); return s; }
struct Cost { double ms = 0, start = 0, mb = 0; };

struct Bench {
    uint32_t W, H; nrvk::Context ctx; nrvk::Context::Image image, depth, motion; std::vector<nrvk::Context::Image> film; VkImageView view = VK_NULL_HANDLE; AmdnrDevice dev{}; std::string root, weights;
    static constexpr VkFormat kFormat = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    Bench(uint32_t w, uint32_t h) : W(w), H(h) {   // a made-up scene that moves 6 pixels a frame, so nothing depends on a file
        ctx.create(); image = ctx.image(W, H, kFormat, true, true, true); const size_t n = size_t(W) * H; std::vector<uint32_t> p(n);
        for (uint32_t k = 0; k < 6; ++k) {
            for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) {
                const uint32_t u = x + 6 * k, c = (u / 90 * 7349 + y / 70 * 9151) % 251, s = (u * 2654435761u ^ y * 40503u * 65537u) >> 27; const uint32_t v = 120 + c + s + (y * 160 / H);
                p[size_t(y) * W + x] = std::min(v + c / 4, 700u) | std::min(v, 700u) << 10 | std::min(v + 40 - c / 6, 700u) << 20 | 3u << 30;
            }
            film.push_back(ctx.image(W, H, kFormat, true, true, false)); ctx.upload(film.back(), p.data(), 4 * n);
        }
        VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; v.image = image.handle; v.viewType = VK_IMAGE_VIEW_TYPE_2D; v.format = kFormat; v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}; vkCreateImageView(ctx.device, &v, nullptr, &view);
        dev.instance = ctx.instance; dev.physical_device = ctx.physical; dev.device = ctx.device; dev.queue = ctx.queue; dev.queue_family = ctx.family;
        root = (amdnr::data_dir() / "root").string(); weights = (amdnr::data_dir() / "weights/310.9.16").string();
    }
    void game_data() {
        depth = ctx.image(W, H, VK_FORMAT_R32_SFLOAT, true); motion = ctx.image(W, H, VK_FORMAT_R16G16_SFLOAT, true); std::vector<float> d(size_t(W) * H); std::vector<uint16_t> m(2 * d.size());
        for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) { const size_t i = size_t(y) * W + x; d[i] = (x / 300 + y / 300) % 5 == 0 ? 0.08f : y < H / 6 ? 0.0f : 0.1f / (2 + 30.f * float(H - y) / float(H)); m[2 * i] = half(6.0f / float(W)); }
        ctx.upload(depth, d.data(), 4 * d.size()); ctx.upload(motion, m.data(), 4 * d.size());
    }
    double used() const {
        VkPhysicalDeviceMemoryBudgetPropertiesEXT b{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT}; VkPhysicalDeviceMemoryProperties2 p{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2, &b, {}}; vkGetPhysicalDeviceMemoryProperties2(ctx.physical, &p);
        double s = 0; for (uint32_t i = 0; i < p.memoryProperties.memoryHeapCount; ++i) s += double(b.heapUsage[i]); return s / (1 << 20);
    }
    Cost run(const Settings& s, bool data, int warm, int frames) {
        static constexpr AmdnrPreset kPreset[] = {AMDNR_PRESET_NATIVE, AMDNR_PRESET_HIGH, AMDNR_PRESET_BALANCED, AMDNR_PRESET_FASTER, AMDNR_PRESET_FASTEST};
        const double before = used(); const auto t0 = Clock::now(); AmdnrContext nr = nullptr; Cost c;
        AmdnrConfig cfg{}; cfg.weights_dir = weights.c_str(); cfg.shaders_dir = root.c_str(); cfg.model_id = s.full ? AMDNR_MODEL_FULL : AMDNR_MODEL_OPT_ULTRA; cfg.temporal_cadence = 1; cfg.preset = kPreset[s.quality]; cfg.foveated = s.foveated; cfg.passes = uint32_t(s.passes); cfg.pass2_performance = s.pass2_performance; cfg.frame_format = kFormat; cfg.game_data = data;
        if (amdnr_create(&dev, &cfg, W, H, &nr) != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nullptr));
        const auto ok = [&](AmdnrResult r) { if (r != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nr)); };
        const AmdnrControls k{s.strength, s.paper_white, s.steady ? 1.0f : 0.0f, uint32_t(s.spread), s.pass2_strength, s.pass2_colours ? 1.0f : 0.0f}; ok(amdnr_set_controls(nr, &k));
        const AmdnrLook look{AmdnrStyle(s.style), s.light, s.detail, s.skin, s.colour}; ok(amdnr_set_look(nr, &look)); ok(amdnr_set_hud(nr, s.hud ? s.hud + 1 : 0)); ok(amdnr_set_sharpen(nr, s.sharpen)); const AmdnrFinish finish{s.grain, s.keep_lights ? 1u : 0u}; ok(amdnr_set_finish(nr, &finish));
        AmdnrFrame f{}; f.image = image.handle; f.view = view; f.format = kFormat; f.width = W; f.height = H; f.layout_before = f.layout_after = image.layout; f.colour_space = AMDNR_COLOUR_HDR10;
        for (int i = 0; i < warm + frames; ++i) {
            if (data) { const bool d = s.edge_guard > 0 || s.sky < 1 || s.distance < 1 || s.subject > 1; AmdnrGameData g{}; if (d) { g.depth = depth.view; g.depth_layout = depth.layout; } g.edge_guard = s.edge_guard; g.sky_less = 1 - s.sky; g.far_less = 1 - s.distance; g.near_more = s.subject - 1; g.far_from = 3;
                if (s.game_motion) { g.motion = motion.view; g.motion_layout = motion.layout; g.motion_x = g.motion_y = 1; g.game_motion = 1; } ok(amdnr_set_game_data(nr, &g)); }
            auto& from = film[size_t(i) % film.size()]; AmdnrResult r = AMDNR_OK;
            ctx.one_shot([&](VkCommandBuffer cmd) {
                const auto to = [&](VkImage im, VkImageLayout a, VkImageLayout b) { VkImageMemoryBarrier x{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; x.srcAccessMask = x.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; x.oldLayout = a; x.newLayout = b; x.srcQueueFamilyIndex = x.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; x.image = im; x.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &x); };
                to(from.handle, from.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); to(image.handle, image.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkImageCopy z{}; z.srcSubresource = z.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; z.extent = {W, H, 1}; vkCmdCopyImage(cmd, from.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &z);
                to(from.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, from.layout); to(image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, image.layout); r = amdnr_record_dispatch(nr, cmd, &f);
            });
            ok(r); if (i == 0) c.start = since(t0); if (i >= warm) c.ms += amdnr_get_last_gpu_time_ms(nr) / frames;
        }
        c.mb = used() - before; amdnr_destroy(nr); return c;
    }
};

int main(int argc, char** argv) try {
    setenv("EVERLIT_DISABLE", "1", 1); const bool once = argc > 1 && !std::strcmp(argv[1], "--once"), pin = argc > 1 && !std::strcmp(argv[1], "--pin"), options = argc > 1 && !std::strcmp(argv[1], "--options"), levels = argc > 1 && !std::strcmp(argv[1], "--levels");
    std::FILE* const said = fdopen(dup(1), "w"); if (once || options || levels) dup2(open("/dev/null", O_WRONLY), 1);   // the engine talks on stdout
    if (once) { Bench b(2560, 1600); const Cost c = b.run(Settings(), false, 20, 120); std::fprintf(said, "%.4f %.2f %.2f\n", c.ms, c.start, c.mb); std::fflush(said); return 0; }
    if (levels) {
        uint32_t W = 2560, H = 1600; if (argc > 2) std::sscanf(argv[2], "%ux%u", &W, &H); Bench b(W, H);
        for (const bool full : {false, true}) for (int q = 0; q < 5; ++q) {
            uint32_t good = 1; if (full) amdnr_get_full_extent(q == 4 ? AMDNR_PRESET_FASTEST : AMDNR_PRESET_NATIVE, 0, W, H, nullptr, nullptr, &good);
            if (!good || (full && !amdnr::full_here())) continue;
            Settings s; s.quality = q; s.full = full; const Cost c = b.run(s, false, 8, 16); std::fprintf(said, "%-9s %-18s %7.0f MB %6.2f ms\n", full ? "Full" : "Efficient", amdnr::kQuality[q], c.mb, c.ms); std::fflush(said);
        }
        return 0;
    }
    if (options) {
        uint32_t W = 2560, H = 1600; if (argc > 2) std::sscanf(argv[2], "%ux%u", &W, &H); const double seconds = argc > 3 ? atof(argv[3]) : 50; Bench b(W, H); b.game_data();
        struct Option { const char* name; std::function<void(Settings&)> set; bool data; }; const auto same = [](Settings&) {};
        const std::vector<Option> all = {{"Default", same, false}, {"All per frame", [](Settings& s) { s.spread = 1; }, false}, {"Steady lighting off", [](Settings& s) { s.steady = false; }, false}, {"Protect HUD off", [](Settings& s) { s.hud = 0; }, false}, {"Protect HUD, all of it", [](Settings& s) { s.hud = 2; }, false},
            {"Style Natural", [](Settings& s) { s.style = 1; s.detail = s.skin = amdnr::kStyleDetail[1]; }, false}, {"Style Cinematic", [](Settings& s) { s.style = 2; }, false}, {"Light, details, colour moved", [](Settings& s) { s.light = 1.3f; s.detail = 0.8f; s.skin = 0.5f; s.colour = 0.5f; s.strength = 0.8f; }, false},
            {"Sharpen 30 %", [](Settings& s) { s.sharpen = 0.3f; }, false}, {"Grain", [](Settings& s) { s.grain = 0.5f; }, false}, {"Highlights off", [](Settings& s) { s.keep_lights = false; }, false}, {"Grain, Highlights off", [](Settings& s) { s.grain = 0.5f; s.keep_lights = false; }, false},
            {"2 passes", [](Settings& s) { s.passes = 2; }, false}, {"2 passes, Multi-Pass Performance", [](Settings& s) { s.passes = 2; s.pass2_performance = true; }, false},
            {"Game motion (game data on)", same, true}, {"+ Edge guard", [](Settings& s) { s.edge_guard = 1; }, true}, {"+ Sky", [](Settings& s) { s.sky = 0.5f; }, true}, {"+ Distance", [](Settings& s) { s.distance = 0.5f; }, true}, {"+ Subject", [](Settings& s) { s.subject = 1.5f; }, true}, {"1/3 per frame, Game motion", [](Settings& s) { s.spread = 3; }, true}, {"1/4 per frame, Game motion", [](Settings& s) { s.spread = 4; }, true}};
        std::vector<std::vector<double>> ms(all.size()); std::vector<double> mb(all.size()); const auto t0 = Clock::now();
        for (int round = 0; round < 3 || since(t0) < 1000 * seconds; ++round) for (size_t j = 0; j < all.size(); ++j) { const size_t i = round % 2 ? all.size() - 1 - j : j; Settings s; all[i].set(s); const Cost c = b.run(s, all[i].data, 24, 48); ms[i].push_back(c.ms); mb[i] = c.mb; }
        const auto mid = [](std::vector<double> v) { std::sort(v.begin(), v.end()); return (v[v.size() / 2] + v[(v.size() - 1) / 2]) / 2; }; const double base = mid(ms[0]);
        std::fprintf(said, "%ux%u HDR10, Performance, 1/2, %zu rounds, median\n| Option | GPU ms a frame | more | GPU memory |\n| --- | --- | --- | --- |\n", W, H, ms[0].size());
        for (size_t i = 0; i < all.size(); ++i) std::fprintf(said, "| %s | %.2f | %+.2f | %.0f MB |\n", all[i].name, mid(ms[i]), mid(ms[i]) - base, mb[i]);
        return 0;
    }
    std::string gpu, driver; { nrvk::Context ctx; dup2(open("/dev/null", O_WRONLY), 1); ctx.create(); VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(ctx.physical, &p); gpu = p.deviceName; driver = std::to_string(VK_VERSION_MAJOR(p.driverVersion)) + "." + std::to_string(VK_VERSION_MINOR(p.driverVersion)) + "." + std::to_string(VK_VERSION_PATCH(p.driverVersion)); }
    const std::string machine = first_line("/sys/class/dmi/id/product_name") + "|" + gpu, profile = first_line("/sys/firmware/acpi/platform_profile"); bool mains = true; std::error_code ec; int busy = 0;
    for (const auto& i : std::filesystem::directory_iterator("/sys/class/power_supply", ec)) if (first_line(i.path() / "type") == "Mains") mains = first_line(i.path() / "online") != "0";
    usleep(2500000);   // what ran just before is still in the reading
    for (const auto& i : std::filesystem::directory_iterator("/sys/class/drm", ec)) if (const std::string s = first_line(i.path() / "device/gpu_busy_percent"); !s.empty()) busy = std::max(busy, atoi(s.c_str()));
    Cost want; std::string was; { std::ifstream f(DEFAULT_COST_FIGURES); for (std::string l; std::getline(f, l);) if (l.rfind(machine + "|", 0) == 0) { char d[64] = ""; if (std::sscanf(l.c_str() + machine.size() + 1, "%63[^|]|%lf|%lf|%lf", d, &want.ms, &want.start, &want.mb) == 4) was = d; } }
    if (!mains || profile != "performance" || busy > 30) { std::fprintf(said, "not measured: it takes mains power, the performance profile and an idle GPU (%s, %s, %d %% busy)\n", mains ? "mains" : "battery", profile.c_str(), busy); return 77; }
    Cost best{1e9, 1e9, 1e9}; const auto over = [&] { return best.ms > 1.03 * want.ms || best.start > 1.03 * want.start || best.mb > 1.03 * want.mb; };
    for (int i = 0; i < (pin ? 12 : was.empty() ? 5 : 15) && (i < 5 || pin || over()); ++i) {   // a process each, as a game starts it; the best, for nothing makes it faster than it is
        std::FILE* p = popen(("'" + std::string(argv[0]) + "' --once 2>/dev/null").c_str(), "r"); Cost c; if (!p || std::fscanf(p, "%lf %lf %lf", &c.ms, &c.start, &c.mb) != 3) { if (p) pclose(p); std::fprintf(said, "it did not run\n"); return 1; } pclose(p);
        best = {std::min(best.ms, c.ms), std::min(best.start, c.start), std::min(best.mb, c.mb)};
    }
    std::fprintf(said, "%s, driver %s\n%-28s%10s%10s\n%-28s%10.3f%10.3f\n%-28s%10.1f%10.1f\n%-28s%10.1f%10.1f\n", machine.c_str(), driver.c_str(), "", "now", "pinned", "GPU ms a frame", best.ms, want.ms, "ms to the first frame", best.start, want.start, "MB of GPU memory", best.mb, want.mb);
    if (pin) {
        std::vector<std::string> keep; { std::ifstream f(DEFAULT_COST_FIGURES); for (std::string l; std::getline(f, l);) if (l.rfind(machine + "|", 0)) keep.push_back(l); }
        std::ofstream f(DEFAULT_COST_FIGURES); if (keep.empty()) f << "# What the defaults cost (tests/default_cost.cpp): 2560x1600, HDR10, Performance, 1/2. machine|GPU|driver|GPU ms a frame|ms to the first frame|MB of GPU memory\n"; for (const auto& l : keep) f << l << "\n";
        char t[96]; std::snprintf(t, sizeof t, "|%s|%.3f|%.1f|%.1f\n", driver.c_str(), best.ms, best.start, best.mb); f << machine << t; return 0;
    }
    if (was.empty()) { std::fprintf(said, "no figures for this machine: reported only\n"); return 0; }
    if (over()) { std::fprintf(said, "more than 3 %% over%s\n", was == driver ? "" : (", with another driver than the figures' (" + was + ")").c_str()); return 1; }
    std::fprintf(said, "ok\n"); return 0;
} catch (const std::exception& e) { std::fprintf(stderr, "default_cost: %s\n", e.what()); return 1; }
