// look_test: pictures through the network at several looks (amdnr_set_look), one context for all of them.
//   look_test <W> <H> <root> <preset 1..6> <a.rgba8,b.rgba8,..> <out dir> [model] < lines "name style light detail skin colour [sharpen 0..1, 1: only the network's detail]"
// A picture of 8 bytes a pixel is HDR10 in RGBA16F (all of them then), and so is its answer.
// Each frame is worked on alone, by the path a game takes with Steady lighting on, twice; the second answer goes to <out dir>/<picture>_<name>.rgba8.
// Prints each look's median GPU ms, mean change of the pictures (codes of 255) and change against the first look.
#include "amdnr_vk.h"
#include "nrvk.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

int main(int argc, char** argv) try {
    if (argc < 7) { std::fprintf(stderr, "usage: look_test W H root preset pictures out < looks\n"); return 2; }
    setenv("EVERLIT_STALE_MS", "0", 0);   // nothing carried over from the picture before
    const uint32_t W = uint32_t(atoi(argv[1])), H = uint32_t(atoi(argv[2])); size_t n = size_t(W) * H * 4; bool hdr = false;
    std::vector<std::vector<uint8_t>> in; std::stringstream names(argv[5]);
    for (std::string f; std::getline(names, f, ',');) {
        std::ifstream s(f, std::ios::binary); in.emplace_back((std::istreambuf_iterator<char>(s)), std::istreambuf_iterator<char>());
        if (in.size() == 1 && in.back().size() == 2 * n) { n *= 2; hdr = true; }
        if (in.back().size() != n) { std::fprintf(stderr, "%s is not %ux%u RGBA8\n", f.c_str(), W, H); return 2; }
    }
    nrvk::Context ctx; ctx.create();
    const VkFormat format = hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
    auto image = ctx.image(W, H, format, true, true, hdr);
    AmdnrDevice dev{}; dev.instance = ctx.instance; dev.physical_device = ctx.physical; dev.device = ctx.device; dev.queue = ctx.queue; dev.queue_family = ctx.family;
    AmdnrFrame frame{}; frame.image = image.handle; frame.format = format; if (hdr) frame.colour_space = AMDNR_COLOUR_HDR10; frame.width = W; frame.height = H; frame.layout_before = frame.layout_after = image.layout;
    const std::string weights = std::string(std::getenv("HOME")) + "/.local/share/everlit/weights/310.9.16";
    AmdnrConfig cfg{}; cfg.frame_format = format; cfg.weights_dir = weights.c_str(); cfg.shaders_dir = argv[3]; cfg.temporal_cadence = 1; cfg.preset = AmdnrPreset(atoi(argv[4])); if (argc > 7) cfg.model_id = AmdnrModel(atoi(argv[7]));
    AmdnrContext nr = nullptr;
    if (amdnr_create(&dev, &cfg, W, H, &nr) != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nullptr));
    AmdnrControls k{}; k.strength = 1; k.paper_white_nits = 203; k.steady = 1; k.spread = 1; amdnr_set_controls(nr, &k);
    std::vector<std::vector<uint8_t>> first;
    for (std::string line; std::getline(std::cin, line);) {
        std::istringstream s(line); std::string name; int style = 0, sharp_detail = 0; float sharp = 0; AmdnrLook l{};
        if (!(s >> name >> style >> l.light >> l.detail >> l.skin >> l.colour)) continue;
        l.style = AmdnrStyle(style); s >> sharp >> sharp_detail; amdnr_set_sharpen(nr, sharp, sharp_detail);
        if (amdnr_set_look(nr, &l) != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nr));
        std::vector<float> t; double change = 0, against = 0;
        for (size_t i = 0; i < in.size(); ++i) {
            for (int r = 0; r < 2; ++r) {
                ctx.upload(image, in[i].data(), n); AmdnrResult e = AMDNR_OK;
                ctx.one_shot([&](VkCommandBuffer cmd) { e = amdnr_record_dispatch(nr, cmd, &frame); });
                if (e != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nr));
                t.push_back(amdnr_get_last_gpu_time_ms(nr));
            }
            std::vector<uint8_t> out(n); ctx.download(image, out.data(), n);
            if (first.size() <= i) first.push_back(out);
            if (!hdr) for (size_t p = 0; p < n; ++p) if (p % 4 < 3) { change += std::abs(int(out[p]) - in[i][p]); against += std::abs(int(out[p]) - first[i][p]); }
            std::ofstream(std::string(argv[6]) + "/" + std::to_string(i) + "_" + name + ".rgba8", std::ios::binary).write(reinterpret_cast<const char*>(out.data()), std::streamsize(n));
        }
        std::nth_element(t.begin(), t.begin() + t.size() / 2, t.end());
        const double all = double(n) * 0.75 * double(in.size());
        std::printf("%-12s %6.2f ms  change %.2f  against the first %.2f\n", name.c_str(), t[t.size() / 2], change / all, against / all); std::fflush(stdout);
    }
    amdnr_destroy(nr);
    return 0;
} catch (const std::exception& e) { std::fprintf(stderr, "look_test: %s\n", e.what()); return 1; }
