// level_test: working sizes and settings over pictures or a film, through the public interface only (tools/levels.py drives it).
//   level_test <W> <H> sdr|pq <pictures.bin: W x H, 4 bytes a pixel, one after the other> match < lines "WxH [NWxNH]"
//   both take model=full, the Full network against its own Native, and root=DIR; strength=0..1
//     each size's answer against the whole network at W x H (Steady off, every frame): the share of its change that is there, picture by picture; out: the answers, raw
//   level_test <W> <H> sdr|pq <film.bin> film [frames=48] [spread=2] [out=FILE] < the same lines
//     the film to and fro with Steady on: mean GPU ms a frame and its parts; out: every frame after it, raw, for one time through the film
#include "amdnr_vk.h"
#include "nrvk.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#include <vector>
#include <fcntl.h>
#include <unistd.h>

int main(int argc, char** argv) try {
    if (argc < 6) { std::fprintf(stderr, "usage: level_test <W> <H> sdr|pq <pictures.bin> match|film [frames=48] [spread=2] [out=FILE] < sizes\n"); return 2; }
    setenv("EVERLIT_STALE_MS", "60000", 0);
    const uint32_t W = uint32_t(atoi(argv[1])), H = uint32_t(atoi(argv[2])); const bool pq = !std::strcmp(argv[3], "pq"), film = !std::strcmp(argv[5], "film"); const size_t n = size_t(W) * H * 4;
    std::map<std::string, std::string> o; for (int i = 6; i < argc; ++i) { const std::string a = argv[i]; const size_t e = a.find('='); o[a.substr(0, e)] = e == std::string::npos ? "" : a.substr(e + 1); }
    const int frames = o.count("frames") ? atoi(o["frames"].c_str()) : 48; const uint32_t spread = o.count("spread") ? uint32_t(atoi(o["spread"].c_str())) : 2;
    std::vector<std::vector<uint8_t>> in; std::ifstream f(argv[4], std::ios::binary);
    for (std::vector<uint8_t> b(n); f.read(reinterpret_cast<char*>(b.data()), std::streamsize(n));) in.push_back(b);
    if (in.empty()) { std::fprintf(stderr, "no picture of %ux%u in %s\n", W, H, argv[4]); return 2; }
    std::FILE* const said = fdopen(dup(1), "w"); dup2(open("/dev/null", O_WRONLY), 1);   // the engine talks on stdout
    nrvk::Context ctx; ctx.create(); const VkFormat fmt = pq ? VK_FORMAT_A2B10G10R10_UNORM_PACK32 : VK_FORMAT_R8G8B8A8_UNORM;
    auto image = ctx.image(W, H, fmt, true, true, true); std::vector<nrvk::Context::Image> src;
    for (const auto& b : in) { src.push_back(ctx.image(W, H, fmt, true, true, false)); ctx.upload(src.back(), b.data(), n); }
    VkImageView view = VK_NULL_HANDLE; VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; v.image = image.handle; v.viewType = VK_IMAGE_VIEW_TYPE_2D; v.format = fmt; v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}; vkCreateImageView(ctx.device, &v, nullptr, &view);
    const std::string home = std::getenv("HOME"), root = o.count("root") ? o["root"] : home + "/.local/share/everlit/root", weights = home + "/.local/share/everlit/weights/310.9.16";
    AmdnrDevice dev{}; dev.instance = ctx.instance; dev.physical_device = ctx.physical; dev.device = ctx.device; dev.queue = ctx.queue; dev.queue_family = ctx.family;
    AmdnrFrame frame{}; frame.image = image.handle; frame.view = view; frame.format = fmt; frame.width = W; frame.height = H; frame.layout_before = frame.layout_after = image.layout; frame.colour_space = pq ? AMDNR_COLOUR_HDR10 : AMDNR_COLOUR_SDR;

    AmdnrContext nr = nullptr;
    const auto start = [&](uint32_t w, uint32_t h, uint32_t nw, uint32_t nh, float steady, uint32_t over) {
        setenv("EVERLIT_WORK_SIZE", (std::to_string(w) + "x" + std::to_string(h)).c_str(), 1); setenv("EVERLIT_FOVEA_SIZE", (std::to_string(nw) + "x" + std::to_string(nh)).c_str(), 1);
        AmdnrConfig cfg{}; cfg.frame_format = fmt; cfg.weights_dir = weights.c_str(); cfg.shaders_dir = root.c_str(); cfg.model_id = o["model"] == "full" ? AMDNR_MODEL_FULL : AMDNR_MODEL_OPT_ULTRA; cfg.temporal_cadence = 1; cfg.preset = AMDNR_PRESET_NATIVE; cfg.foveated = nw != w || nh != h;
        if (amdnr_create(&dev, &cfg, W, H, &nr) != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nullptr));
        const AmdnrControls k{o.count("strength") ? float(atof(o["strength"].c_str())) : 1.0f, 203.0f, steady, over, 0.8f, 1.0f}; if (amdnr_set_controls(nr, &k) != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nr));
        uint32_t gw = 0, gh = 0; amdnr_get_work_extent(nr, &gw, &gh); if (gw != nw || gh != nh) throw std::runtime_error("asked for " + std::to_string(nw) + "x" + std::to_string(nh) + ", runs at " + std::to_string(gw) + "x" + std::to_string(gh));
    };
    const auto show = [&](size_t i) {
        AmdnrResult r = AMDNR_OK;
        ctx.one_shot([&](VkCommandBuffer c) {
            const auto to = [&](VkImage im, VkImageLayout a, VkImageLayout b) { VkImageMemoryBarrier x{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; x.srcAccessMask = x.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; x.oldLayout = a; x.newLayout = b; x.srcQueueFamilyIndex = x.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; x.image = im; x.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &x); };
            to(src[i].handle, src[i].layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); to(image.handle, image.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkImageCopy z{}; z.srcSubresource = z.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; z.extent = {W, H, 1}; vkCmdCopyImage(c, src[i].handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &z);
            to(src[i].handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, src[i].layout); to(image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, image.layout);
            r = amdnr_record_dispatch(nr, c, &frame);
        });
        if (r != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nr));
    };
    const auto answers = [&](uint32_t w, uint32_t h, uint32_t nw, uint32_t nh) {
        start(w, h, nw, nh, 0, 1); std::vector<std::vector<uint8_t>> out;
        for (size_t i = 0; i < in.size(); ++i) { show(i); show(i); out.emplace_back(n); ctx.download(image, out.back().data(), n); }
        amdnr_destroy(nr); return out;
    };
    std::vector<std::vector<uint8_t>> ref; if (!film) ref = answers(W, H, W, H);
    std::ofstream out; if (o.count("out")) out.open(o["out"], std::ios::binary);
    for (std::string line; std::getline(std::cin, line);) {
        uint32_t w = 0, h = 0, nw = 0, nh = 0; const int k = std::sscanf(line.c_str(), "%ux%u %ux%u", &w, &h, &nw, &nh); if (k < 2) continue; if (k < 4) { nw = w; nh = h; }
        std::fprintf(said, "%ux%u %ux%u", w, h, nw, nh);
        if (!film) {
            const auto got = answers(w, h, nw, nh); for (const auto& g : got) if (out.is_open()) out.write(reinterpret_cast<const char*>(g.data()), std::streamsize(n)); out.flush(); std::vector<double> m(in.size()); std::vector<std::thread> work;
            for (size_t i = 0; i < in.size(); ++i) work.emplace_back([&, i] {
                double e = 0, b = 0; const auto px = [&](const std::vector<uint8_t>& p, size_t q, int c) { uint32_t x; std::memcpy(&x, &p[q], 4); return pq ? int(x >> (10 * c) & 1023) : int(x >> (8 * c) & 255); };
                for (size_t q = 0; q < n; q += 4) for (int c = 0; c < 3; ++c) { const int a = px(ref[i], q, c), d = px(got[i], q, c) - a, r = px(in[i], q, c) - a; e += d * d; b += r * r; }
                m[i] = b > 0 ? 100 * (1 - e / b) : 100;
            });
            for (auto& t : work) t.join(); for (const double x : m) std::fprintf(said, " %.2f", x);
        } else {
            start(w, h, nw, nh, 1, spread); double sum = 0, part[5] = {}; const int m = int(in.size()), warm = 14;
            const auto at = [&](int i) { const int r = m > 1 ? i % (2 * m - 2) : 0; return size_t(r < m ? r : 2 * m - 2 - r); };
            for (int i = 0; i < warm + frames; ++i) { show(at(i)); if (i < warm) continue; float p[5]; amdnr_get_last_gpu_split_ms(nr, p); sum += amdnr_get_last_gpu_time_ms(nr); for (int q = 0; q < 5; ++q) part[q] += p[q]; }
            std::fprintf(said, " %.3f", sum / frames); for (const double p : part) std::fprintf(said, " %.3f", p / frames);
            amdnr_destroy(nr);
            if (out.is_open()) { start(w, h, nw, nh, 1, spread); std::vector<uint8_t> b(n); for (size_t i = 0; i < in.size(); ++i) { show(i); ctx.download(image, b.data(), n); out.write(reinterpret_cast<const char*>(b.data()), std::streamsize(n)); } out.flush(); amdnr_destroy(nr); }
        }
        std::fprintf(said, "\n"); std::fflush(said);
    }
    return 0;
} catch (const std::exception& e) { std::fprintf(stderr, "level_test: %s\n", e.what()); return 1; }
