// chain_test: the player's own settings (half per frame, foveated, steady lighting), frame after frame, no window.
//   chain_test <in.rgba8> <W> <H> [--preset ..] [--frames N] [--two 1|2|3 passes] [--perf 0|1] [--strength2 0..1] [--full 1: whole network every frame]
//              [--pan N: slides the picture and measures what still jumps] [--toggle 1: changes every setting mid-run] [--dump-raw out]
//              [--look style 0..2,light,detail,skin,colour] [--steady 0|1] [--spread 1|2] [--foveated 0|1] [--dump-frames out [--last 12]: the last frames, RGBA16F]
//              [--flash x,y: from frame 24 on a burst of blue muzzle flashes there (0..1 of the frame), HDR10 in RGBA16F; dump with --last 16]
//              [--memory 1: MB the driver holds at the end]
//              [--passes N: that many separate contexts in a row, for comparison]
// Exit 0: the result is finite, changed, and keeps the frame's own alpha.
#include "amdnr_vk.h"
#include "nrvk.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <iterator>
#include <string>
#include <thread>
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

// The picture as an HDR10 frame (white 203 nits) with a muzzle flash of `power` at (fx, fy): blue light on what is near, a glow, a white core
std::vector<uint8_t> flash_frame(const std::vector<uint8_t>& in, uint32_t W, uint32_t H, float fx, float fy, float power) {
    std::vector<uint8_t> out(in.size() * 2); auto* o = reinterpret_cast<uint16_t*>(out.data());
    float lin[256]; for (int i = 0; i < 256; ++i) { const float v = float(i) / 255.0f; lin[i] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
    std::vector<uint16_t> pq(65536);   // of nits, by its square root over 0 .. 2000
    for (int i = 0; i < 65536; ++i) { const float s = float(i) / 65535.0f, y = std::pow(s * s * 0.2f, 2610.0f / 16384.0f); pq[size_t(i)] = to_half(std::pow((0.8359375f + 18.8515625f * y) / (1.0f + 18.6875f * y), 78.84375f)); }
    const auto rows = [&](uint32_t y0, uint32_t y1) {
        for (uint32_t y = y0; y < y1; ++y) for (uint32_t x = 0; x < W; ++x) {
            const size_t i = 4 * (size_t(y) * W + x);
            const float dx = (float(x) - fx * float(W)) / float(H), dy = (float(y) - fy * float(H)) / float(H), d = dx * dx + dy * dy;
            const float light = power * 6.0f / (1.0f + d * 90.0f), glow = power * 0.05f * std::exp(-d * 40.0f), core = d < 0.0016f * power ? 4.0f * power : 0.0f;
            const float tint[3] = {0.35f, 0.45f, 1.0f}; float c[3];
            for (int k = 0; k < 3; ++k) c[k] = 203.0f * (lin[in[i + size_t(k)]] * (1.0f + light * tint[k]) + glow * tint[k] + core);
            const float m[3] = {0.6274f * c[0] + 0.3293f * c[1] + 0.0433f * c[2], 0.0691f * c[0] + 0.9195f * c[1] + 0.0114f * c[2], 0.0164f * c[0] + 0.0880f * c[1] + 0.8956f * c[2]};
            for (int k = 0; k < 3; ++k) o[i + size_t(k)] = pq[size_t(std::fmin(1.0f, std::sqrt(m[k] / 2000.0f)) * 65535.0f)];
            o[i + 3] = 0x3C00;
        }
    };
    std::vector<std::thread> t; for (uint32_t k = 0; k < 8; ++k) t.emplace_back(rows, H * k / 8, H * (k + 1) / 8);
    for (std::thread& k : t) k.join();
    return out;
}

std::string arg(int argc, char** argv, const char* name, const char* def) {
    for (int i = 4; i + 1 < argc; ++i) if (!std::strcmp(argv[i], name)) return argv[i + 1];
    return def;
}

}  // namespace

static AmdnrLook look_of(const std::string& s) { AmdnrLook k{AMDNR_STYLE_STANDARD, 1, 1, -1, 1}; int y = 0; if (std::sscanf(s.c_str(), "%d,%f,%f,%f,%f", &y, &k.light, &k.detail, &k.skin, &k.colour) > 0) k.style = AmdnrStyle(y); return k; }
int main(int argc, char** argv) try {
    setenv("EVERLIT_STALE_MS", "60000", 0);   // frames come slower here than in a game
    if (argc < 4) { std::fprintf(stderr, "usage: headless_test <in.rgba8> <W> <H> [options]\n"); return 2; }
    const uint32_t W = uint32_t(atoi(argv[2])), H = uint32_t(atoi(argv[3]));
    std::ifstream file(argv[1], std::ios::binary);
    const std::vector<uint8_t> input((std::istreambuf_iterator<char>(file)), {});
    if (input.size() != size_t(W) * H * 4) { std::fprintf(stderr, "input is not %ux%u RGBA8\n", W, H); return 2; }

    const std::string fmt = arg(argc, argv, "--format", "f16"), preset = arg(argc, argv, "--preset", "balanced"),
                      model = arg(argc, argv, "--model", "ultra");
    const int frames = atoi(arg(argc, argv, "--frames", "1").c_str());
    const int passes = atoi(arg(argc, argv, "--passes", "1").c_str());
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
    float fx = 0, fy = 0; const bool flash = f16 && std::sscanf(arg(argc, argv, "--flash", "").c_str(), "%f,%f", &fx, &fy) == 2;
    std::vector<uint8_t> lit[2];
    if (flash) { upload = flash_frame(input, W, H, fx, fy, 0.0f); lit[0] = flash_frame(input, W, H, fx, fy, 1.0f); lit[1] = flash_frame(input, W, H, fx, fy + 0.01f, 0.5f); }
    ctx.upload(image, upload.data(), upload.size());

    AmdnrDevice dev{};
    dev.instance = ctx.instance; dev.physical_device = ctx.physical; dev.device = ctx.device;
    dev.queue = ctx.queue; dev.queue_family = ctx.family;
    AmdnrConfig cfg{}; cfg.frame_format = image.format;
    cfg.weights_dir = weights.c_str();
    cfg.shaders_dir = root.c_str();
    cfg.model_id = model == "performance" ? AMDNR_MODEL_OPT_PERFORMANCE : model == "quality" ? AMDNR_MODEL_OPT_QUALITY
                 : model == "experimental" ? AMDNR_MODEL_EXPERIMENTAL : model == "small" ? AMDNR_MODEL_SMALL : AMDNR_MODEL_OPT_ULTRA;
    cfg.passes = uint32_t(atoi(arg(argc, argv, "--two", "1").c_str())); cfg.pass2_performance = uint32_t(atoi(arg(argc, argv, "--perf", "0").c_str()));
    cfg.temporal_cadence = 1; const bool full = arg(argc, argv, "--full", "0") == "1"; cfg.foveated = uint32_t(atoi(arg(argc, argv, "--foveated", full ? "0" : "1").c_str()));
    cfg.preset = preset == "native" ? AMDNR_PRESET_NATIVE : preset == "high" ? AMDNR_PRESET_HIGH
               : preset == "fast" ? AMDNR_PRESET_FAST : preset == "faster" ? AMDNR_PRESET_FASTER : preset == "fastest" ? AMDNR_PRESET_FASTEST : AMDNR_PRESET_BALANCED;
    if (preset.rfind("scale=", 0) == 0) { cfg.preset = AMDNR_PRESET_CUSTOM; cfg.internal_scale = std::stof(preset.substr(6)); }

    AmdnrContext nr = nullptr;
    if (AmdnrResult r = amdnr_create(&dev, &cfg, W, H, &nr); r != AMDNR_OK) {
        std::fprintf(stderr, "amdnr_create: %d %s\n", int(r), amdnr_last_error(nullptr));
        return 1;
    }
    std::vector<AmdnrContext> chain{nr};
    while (int(chain.size()) < passes) {
        AmdnrContext c = nullptr;
        const std::string s2 = arg(argc, argv, "--scale2", "");
        if (!s2.empty()) { cfg.preset = AMDNR_PRESET_CUSTOM; cfg.internal_scale = std::stof(s2); }
        if (amdnr_create(&dev, &cfg, W, H, &c) != AMDNR_OK) { std::fprintf(stderr, "create: %s\n", amdnr_last_error(nullptr)); return 1; }
        chain.push_back(c);
    }
    AmdnrControls k0{}; k0.strength = 1; k0.paper_white_nits = 203; k0.steady = std::stof(arg(argc, argv, "--steady", full ? "0" : "1")); k0.spread = uint32_t(atoi(arg(argc, argv, "--spread", full ? "1" : "2").c_str())); k0.pass2_strength = std::stof(arg(argc, argv, "--strength2", "0.8")); k0.pass2_keep_colour = arg(argc, argv, "--colour", "1") == "1";
    const float sharp = std::stof(arg(argc, argv, "--sharpen", "0"));
    const AmdnrLook look = look_of(arg(argc, argv, "--look", ""));
    for (auto c : chain) { amdnr_set_controls(c, &k0); if (amdnr_set_look(c, &look) != AMDNR_OK) { std::fprintf(stderr, "%s\n", amdnr_last_error(c)); return 1; } }
    for (auto c : chain) amdnr_set_sharpen(c, sharp);
    uint32_t ww = 0, wh = 0;
    amdnr_get_work_extent(nr, &ww, &wh);
    uint32_t w2 = 0, h2 = 0; if (cfg.passes > 1) amdnr_get_pass2_extent(nr, &w2, &h2); else amdnr_get_work_extent(chain.back(), &w2, &h2);

    AmdnrFrame frame{};
    frame.image = image.handle; frame.format = format; frame.width = W; frame.height = H;
    frame.layout_before = image.layout; frame.layout_after = image.layout;
    if (flash) frame.colour_space = AMDNR_COLOUR_HDR10;
    std::vector<float> times;
    if (const int keep = atoi(arg(argc, argv, "--hud", "0").c_str())) amdnr_set_hud(nr, keep);   // 1 HUD, 2 lettering, 3 both
    const int pan = atoi(arg(argc, argv, "--pan", "0").c_str());   // the picture slides this many pixels a frame
    std::vector<float> before[2]; std::vector<uint32_t> hist(2048); double shimmer = 0; int64_t seen = 0;
    std::vector<uint8_t> moved(upload.size()), got(upload.size());
    const std::string all = arg(argc, argv, "--dump-frames", ""); std::ofstream dump; if (!all.empty()) dump.open(all, std::ios::binary);
    for (int i = 0; i < frames; ++i) {
        AmdnrResult r = AMDNR_OK;
        if (arg(argc, argv, "--toggle", "0") == "1" && i < frames - 12) {   // every setting changed at every point of a run
            amdnr_set_sharpen(nr, i / 3 % 4 == 0 ? 0.0f : 0.5f);
            AmdnrControls k = k0; k.spread = i % 7 < 5 ? 2 + uint32_t(i) / 9 % 3 : 1; k.steady = i % 11 < 8 ? 1.0f : 0.0f; k.pass2_strength = float(i % 5) / 4; k.pass2_keep_colour = float(i % 3) / 2; k.strength = i % 13 ? 1.0f : 0.5f;
            amdnr_set_controls(nr, &k);
            const AmdnrLook l{AmdnrStyle(i % 3), float(i % 5) / 2, float(i % 4) / 2, i % 2 ? -1.0f : float(i % 7) / 3, float(i % 6) / 5}; amdnr_set_look(nr, &l); amdnr_set_hud(nr, i % 10 > 3);
            if (i == 17 && (amdnr_resize(nr, W / 2, H / 2) != AMDNR_OK || amdnr_resize(nr, W, H) != AMDNR_OK)) { std::fprintf(stderr, "resize: %s\n", amdnr_last_error(nr)); return 1; }
        } else if (arg(argc, argv, "--toggle", "0") == "1") { amdnr_set_controls(nr, &k0); amdnr_set_look(nr, &look); amdnr_set_hud(nr, 0); amdnr_set_sharpen(nr, sharp); }
        // each frame processes the original again
        static constexpr char kBurst[] = "A..BB..A.B......";   // 16 frames, `.` between the shots
        const char shot = flash && i >= 24 ? kBurst[(i - 24) % 16] : '.';
        const std::vector<uint8_t>& scene = shot == '.' ? upload : lit[shot == 'B'];
        if (pan) {
            const size_t px = upload.size() / (size_t(W) * H), s = size_t(i * pan) % (W / 4);
            for (size_t y = 0; y < H; ++y) std::memcpy(&moved[y * W * px], &scene[(y * W + s) * px], (W - s) * px);
            ctx.upload(image, moved.data(), moved.size());
        } else if (arg(argc, argv, "--shifts", "0") == "1") {   // the picture at nine places, 0..2 pixels right and down
            const size_t px = upload.size() / (size_t(W) * H), sx = size_t(i % 3), sy = size_t(i / 3 % 3);
            for (size_t y = 0; y + sy < H; ++y) std::memcpy(&moved[y * W * px], &upload[((y + sy) * W + sx) * px], (W - sx) * px);
            ctx.upload(image, moved.data(), moved.size());
        } else if (i) ctx.upload(image, scene.data(), scene.size());
        for (int k = 0; k < passes; ++k) {   // each pass takes the one before's finished picture
        ctx.one_shot([&](VkCommandBuffer cmd) { r = amdnr_record_dispatch(chain[k], cmd, &frame); });
        if (r != AMDNR_OK) { std::fprintf(stderr, "record: %d %s\n", int(r), amdnr_last_error(nr)); return 1; }
        times.push_back(amdnr_get_last_gpu_time_ms(chain[k]));
        }
        if (pan && f16 && i >= 9 && !dump.is_open()) {   // lined up again, what still jumps from frame to frame: |a - 2b + c|, in 1/255 of luminance
            ctx.download(image, got.data(), got.size());
            const auto* h = reinterpret_cast<const uint16_t*>(got.data()); const size_t s = size_t(i * pan), x0 = W / 4, x1 = W * 3 / 4, y0 = H / 8, y1 = H * 7 / 8;
            std::vector<float> now; now.reserve((x1 - x0) * (y1 - y0));
            for (size_t y = y0; y < y1; ++y) for (size_t x = x0; x < x1; ++x) { const uint16_t* v = h + 4 * (y * W + x - s); now.push_back(255 * (0.2126f * from_half(v[0]) + 0.7152f * from_half(v[1]) + 0.0722f * from_half(v[2]))); }
            if (i == frames - 1) { double e = 0; const size_t w = x1 - x0; for (size_t j = w; j + w < now.size(); ++j) e += std::fabs(4 * now[j] - now[j - 1] - now[j + 1] - now[j - w] - now[j + w]); std::printf("DETAIL in motion %.3f\n", e / double(now.size())); }
            if (before[1].size()) for (size_t j = 0; j < now.size(); ++j) { const float d = std::fabs(now[j] - 2 * before[0][j] + before[1][j]); shimmer += d; ++hist[std::min<size_t>(2047, size_t(d * 16))]; ++seen; }
            before[1] = std::move(before[0]); before[0] = std::move(now);
        }
        if (dump && f16 && i >= frames - atoi(arg(argc, argv, "--last", "12").c_str())) {   // the frames themselves, RGBA16F
            ctx.download(image, got.data(), got.size());
            dump.write(reinterpret_cast<const char*>(got.data()), std::streamsize(got.size()));
        }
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
    float sp[5]; double m1 = 0, m2 = 0; int n = 0;
    for (size_t i = times.size() / 2 / chain.size() * chain.size(); i + chain.size() <= times.size(); i += chain.size()) { m1 += times[i]; m2 += times[i + chain.size() - 1]; ++n; }
    for (auto c : {chain.front(), chain.back()}) { amdnr_get_last_gpu_split_ms(c, sp); std::printf("SPLIT %.2f %.2f %.2f %.2f %.2f\n", sp[0], sp[1], sp[2], sp[3], sp[4]); }
    std::printf("RESULT pass1 %ux%u %.2f ms  pass2 %ux%u %.2f ms\n", ww, wh, m1 / n, w2, h2, m2 / n);
    if (arg(argc, argv, "--memory", "0") == "1") {   // what the driver holds for this process, the test's own copies included
        std::map<std::string, long> kept;
        for (const auto& e : std::filesystem::directory_iterator("/proc/self/fdinfo")) { std::ifstream f(e.path()); std::string l, id; long kb = 0; while (std::getline(f, l)) { if (!l.rfind("drm-client-id:", 0)) id = l; else if (!l.rfind("drm-total-vram:", 0) || !l.rfind("drm-total-gtt:", 0)) kb += std::atol(l.c_str() + l.find(':') + 1); } if (!id.empty()) kept[id] = kb; }
        long all = 0; for (const auto& [k, v] : kept) all += v; std::printf("MEMORY %.0f MB\n", all / 1024.0);
    }
    if (seen) { uint64_t c = 0; size_t b = 0; while (b < 2047 && double(c += hist[b]) < 0.99 * seen) ++b; std::printf("SHIMMER mean %.3f, worst 1 %% above %.2f\n", shimmer / seen, b / 16.0); }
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

    for (auto c : chain) amdnr_destroy(c);
    const bool pass = nonfinite == 0 && changed > 0.5 * px && alpha_kept > 0.999 * px;
    std::printf("%s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}
