// size_test: how close to the native answer the network comes at given work extents, over several pictures, and its time.
//   size_test <W> <H> <pictures, comma separated: W x H RGBA8> < lines "WxH [NWxNH]"   work extent, foveated extent
// Prints per line: the extents, median GPU ms of a whole frame, all pictures together, their middles together, mean and worst share of native's change, then each picture's.
#include "amdnr_vk.h"
#include "nrvk.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

int main(int argc, char** argv) try {
    if (argc < 4) { std::fprintf(stderr, "usage: size_test <W> <H> <a.rgba8,b.rgba8,..> < sizes\n"); return 2; }
    setenv("AMDNR_STALE_MS", "60000", 0);
    const uint32_t W = uint32_t(atoi(argv[1])), H = uint32_t(atoi(argv[2])); const size_t n = size_t(W) * H * 4;
    std::vector<std::vector<uint8_t>> in, ref;
    std::stringstream names(argv[3]);
    for (std::string f; std::getline(names, f, ',');) {
        std::ifstream s(f, std::ios::binary); in.emplace_back((std::istreambuf_iterator<char>(s)), std::istreambuf_iterator<char>());
        if (in.back().size() != n) { std::fprintf(stderr, "%s is not %ux%u RGBA8\n", f.c_str(), W, H); return 2; }
    }
    nrvk::Context ctx; ctx.create();
    auto image = ctx.image(W, H, VK_FORMAT_R8G8B8A8_UNORM, true, true, false);
    const std::string home = std::getenv("HOME"), root = home + "/.local/share/amdnr/root", weights = home + "/.local/share/amdnr/weights/310.9.16";
    AmdnrDevice dev{}; dev.instance = ctx.instance; dev.physical_device = ctx.physical; dev.device = ctx.device; dev.queue = ctx.queue; dev.queue_family = ctx.family;
    AmdnrFrame frame{}; frame.image = image.handle; frame.format = VK_FORMAT_R8G8B8A8_UNORM; frame.width = W; frame.height = H; frame.layout_before = frame.layout_after = image.layout;
    // every picture's answer at this size; the median time of the frames after the first picture
    const auto run = [&](AmdnrModel model, uint32_t w, uint32_t h, uint32_t nw, uint32_t nh, float& ms) {
        const std::string a = std::to_string(w) + "x" + std::to_string(h), b = std::to_string(nw) + "x" + std::to_string(nh);
        setenv("AMDNR_WORK_SIZE", a.c_str(), 1); setenv("AMDNR_FOVEA_SIZE", b.c_str(), 1);
        AmdnrConfig cfg{}; cfg.frame_format = VK_FORMAT_R8G8B8A8_UNORM; cfg.weights_dir = weights.c_str(); cfg.shaders_dir = root.c_str(); cfg.model_id = model; cfg.temporal_cadence = 1;
        cfg.preset = AMDNR_PRESET_NATIVE; cfg.foveated = nw != w || nh != h;
        AmdnrContext nr = nullptr;
        if (amdnr_create(&dev, &cfg, W, H, &nr) != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nullptr));
        std::vector<std::vector<uint8_t>> out; std::vector<float> t;
        for (size_t i = 0; i < in.size(); ++i) for (int k = 0; k < 2; ++k) {
            ctx.upload(image, in[i].data(), n);
            AmdnrResult r = AMDNR_OK;
            ctx.one_shot([&](VkCommandBuffer cmd) { r = amdnr_record_dispatch(nr, cmd, &frame); });
            if (r != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nr));
            if (i) t.push_back(amdnr_get_last_gpu_time_ms(nr));
            if (k == 1) { out.emplace_back(n); ctx.download(image, out.back().data(), n); }
        }
        amdnr_destroy(nr);
        if (t.empty()) t.push_back(0);
        std::nth_element(t.begin(), t.begin() + t.size() / 2, t.end()); ms = t[t.size() / 2];
        return out;
    };
    // the reference: native, unless that extent itself answers oddly (2560x1440 has no zero padding: AMDNR_REF_SIZE=2352x1328)
    uint32_t rw = W, rh = H;
    if (const char* x = std::getenv("AMDNR_REF_SIZE")) std::sscanf(x, "%ux%u", &rw, &rh);
    float ms = 0; ref = run(AMDNR_MODEL_OPT_ULTRA, rw, rh, rw, rh, ms);
    std::printf("native %ux%u %.2f\n", rw, rh, ms); std::fflush(stdout);
    for (std::string line; std::getline(std::cin, line);) {
        uint32_t w = 0, h = 0, nw = 0, nh = 0; const int k = std::sscanf(line.c_str(), "%ux%u %ux%u", &w, &h, &nw, &nh);
        if (k < 2) continue;
        if (k < 4) { nw = w; nh = h; }
        const auto out = run(AMDNR_MODEL_OPT_ULTRA, w, h, nw, nh, ms);
        std::string each; double mean = 0, worst = 1e9, all = 0, base = 0, me = 0, mb = 0;
        for (size_t i = 0; i < in.size(); ++i) {
            double e = 0, b = 0;
            for (size_t p = 0; p < n; ++p) { if (p % 4 == 3) continue; const double r = double(ref[i][p]) - in[i][p], d = double(out[i][p]) - ref[i][p]; e += d * d; b += r * r;
                const size_t x = p / 4 % W, y = p / 4 / W;
                if (x > W * 3 / 10 && x < W * 7 / 10 && y > H * 3 / 10 && y < H * 7 / 10) { me += d * d; mb += r * r; } }
            all += e; base += b; const double s = 100 * (1 - e / b); mean += s / double(in.size()); worst = std::min(worst, s);
            char c[16]; std::snprintf(c, sizeof c, " %.1f", s); each += c;
        }
        std::printf("size %ux%u %ux%u %.2f %.1f %.1f %.1f %.1f |%s\n", w, h, nw, nh, ms, 100 * (1 - all / base), 100 * (1 - me / mb), mean, worst, each.c_str()); std::fflush(stdout);
    }
    return 0;
} catch (const std::exception& e) { std::fprintf(stderr, "size_test: %s\n", e.what()); return 1; }
