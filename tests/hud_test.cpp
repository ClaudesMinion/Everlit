// hud_test: a stream of RGBA8 frames through the network as a game's would go, with HUD protection (amdnr_set_hud) off or on.
//   hud_test <W> <H> <root> <preset 1..6> <0|1> <rgba8|pq|scrgb> <frames to write, "60,120"> [motion] < frames > those frames, as they came out
// motion: a file of 64x36 pairs of floats a frame, the game's own motion (where a place was less where it is, in parts of the frame)
// pq and scrgb: the same picture as an HDR game would show it, white at 203 nits; written back as RGBA8. GPU ms on stderr.
#include "amdnr_vk.h"
#include "nrvk.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include <unistd.h>

static float half_to(uint16_t h) { const int e = h >> 10 & 31; const float m = float(h & 1023); const float v = e ? std::ldexp(m + 1024, e - 25) : std::ldexp(m, -24); return h & 0x8000 ? -v : v; }
static uint16_t to_half(float f) {
    if (!(f > 0)) return 0;
    int e; const float m = std::frexp(f, &e); e += 14;
    if (e <= 0) return uint16_t(std::lround(std::ldexp(f, 24)));
    return uint16_t(std::min(31743l, ((long(e) - 1) << 10) + std::lround(m * 2048)));
}
int main(int argc, char** argv) try {
    if (argc < 8) { std::fprintf(stderr, "usage: hud_test W H root preset 0|1 rgba8|pq|scrgb frames < in > out\n"); return 2; }
    std::FILE* const to = fdopen(dup(1), "wb"); dup2(2, 1);   // the engine's own lines go to stderr
    const uint32_t W = uint32_t(atoi(argv[1])), H = uint32_t(atoi(argv[2])); const size_t n = size_t(W) * H; const std::string kind = argv[6];
    const bool sdr = kind == "rgba8", pq = kind == "pq";
    std::set<int> want; { std::stringstream s(argv[7]); for (std::string v; std::getline(s, v, ',');) want.insert(atoi(v.c_str())); }
    // one code of the picture <-> its value in the frame, by channel: grey stays grey, colours keep their codes apart
    const auto enc = [&](int c) { const float v = c / 255.0f, l = (v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f)) * 203.0f;
        if (!pq) return l / 80.0f;
        const float p = std::pow(l / 10000.0f, 2610.0f / 16384); return std::pow((3424.0f / 4096 + 2413.0f / 128 * p) / (1 + 2392.0f / 128 * p), 2523.0f / 32); };
    float table[256]; for (int i = 0; i < 256; ++i) table[i] = half_to(to_half(enc(i)));
    const VkFormat format = sdr ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R16G16B16A16_SFLOAT;
    std::FILE* const vectors = argc > 8 ? std::fopen(argv[8], "rb") : nullptr; if (argc > 8 && !vectors) throw std::runtime_error("no motion file"); std::vector<float> field(64 * 36 * 2);
    nrvk::Context ctx; ctx.create(); auto motion = ctx.image(64, 36, VK_FORMAT_R32G32_SFLOAT, true);
    auto image = ctx.image(W, H, format, true, true, false);
    AmdnrDevice dev{}; dev.instance = ctx.instance; dev.physical_device = ctx.physical; dev.device = ctx.device; dev.queue = ctx.queue; dev.queue_family = ctx.family;
    AmdnrFrame frame{}; frame.image = image.handle; frame.format = format; frame.width = W; frame.height = H; frame.layout_before = frame.layout_after = image.layout;
    frame.colour_space = sdr ? AMDNR_COLOUR_SDR : pq ? AMDNR_COLOUR_HDR10 : AMDNR_COLOUR_SCRGB;
    const std::string weights = std::string(std::getenv("HOME")) + "/.local/share/everlit/weights/310.9.16";
    AmdnrConfig cfg{}; cfg.frame_format = format; cfg.weights_dir = weights.c_str(); cfg.shaders_dir = argv[3]; cfg.temporal_cadence = 1; cfg.preset = AmdnrPreset(atoi(argv[4])); cfg.foveated = 1; cfg.game_data = vectors != nullptr;
    AmdnrContext nr = nullptr;
    if (amdnr_create(&dev, &cfg, W, H, &nr) != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nullptr));
    AmdnrControls k{}; k.strength = 1; k.paper_white_nits = 203; k.steady = 1; k.spread = 2; amdnr_set_controls(nr, &k); amdnr_set_hud(nr, atoi(argv[5]));
    if (const char* e = std::getenv("HUD_TEST_SHARPEN")) amdnr_set_sharpen(nr, float(std::atof(e)));
    std::vector<uint8_t> in(n * 4), raw(sdr ? n * 4 : n * 8); std::vector<float> t;
    uint16_t code[256]; for (int i = 0; i < 256; ++i) code[i] = to_half(enc(i));
    for (int f = 0; std::fread(in.data(), 1, in.size(), stdin) == in.size(); ++f) {
        if (sdr) raw = in; else { auto* h = reinterpret_cast<uint16_t*>(raw.data()); for (size_t i = 0; i < n * 4; ++i) h[i] = i % 4 == 3 ? 0x3c00 : code[in[i]]; }
        ctx.upload(image, raw.data(), raw.size()); AmdnrResult e = AMDNR_OK;
        if (vectors) {
            if (std::fread(field.data(), 4, field.size(), vectors) != field.size()) throw std::runtime_error("the motion file is too short");
            ctx.upload(motion, field.data(), field.size() * 4); AmdnrGameData g{}; g.motion = motion.view; g.motion_layout = motion.layout; g.motion_x = g.motion_y = 1; g.game_motion = 1;
            if (amdnr_set_game_data(nr, &g) != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nr));
        }
        ctx.one_shot([&](VkCommandBuffer cmd) { e = amdnr_record_dispatch(nr, cmd, &frame); });
        if (e != AMDNR_OK) throw std::runtime_error(amdnr_last_error(nr));
        if (f > 20) t.push_back(amdnr_get_last_gpu_time_ms(nr));
        if (!want.count(f)) continue;
        ctx.download(image, raw.data(), raw.size());
        if (sdr) in = raw; else { const auto* h = reinterpret_cast<const uint16_t*>(raw.data());
            for (size_t i = 0; i < n * 4; ++i) { const float v = half_to(h[i]); const auto* p = std::lower_bound(table, table + 256, v); if (p > table && (p == table + 256 || v - p[-1] < *p - v)) --p; in[i] = i % 4 == 3 ? 255 : uint8_t(p - table); } }
        std::fwrite(in.data(), 1, in.size(), to);
    }
    std::fclose(to);
    double sum = 0; for (float v : t) sum += v;
    std::sort(t.begin(), t.end()); if (!t.empty()) std::fprintf(stderr, "%s hud %s: %.2f ms median, %.2f mean\n", kind.c_str(), argv[5], t[t.size() / 2], sum / double(t.size()));
    amdnr_destroy(nr);
    return 0;
} catch (const std::exception& e) { std::fprintf(stderr, "hud_test: %s\n", e.what()); return 1; }
