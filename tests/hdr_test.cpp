// hdr_test: libamdnr_vk.so on a synthetic HDR frame.
//   hdr_test <in.rgba8> <W> <H> [--space pq|pq2|scrgb] [--preset native|balanced] [--frames N] [--paper NITS] [--root DIR]
// The scene is the SDR picture at paper white plus a band of patches: neutral highlights (300 .. 4000 nits) and pure
// BT.2020 red / green / blue (outside BT.709). Checks: strength 0 gives the frame back (10-bit PQ: within 1 code);
// strength 1 stays finite, changes the picture, keeps the patches' luminance and wide-gamut colour.
#include "amdnr_vk.h"
#include "nrvk.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
using V3 = std::array<double, 3>;
static uint16_t to_half(float f) {
    uint32_t x; std::memcpy(&x, &f, 4);
    const uint32_t s = (x >> 16) & 0x8000u; const int e = int((x >> 23) & 0xFF) - 112;
    if (e <= 0) { const float a = std::fabs(f) * 16777216.0f; return uint16_t(s | uint32_t(std::lround(a))); }
    if (e >= 31) return uint16_t(s | 0x7C00u);
    return uint16_t(s | ((uint32_t(e) << 10 | ((x & 0x7FFFFFu) >> 13)) + ((x >> 12) & 1u)));
}
static double from_half(uint16_t h) {
    const int e = (h >> 10) & 31, m = h & 1023;
    const double f = e == 0 ? std::ldexp(m, -24) : e == 31 ? NAN : std::ldexp(m | 1024, e - 25);
    return (h & 0x8000) ? -f : f;
}
constexpr double M1 = 2610.0 / 16384, M2 = 2523.0 / 32, C1 = 3424.0 / 4096, C2 = 2413.0 / 128, C3 = 2392.0 / 128;
static double pq_enc(double nits) { const double p = std::pow(std::clamp(nits / 10000, 0.0, 1.0), M1); return std::pow((C1 + C2 * p) / (1 + C3 * p), M2); }
static double pq_dec(double v) { const double p = std::pow(v, 1 / M2); return 10000 * std::pow(std::max(p - C1, 0.0) / (C2 - C3 * p), 1 / M1); }
static V3 mul(const double m[9], V3 v) { V3 r; for (int i = 0; i < 3; ++i) r[i] = m[3 * i] * v[0] + m[3 * i + 1] * v[1] + m[3 * i + 2] * v[2]; return r; }
static const double T2020[9] = {0.6274039, 0.3292830, 0.0433131, 0.0690973, 0.9195404, 0.0113623, 0.0163914, 0.0880133, 0.8955953};
static const double T709[9] = {1.6604910, -0.5876411, -0.0728499, -0.1245505, 1.1328999, -0.0083494, -0.0181508, -0.1005789, 1.1187297};
static double luma2020(V3 v) { return 0.2627 * v[0] + 0.6780 * v[1] + 0.0593 * v[2]; }

static AmdnrLook look_of(const std::string& s) { AmdnrLook k{AMDNR_STYLE_STANDARD, 1, 1, -1, 1}; int y = 0; if (std::sscanf(s.c_str(), "%d,%f,%f,%f,%f", &y, &k.light, &k.detail, &k.skin, &k.colour) > 0) k.style = AmdnrStyle(y); return k; }
int main(int argc, char** argv) try {
    if (argc < 4) return 2;
    const auto arg = [&](const char* n, std::string d) { for (int i = 4; i + 1 < argc; ++i) if (!std::strcmp(argv[i], n)) return std::string(argv[i + 1]); return d; };
    const uint32_t W = uint32_t(atoi(argv[2])), H = uint32_t(atoi(argv[3]));
    std::ifstream file(argv[1], std::ios::binary);
    const std::vector<uint8_t> in((std::istreambuf_iterator<char>(file)), {});
    if (in.size() != size_t(W) * H * 4) return 2;
    const std::string space = arg("--space", "pq"), home = std::getenv("HOME");
    const double paper = std::stod(arg("--paper", "203"));
    const int frames = atoi(arg("--frames", "2").c_str());
    const bool pq = space != "scrgb", bgr = space == "pq2";
    // the scene, linear BT.2020 nits
    std::vector<V3> scene(size_t(W) * H);
    for (size_t i = 0; i < scene.size(); ++i) {
        V3 v; for (int k = 0; k < 3; ++k) { const double c = in[4 * i + k] / 255.0; v[k] = paper * (c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4)); }
        scene[i] = mul(T2020, v);
    }
    const V3 patches[8] = {{300, 300, 300}, {600, 600, 600}, {1000, 1000, 1000}, {4000, 4000, 4000}, {150, 0, 0}, {0, 150, 0}, {0, 0, 150}, {600, 0, 0}};
    const uint32_t pw = W / 8, py = H / 2 - 64;
    for (uint32_t y = py; y < py + 128; ++y) for (uint32_t x = 0; x < 8 * pw; ++x) scene[size_t(y) * W + x] = patches[x / pw];

    std::vector<uint8_t> up(scene.size() * (pq ? 4 : 8));
    for (size_t i = 0; i < scene.size(); ++i) {
        if (pq) {
            uint32_t c[3]; for (int k = 0; k < 3; ++k) c[k] = uint32_t(std::lround(pq_enc(scene[i][k]) * 1023));
            if (bgr) std::swap(c[0], c[2]);
            const uint32_t v = c[0] | c[1] << 10 | c[2] << 20 | 3u << 30; std::memcpy(&up[4 * i], &v, 4);
        } else {
            const V3 l = mul(T709, scene[i]); uint16_t h[4] = {0, 0, 0, 0x3C00};
            for (int k = 0; k < 3; ++k) h[k] = to_half(float(l[k] / 80));
            std::memcpy(&up[8 * i], h, 8);
        }
    }
    const auto decode = [&](const std::vector<uint8_t>& b, size_t i) {   // BT.2020 nits
        if (pq) { uint32_t v; std::memcpy(&v, &b[4 * i], 4); V3 r{pq_dec((v & 1023) / 1023.0), pq_dec((v >> 10 & 1023) / 1023.0), pq_dec((v >> 20 & 1023) / 1023.0)}; if (bgr) std::swap(r[0], r[2]); return r; }
        uint16_t h[4]; std::memcpy(h, &b[8 * i], 8); return mul(T2020, V3{80 * from_half(h[0]), 80 * from_half(h[1]), 80 * from_half(h[2])});
    };

    nrvk::Context ctx; ctx.create();
    const VkFormat format = !pq ? VK_FORMAT_R16G16B16A16_SFLOAT : bgr ? VK_FORMAT_A2R10G10B10_UNORM_PACK32 : VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    auto image = ctx.image(W, H, format, true, true, !pq);
    const std::string root = arg("--root", home + "/.local/share/everlit/root"), weights = home + "/.local/share/everlit/weights/310.9.16";
    AmdnrDevice dev{}; dev.instance = ctx.instance; dev.physical_device = ctx.physical; dev.device = ctx.device; dev.queue = ctx.queue; dev.queue_family = ctx.family;
    AmdnrConfig cfg{}; cfg.frame_format = format; cfg.weights_dir = weights.c_str(); cfg.shaders_dir = root.c_str(); cfg.temporal_cadence = 1;
    cfg.preset = arg("--preset", "balanced") == "native" ? AMDNR_PRESET_NATIVE : arg("--preset", "balanced") == "fast" ? AMDNR_PRESET_FAST : AMDNR_PRESET_BALANCED;
    cfg.passes = uint32_t(std::max(1, atoi(arg("--passes", "1").c_str()))); cfg.pass2_performance = arg("--perf", "0") == "1"; cfg.foveated = arg("--foveated", "0") == "1";
    AmdnrContext nr = nullptr;
    if (amdnr_create(&dev, &cfg, W, H, &nr) != AMDNR_OK) { std::fprintf(stderr, "create: %s\n", amdnr_last_error(nullptr)); return 1; }
    AmdnrFrame f{}; f.image = image.handle; f.format = format; f.width = W; f.height = H; f.layout_before = f.layout_after = image.layout;
    f.colour_space = pq ? AMDNR_COLOUR_HDR10 : AMDNR_COLOUR_SCRGB;
    const auto run = [&](float strength) {
        const AmdnrControls k{strength, float(paper), arg("--steady", "0") == "1" ? 1.0f : 0.0f, uint32_t(atoi(arg("--spread", "0").c_str())), 1.0f, 1.0f};
        if (amdnr_set_controls(nr, &k) != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nr));
        const AmdnrLook look = look_of(arg("--look", "")); if (amdnr_set_look(nr, &look) != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nr));
        for (int i = 0; i < frames; ++i) {
            ctx.upload(image, up.data(), up.size());
            AmdnrResult r = AMDNR_OK;
            ctx.one_shot([&](VkCommandBuffer cmd) { r = amdnr_record_dispatch(nr, cmd, &f); });
            if (r != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nr));
        }
        std::vector<uint8_t> out(up.size()); ctx.download(image, out.data(), out.size()); return out;
    };
    bool ok = true;
    const auto zero = run(0.0f);
    double worst = 0;
    for (size_t i = 0; i < scene.size(); ++i) {
        const V3 a = decode(up, i), b = decode(zero, i);
        for (int k = 0; k < 3; ++k) { const double d = std::fabs(pq_enc(a[k]) - pq_enc(b[k])) * 1023; worst = std::isfinite(d) ? std::max(worst, d) : 1e9; }
    }
    std::printf("%s strength 0: largest difference %.2f PQ codes\n", space.c_str(), worst);
    ok &= worst <= 1.01;
    const auto full = run(1.0f);
    size_t changed = 0, bad = 0;
    for (size_t i = 0; i < scene.size(); ++i) {
        const V3 a = decode(up, i), b = decode(full, i); double d = 0;
        for (int k = 0; k < 3; ++k) { if (!std::isfinite(b[k])) ++bad; d = std::max(d, std::fabs(pq_enc(a[k]) - pq_enc(b[k])) * 1023); }
        changed += d > 1.01;
    }
    std::printf("strength 1: changed %.1f %%, nonfinite %zu, %.2f ms\n", 100.0 * changed / scene.size(), bad, amdnr_get_last_gpu_time_ms(nr));
    ok &= bad == 0 && changed > scene.size() / 2;
    for (int p = 0; p < 8; ++p) {   // the middle of each patch
        V3 m{}; int n = 0;
        for (uint32_t y = py + 48; y < py + 80; ++y) for (uint32_t x = p * pw + pw / 2 - 16; x < p * pw + pw / 2 + 16; ++x) { const V3 v = decode(full, size_t(y) * W + x); for (int k = 0; k < 3; ++k) m[k] += v[k]; ++n; }
        for (double& v : m) v /= n;
        const double ratio = luma2020(m) / luma2020(patches[p]);
        const V3 l = mul(T709, m); const double peak = std::max({l[0], l[1], l[2]}), low = std::min({l[0], l[1], l[2]});
        std::printf("  patch %4.0f %4.0f %4.0f -> %7.1f %7.1f %7.1f nits  luminance x%.3f%s\n", patches[p][0], patches[p][1], patches[p][2], m[0], m[1], m[2], ratio,
                    p < 4 ? "" : low < -0.01 * peak ? "  wide colour kept" : "  WIDE COLOUR LOST");
        ok &= ratio > std::pow(0.7, cfg.passes) &&   /* each pass darkens pure green again */ ratio < std::pow(1.15, cfg.passes) && (p < 4 || low < -0.01 * peak);
    }
    amdnr_destroy(nr);
    std::printf("%s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
} catch (const std::exception& e) { std::fprintf(stderr, "error: %s\n", e.what()); return 1; }
