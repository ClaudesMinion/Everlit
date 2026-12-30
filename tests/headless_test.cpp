// headless_test: libamdnr_vk.so on its own device, one frame, no window.
//   headless_test <in.rgba8> <W> <H> [--format f16|rgba8|srgb8|bgra8] [--preset native|high|balanced|fast|fastest]
//                 [--model ultra|performance|quality|experimental|small|full] [--frames N] [--dump-ppm out.ppm]
//                 [--dump-raw out.rgba8] [--root DIR] [--weights DIR]
// Uploads the frame, records amdnr_record_dispatch once per frame (each submitted and waited for), then checks the
// result: finite, changed, the frame's own alpha kept. Prints the work extent and GPU time. Exit 0 = pass.
#include "amdnr_vk.h"
#include "nrvk.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

uint16_t to_half(float f) {
    uint32_t x; std::memcpy(&x, &f, 4);
    const uint32_t sign = (x >> 16) & 0x8000u;
    int e = int((x >> 23) & 0xFF) - 127 + 15;
    uint32_t m = x & 0x7FFFFFu;
    if (e <= 0) return uint16_t(sign);
    if (e >= 31) return uint16_t(sign | 0x7C00u);
    return uint16_t(sign | (uint32_t(e) << 10) | ((m + 0x1000u) >> 13));
}
float from_half(uint16_t h) {
    const int e = (h >> 10) & 0x1F, m = h & 0x3FF;
    float f = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 0x400), e - 25);
    return (h & 0x8000) ? -f : f;
}

std::string arg(int argc, char** argv, const char* name, const char* def) {
    for (int i = 4; i + 1 < argc; ++i) if (!std::strcmp(argv[i], name)) return argv[i + 1];
    return def;
}

}  // namespace

int main(int argc, char** argv) try {
    if (argc < 4) { std::fprintf(stderr, "usage: headless_test <in.rgba8> <W> <H> [options]\n"); return 2; }
    const uint32_t W = uint32_t(atoi(argv[2])), H = uint32_t(atoi(argv[3]));
    std::ifstream file(argv[1], std::ios::binary);
    const std::vector<uint8_t> input((std::istreambuf_iterator<char>(file)), {});
    if (input.size() != size_t(W) * H * 4) { std::fprintf(stderr, "input is not %ux%u RGBA8\n", W, H); return 2; }

    const std::string fmt = arg(argc, argv, "--format", "f16"), preset = arg(argc, argv, "--preset", "balanced"),
                      model = arg(argc, argv, "--model", "ultra");
    const int frames = atoi(arg(argc, argv, "--frames", "1").c_str());
    const std::string home = std::getenv("HOME") ? std::getenv("HOME") : ".";
    const std::string root = arg(argc, argv, "--root", (home + "/.local/share/everlit/root").c_str());
    const std::string weights = arg(argc, argv, "--weights", (home + "/.local/share/everlit/weights/310.9.16").c_str());

    VkFormat format = VK_FORMAT_R16G16B16A16_SFLOAT;
    if (fmt == "rgba8") format = VK_FORMAT_R8G8B8A8_UNORM;
    else if (fmt == "srgb8") format = VK_FORMAT_R8G8B8A8_SRGB;
    else if (fmt == "bgra8") format = VK_FORMAT_B8G8R8A8_UNORM;
    else if (fmt != "f16") { std::fprintf(stderr, "format?\n"); return 2; }
    const bool f16 = format == VK_FORMAT_R16G16B16A16_SFLOAT;

    nrvk::Context ctx;
    ctx.create();
    // a game's frame: sampled + transfer, storage only where the format allows it
    auto image = ctx.image(W, H, format, true, true, f16);
    std::vector<uint8_t> upload;
    if (f16) {
        upload.resize(input.size() * 2);
        auto* h = reinterpret_cast<uint16_t*>(upload.data());
        for (size_t i = 0; i < input.size(); ++i) h[i] = to_half(float(input[i]) / 255.0f);
    } else {
        upload = input;
        if (format == VK_FORMAT_B8G8R8A8_UNORM)
            for (size_t i = 0; i < upload.size(); i += 4) std::swap(upload[i], upload[i + 2]);
    }
    ctx.upload(image, upload.data(), upload.size());

    AmdnrDevice dev{};
    dev.instance = ctx.instance; dev.physical_device = ctx.physical; dev.device = ctx.device;
    dev.queue = ctx.queue; dev.queue_family = ctx.family;
    AmdnrConfig cfg{}; cfg.frame_format = image.format;
    cfg.weights_dir = weights.c_str();
    cfg.shaders_dir = root.c_str();
    cfg.model_id = model == "performance" ? AMDNR_MODEL_OPT_PERFORMANCE : model == "quality" ? AMDNR_MODEL_OPT_QUALITY
                 : model == "experimental" ? AMDNR_MODEL_EXPERIMENTAL : model == "small" ? AMDNR_MODEL_SMALL : model == "full" ? AMDNR_MODEL_FULL : AMDNR_MODEL_OPT_ULTRA;
    cfg.temporal_cadence = 1;
    cfg.preset = preset == "native" ? AMDNR_PRESET_NATIVE : preset == "high" ? AMDNR_PRESET_HIGH
               : preset == "fast" ? AMDNR_PRESET_FAST : preset == "faster" ? AMDNR_PRESET_FASTER : preset == "fastest" ? AMDNR_PRESET_FASTEST : AMDNR_PRESET_BALANCED;
    if (preset.rfind("scale=", 0) == 0) { cfg.preset = AMDNR_PRESET_CUSTOM; cfg.internal_scale = std::stof(preset.substr(6)); }

    AmdnrContext nr = nullptr;
    if (AmdnrResult r = amdnr_create(&dev, &cfg, W, H, &nr); r != AMDNR_OK) {
        std::fprintf(stderr, "amdnr_create: %d %s\n", int(r), amdnr_last_error(nullptr));
        return 1;
    }
    uint32_t ww = 0, wh = 0;
    amdnr_get_work_extent(nr, &ww, &wh);

    AmdnrFrame frame{};
    frame.image = image.handle; frame.format = format; frame.width = W; frame.height = H;
    frame.layout_before = image.layout; frame.layout_after = image.layout;
    std::vector<float> times;
    for (int i = 0; i < frames; ++i) {
        AmdnrResult r = AMDNR_OK;
        // each frame processes the original again
        if (i) ctx.upload(image, upload.data(), upload.size());
        ctx.one_shot([&](VkCommandBuffer cmd) { r = amdnr_record_dispatch(nr, cmd, &frame); });
        if (r != AMDNR_OK) { std::fprintf(stderr, "record: %d %s\n", int(r), amdnr_last_error(nr)); return 1; }
        times.push_back(amdnr_get_last_gpu_time_ms(nr));
    }
    std::vector<uint8_t> out(upload.size());
    ctx.download(image, out.data(), out.size());

    // RGBA8 view of the result
    std::vector<uint8_t> rgba(input.size());
    size_t nonfinite = 0;
    for (size_t i = 0; i < input.size(); ++i) {
        float v;
        if (f16) { v = from_half(reinterpret_cast<const uint16_t*>(out.data())[i]); if (!std::isfinite(v)) ++nonfinite; }
        else v = float(out[i]) / 255.0f;   // BGRA reordered below
        rgba[i] = uint8_t(std::lround(std::fmin(1.0f, std::fmax(0.0f, v)) * 255.0f));
    }
    if (format == VK_FORMAT_B8G8R8A8_UNORM)   // back to RGBA order
        for (size_t i = 0; i < rgba.size(); i += 4) { rgba[i] = out[i + 2]; rgba[i + 1] = out[i + 1]; rgba[i + 2] = out[i]; rgba[i + 3] = out[i + 3]; }
    size_t changed = 0, alpha_kept = 0;
    double diff = 0;
    for (size_t p = 0; p < size_t(W) * H; ++p) {
        bool c = false;
        for (int k = 0; k < 3; ++k) { const int d = int(rgba[4 * p + k]) - int(input[4 * p + k]); c |= d != 0; diff += double(d) * d; }
        changed += c;
        alpha_kept += rgba[4 * p + 3] == input[4 * p + 3];
    }
    const double px = double(W) * H;
    std::printf("frame %ux%u %s | work %ux%u | gpu ms:", W, H, fmt.c_str(), ww, wh);
    for (float t : times) std::printf(" %.2f", t);
    std::printf(" | changed %.1f %% rms %.2f | alpha kept %.1f %% | nonfinite %zu\n", 100.0 * changed / px,
                std::sqrt(diff / (3 * px)), 100.0 * alpha_kept / px, nonfinite);

    const std::string ppm = arg(argc, argv, "--dump-ppm", "");
    if (!ppm.empty()) {
        std::ofstream o(ppm, std::ios::binary);
        o << "P6\n" << W << " " << H << "\n255\n";
        for (size_t p = 0; p < size_t(W) * H; ++p) o.write(reinterpret_cast<const char*>(&rgba[4 * p]), 3);
    }
    const std::string raw = arg(argc, argv, "--dump-raw", "");
    if (!raw.empty()) std::ofstream(raw, std::ios::binary).write(reinterpret_cast<const char*>(rgba.data()), std::streamsize(rgba.size()));

    amdnr_destroy(nr);
    const bool pass = nonfinite == 0 && changed > 0.5 * px && alpha_kept > 0.999 * px;
    std::printf("%s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}
