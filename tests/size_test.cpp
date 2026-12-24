// size_test: how close to the native answer the network comes at given work extents, over several pictures, and its time.
//   size_test <W> <H> <pictures, comma separated: W x H RGBA8> < lines "WxH [NWxNH]"   work extent, foveated extent
// Prints per line: the extents, median GPU ms of a whole frame, the share of native's change over all pictures, what is missing of it and
// what is wrong, the pictures' middles, mean and worst, pixels wrong enough to see, then each picture's match/such pixels.
#include "amdnr_vk.h"
#include "nrvk.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

int main(int argc, char** argv) try {
    if (argc < 4) { std::fprintf(stderr, "usage: size_test <W> <H> <a.rgba8,b.rgba8,..> < sizes\n"); return 2; }
    setenv("EVERLIT_STALE_MS", "60000", 0);
    const uint32_t W = uint32_t(atoi(argv[1])), H = uint32_t(atoi(argv[2])); const size_t n = size_t(W) * H * 4;
    std::vector<std::vector<uint8_t>> in, ref;
    std::stringstream names(argv[3]);
    for (std::string f; std::getline(names, f, ',');) {
        std::ifstream s(f, std::ios::binary); in.emplace_back((std::istreambuf_iterator<char>(s)), std::istreambuf_iterator<char>());
        if (in.back().size() != n) { std::fprintf(stderr, "%s is not %ux%u RGBA8\n", f.c_str(), W, H); return 2; }
    }
    nrvk::Context ctx; ctx.create();
    auto image = ctx.image(W, H, VK_FORMAT_R8G8B8A8_UNORM, true, true, false);
    const std::string home = std::getenv("HOME"), root = home + "/.local/share/everlit/root", weights = home + "/.local/share/everlit/weights/310.9.16";
    AmdnrDevice dev{}; dev.instance = ctx.instance; dev.physical_device = ctx.physical; dev.device = ctx.device; dev.queue = ctx.queue; dev.queue_family = ctx.family;
    AmdnrFrame frame{}; frame.image = image.handle; frame.format = VK_FORMAT_R8G8B8A8_UNORM; frame.width = W; frame.height = H; frame.layout_before = frame.layout_after = image.layout;
    // every picture's answer at this size; the median time of the frames after the first picture
    const auto run = [&](AmdnrModel model, uint32_t w, uint32_t h, uint32_t nw, uint32_t nh, float& ms) {
        const std::string a = std::to_string(w) + "x" + std::to_string(h), b = std::to_string(nw) + "x" + std::to_string(nh);
        setenv("EVERLIT_WORK_SIZE", a.c_str(), 1); setenv("EVERLIT_FOVEA_SIZE", b.c_str(), 1);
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
    // Or another preset, to see how close a size comes to it: "1280x800 1088x672" is Fast, Foveated
    uint32_t rw = W, rh = H, rnw = 0, rnh = 0;
    if (const char* x = std::getenv("EVERLIT_REF_SIZE")) std::sscanf(x, "%ux%u %ux%u", &rw, &rh, &rnw, &rnh);
    if (!rnw || !rnh) { rnw = rw; rnh = rh; }
    float ms = 0; ref = run(AMDNR_MODEL_OPT_ULTRA, rw, rh, rnw, rnh, ms);
    std::printf("native %ux%u %ux%u %.2f\n", rw, rh, rnw, rnh, ms); std::fflush(stdout);
    for (std::string line; std::getline(std::cin, line);) {
        uint32_t w = 0, h = 0, nw = 0, nh = 0; const int k = std::sscanf(line.c_str(), "%ux%u %ux%u", &w, &h, &nw, &nh);
        if (k < 2) continue;
        if (k < 4) { nw = w; nh = h; }
        const auto out = run(AMDNR_MODEL_OPT_ULTRA, w, h, nw, nh, ms);
        if (const char* dir = std::getenv("SIZE_TEST_DUMP")) for (size_t i = 0; i < in.size(); ++i)   // each answer, W x H RGBA8
            std::ofstream(std::string(dir) + "/" + std::to_string(w) + "_" + std::to_string(nw) + "_" + std::to_string(i), std::ios::binary).write(reinterpret_cast<const char*>(out[i].data()), std::streamsize(n));
        // Of native's change: what is missing, and what is there that native does not do (too much of it, another colour, the other
        // way). Per pixel, with a = the share of native's change that is there: missing (1 - a)^2 below 1, all else wrong. The two
        // and the match add up to 100. loud: pixels wrong by more than 8 codes of 255.
        struct Score { double e = 0, b = 0, me = 0, mb = 0, mm = 0, mw = 0, miss = 0, wrong = 0, loud = 0; };
        std::vector<Score> got(in.size()); std::vector<std::thread> work; std::atomic<size_t> next{0};
        for (int k = 0; k < 8; ++k) work.emplace_back([&] { for (size_t i; (i = next++) < in.size();) {
            Score& s = got[i];
            for (size_t p = 0; p < n; p += 4) {
                double rr = 0, dr = 0, ee = 0;
                for (int c = 0; c < 3; ++c) { const double r = double(ref[i][p + c]) - in[i][p + c], d = double(out[i][p + c]) - in[i][p + c]; rr += r * r; dr += d * r; ee += (d - r) * (d - r); }
                const double a = rr > 0 ? dr / rr : 1.0, miss = a >= 1 ? 0.0 : a > 0 ? (1 - a) * (1 - a) * rr : rr, wrong = std::max(0.0, ee - miss);
                s.e += ee; s.b += rr; s.miss += miss; s.wrong += wrong; s.loud += wrong > 3 * 64;
                const size_t x = p / 4 % W, y = p / 4 / W;
                if (x > W * 3 / 10 && x < W * 7 / 10 && y > H * 3 / 10 && y < H * 7 / 10) { s.me += ee; s.mb += rr; s.mm += miss; s.mw += wrong; }
            }
        } });
        for (std::thread& k : work) k.join();
        std::string each; double mean = 0, worst = 1e9, loudest = 0; Score a;
        for (const Score& s : got) {
            a.e += s.e; a.b += s.b; a.me += s.me; a.mb += s.mb; a.mm += s.mm; a.mw += s.mw; a.miss += s.miss; a.wrong += s.wrong; a.loud += s.loud;
            const double m = 100 * (1 - s.e / s.b), l = 400 * s.loud / double(n); mean += m / double(in.size()); worst = std::min(worst, m); loudest = std::max(loudest, l);
            char c[24]; std::snprintf(c, sizeof c, " %.1f/%.1f", m, l); each += c;
        }
        std::printf("size %ux%u %ux%u %.2f ms  match %.1f missing %.1f wrong %.1f | middle %.1f missing %.1f wrong %.1f, rest %.1f | mean %.1f worst %.1f | loud %.2f %% worst %.2f %% |%s\n", w, h, nw, nh, ms, 100 * (1 - a.e / a.b),
                    100 * a.miss / a.b, 100 * a.wrong / a.b, 100 * (1 - a.me / a.mb), 100 * a.mm / a.mb, 100 * a.mw / a.mb, 100 * (1 - (a.e - a.me) / (a.b - a.mb)), mean, worst, 400 * a.loud / double(n) / double(in.size()), loudest, each.c_str()); std::fflush(stdout);
    }
    return 0;
} catch (const std::exception& e) { std::fprintf(stderr, "size_test: %s\n", e.what()); return 1; }
