// clip_test <folder> [--spread 2|3|4] [--scale X] [--frames N] [--root DIR] [--out DIR] [--min-explained X] [--hud 1] [--far 1] [--near 1] [--grain 1]: a clip of real game data (EVERLIT_GAME_DATA_CLIP, probe.hpp)
// replayed through the library as if it were the game. First whether its vectors explain its pictures, then the carry step without and with the game's data:
// how far each is from the network run on every frame, in 8-bit steps of the signal, everywhere and within 4 pixels of a step in depth; and flicker, how much
// the light it adds changes from frame to frame along the game's own motion, beside that of every frame.
// --hud 1: HUD protection instead, learned from the picture and told by the game's motion: how much of what the learned one knows at the end
// of the clip each has after 3 and more frames, and how much else.
// --near 1: Subject at 125 and 150 %: change and flicker of what is nearest, beside edges too, and that nothing far changed.
// --grain 1: Grain at 100 %: that at 0 the frames are the same to the bit; with --out the last frame of each, for a look at the HUD.
// --far 1: Sky and Distance at 50 %: flicker of the far field, and that nothing near changed.
#include "amdnr_vk.h"
#include "nrvk.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <zstd.h>
static std::vector<char> load(const std::string& p, size_t want) {   // packed or not
    std::ifstream f(p + ".zst", std::ios::binary); const bool packed = bool(f); if (!packed) f.open(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot read " + p);
    std::vector<char> in((std::istreambuf_iterator<char>(f)), {}); if (!packed) { in.resize(want); return in; }
    std::vector<char> out(want); const size_t n = ZSTD_decompress(out.data(), want, in.data(), in.size()); if (ZSTD_isError(n) || n != want) throw std::runtime_error(p + ": damaged"); return out;
}
static float number(uint16_t h) { const int e = h >> 10 & 31; const float m = float(h & 1023) / 1024, v = e == 0 ? std::ldexp(m, -14) : e == 31 ? 65504.f : std::ldexp(1 + m, e - 15); return h & 0x8000 ? -v : v; }
int main(int argc, char** argv) try {
    setenv("EVERLIT_STALE_MS", "60000", 0);   // frames come slower here than in a game
    if (argc < 2) return 2;
    const std::string in = argv[1]; std::string root = std::string(std::getenv("HOME")) + "/.local/share/everlit/root", out; int only = 0, most = 90, huds = 0, fars = 0, nears = 0, grains = 0; float scale = 0.7f, least = 0;
    for (int i = 2; i + 1 < argc; i += 2) { const std::string a = argv[i]; if (a == "--spread") only = atoi(argv[i + 1]); else if (a == "--scale") scale = float(atof(argv[i + 1])); else if (a == "--frames") most = atoi(argv[i + 1]); else if (a == "--root") root = argv[i + 1]; else if (a == "--out") out = argv[i + 1]; else if (a == "--far") fars = atoi(argv[i + 1]); else if (a == "--grain") grains = atoi(argv[i + 1]); else if (a == "--near") nears = atoi(argv[i + 1]); else if (a == "--hud") huds = atoi(argv[i + 1]); else if (a == "--min-explained") least = float(atof(argv[i + 1])); else return 2; }
    uint32_t W = 0, H = 0, dw = 0, dh = 0, mw = 0, mh = 0; int frames = 0, space = 0, near_end = 0, way = 0; float zero = 0; bool wide = false; std::string have;
    { std::ifstream f(in + "/clip.txt"); if (!f) throw std::runtime_error("no clip.txt in " + in); for (std::string l; std::getline(f, l);) { std::istringstream s(l); std::string w, t; s >> w; if (w == "screen") { int q; s >> q >> q >> t >> q >> t >> space; } else if (w == "picture") { s >> W >> H >> t; wide = t == "float16x4"; } else if (w == "depth") { s >> dw >> dh; while (s >> t) if (t == "near") s >> near_end; } else if (w == "motion") { s >> mw >> mh; while (s >> t) { if (t == "way") s >> way; if (t == "zero") s >> zero; } } else if (w == "frames") s >> frames; else if (w == "have") s >> have; } }
    if (!W || !frames) throw std::runtime_error("not a clip");
    const size_t n = size_t(W) * H, bpp = wide ? 8 : 4, dn = size_t(dw) * dh, mn = size_t(mw) * mh; const auto pic = load(in + "/picture.raw", n * bpp * size_t(frames)); std::vector<char> depth, motion; if (dn) depth = load(in + "/depth.raw", 4 * dn * size_t(frames)); if (mn) motion = load(in + "/motion.raw", 4 * mn * size_t(frames)); frames = std::min(frames, most);
    // unit and signs as in probe_score.hpp; the vectors in pixels were of the game's own size, not of the clip's
    uint32_t gw = 1, gh = 1; { std::ifstream f(in + "/clip.txt"); for (std::string l; std::getline(f, l);) if (l.rfind("motion", 0) == 0) { const size_t x = l.find(" way"); std::sscanf(l.c_str() + l.rfind(' ', x - 1), " %ux%u", &gw, &gh); } }
    const float ux = (way / 4 == 0 ? 1.f : way / 4 == 1 ? .5f : 1.f / float(gw)) * (way & 1 ? -1.f : 1.f), uy = (way / 4 == 0 ? 1.f : way / 4 == 1 ? .5f : 1.f / float(gh)) * (way & 2 ? -1.f : 1.f);
    std::vector<float> half(65536); for (size_t i = 0; i < half.size(); ++i) half[i] = number(uint16_t(i));
    const auto value = [&](const char* p, size_t i, float* c) { if (wide) { uint16_t h[3]; std::memcpy(h, p + 8 * i, 6); for (int q = 0; q < 3; ++q) c[q] = 255 * std::sqrt(std::clamp(half[h[q]] / 12.5f, 0.f, 1.f)); } else { uint32_t v; std::memcpy(&v, p + 4 * i, 4); for (int q = 0; q < 3; ++q) c[q] = float(v >> (10 * q) & 1023) * (255.f / 1023); } };
    const auto from = [&](int f, uint32_t x, uint32_t y, float* v) { const size_t i = size_t(uint64_t(y) * mh / H) * mw + size_t(uint64_t(x) * mw / W); uint16_t h[2]; std::memcpy(h, motion.data() + 4 * (size_t(f) * mn + i), 4); v[0] = float(x) + (half[h[0]] - zero) * ux * float(W); v[1] = float(y) + (half[h[1]] - zero) * uy * float(H); return std::isfinite(v[0]) && std::isfinite(v[1]) && v[0] >= 0 && v[1] >= 0 && v[0] < float(W - 1) && v[1] < float(H - 1); };
    std::printf("%s: %d frames of %ux%u, space %d, depth %ux%u, motion %ux%u\n", in.c_str(), frames, W, H, space, dw, dh, mw, mh);
    bool ok = true;
    if (mn) {   // blocks of 8 whose content moved: does the vector say where it was?
        size_t moved = 0, told = 0; for (int f = 1; f < frames; ++f) if ((have[size_t(f)] - '0') & 2) for (uint32_t y = 8; y + 16 < H; y += 24) for (uint32_t x = 8; x + 16 < W; x += 24) {
            float v[2]; if (!from(f, x + 4, y + 4, v)) continue;
            const int dx = int(std::lround(v[0])) - int(x + 4), dy = int(std::lround(v[1])) - int(y + 4); if (int(x) + dx < 0 || int(y) + dy < 0 || x + 8 + uint32_t(std::max(dx, 0)) >= W || y + 8 + uint32_t(std::max(dy, 0)) >= H) continue;
            float still = 0, by = 0; const char *a = pic.data() + size_t(f) * n * bpp, *b = a - n * bpp; for (uint32_t q = 0; q < 8; q += 2) for (uint32_t p = 0; p < 8; p += 2) { float c[3], d[3], e[3]; value(a, size_t(y + q) * W + x + p, c); value(b, size_t(y + q) * W + x + p, d); value(b, size_t(int(y + q) + dy) * W + size_t(int(x + p) + dx), e); still += std::fabs(c[1] - d[1]); by += std::fabs(c[1] - e[1]); }
            if (still < 16 * 3) continue; ++moved; told += by < 0.6f * still; }
        const double share = moved ? double(told) / double(moved) : 0; std::printf("the vectors explain %.0f %% of %zu places that moved\n", 100 * share, moved); ok &= share >= double(least);
    }
    std::vector<std::vector<uint8_t>> edge; if (dn) for (int f = 0; f < frames; ++f) {
        std::vector<uint8_t> e(dn, 0); const float* d = reinterpret_cast<const float*>(depth.data()) + size_t(f) * dn; const auto z = [&](size_t i) { return std::log2(std::clamp(near_end == 1 ? 1 - d[i] : d[i], 1e-7f, 1e7f)); };
        for (uint32_t y = 1; y < dh; ++y) for (uint32_t x = 1; x < dw; ++x) { const size_t i = size_t(y) * dw + x; if (std::fabs(z(i) - z(i - 1)) > .35f || std::fabs(z(i) - z(i - dw)) > .35f) for (int v = -4; v <= 4; ++v) for (int u = -4; u <= 4; ++u) if (const int X = int(x) + u, Y = int(y) + v; X >= 0 && Y >= 0 && X < int(dw) && Y < int(dh)) e[size_t(Y) * dw + size_t(X)] = 1; }
        edge.push_back(std::move(e)); }
    float far_from = 9; std::vector<float> dist; const auto z_of = [&](float d) { return near_end == 2 ? std::log2(std::clamp(d, 1e-7f, 1e7f)) : -std::log2(std::clamp(near_end == 1 ? 1 - d : d, 1e-7f, 1e7f)); };
    if (dn) { std::vector<float> s; const float* d = reinterpret_cast<const float*>(depth.data()); for (size_t i = 0; i < dn * size_t(frames); i += 997) s.push_back(z_of(d[i])); std::sort(s.begin(), s.end()); far_from = s[s.size() / 50] + 3.5f; }   // as probe.cpp has it
    nrvk::Context ctx; ctx.create(); const VkFormat format = wide ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    auto image = ctx.image(W, H, format, true), di = ctx.image(std::max(dw, 1u), std::max(dh, 1u), VK_FORMAT_R32_SFLOAT, true), mi = ctx.image(std::max(mw, 1u), std::max(mh, 1u), VK_FORMAT_R16G16_SFLOAT, true);
    const std::string weights = std::string(std::getenv("HOME")) + "/.local/share/everlit/weights/310.9.16"; AmdnrDevice dev{}; dev.instance = ctx.instance; dev.physical_device = ctx.physical; dev.device = ctx.device; dev.queue = ctx.queue; dev.queue_family = ctx.family;
    struct Way { const char* name; float guard, follow; int hud = 0; float sky = 1, distance = 1, subject = 1, grain = -1; };
    const auto run = [&](uint32_t spread, const Way& w, float* ms) {
        AmdnrConfig cfg{}; cfg.weights_dir = weights.c_str(); cfg.shaders_dir = root.c_str(); cfg.temporal_cadence = 1; cfg.frame_format = format; cfg.game_data = true; cfg.preset = AMDNR_PRESET_CUSTOM; cfg.internal_scale = scale;
        AmdnrContext nr = nullptr; if (amdnr_create(&dev, &cfg, W, H, &nr)) throw std::runtime_error(amdnr_last_error(nullptr));
        const AmdnrControls k{1.0f, 203.0f, spread > 1 ? 1.0f : 0.0f, spread, 1.0f, 1.0f}; amdnr_set_controls(nr, &k); if (w.hud) amdnr_set_hud(nr, w.hud); if (const AmdnrFinish e{w.grain, 0}; w.grain >= 0 && amdnr_set_finish(nr, &e)) throw std::runtime_error("amdnr_set_finish"); std::vector<std::vector<char>> r; double sum = 0; int got = 0;
        for (int f = 0; f < frames; ++f) {
            ctx.upload(image, pic.data() + size_t(f) * n * bpp, n * bpp); const int h = have[size_t(f)] - '0'; const bool a = dn && (h & 1), b = mn && (h & 2); if (a) ctx.upload(di, depth.data() + size_t(f) * 4 * dn, 4 * dn); if (b) ctx.upload(mi, motion.data() + size_t(f) * 4 * mn, 4 * mn);
            AmdnrGameData g{}; if (a && (w.guard > 0 || w.sky < 1 || w.distance < 1 || w.subject > 1)) { g.depth = di.view; g.depth_layout = di.layout; g.near_end = decltype(g.near_end)(near_end); g.edge_guard = w.guard; g.sky_less = 1 - w.sky; g.far_less = 1 - w.distance; g.far_from = far_from; g.near_more = w.subject - 1; } if (b && w.follow > 0) { g.motion = mi.view; g.motion_layout = mi.layout; g.motion_x = ux; g.motion_y = uy; g.motion_zero = zero; g.game_motion = w.follow; }
            if (amdnr_set_game_data(nr, &g)) throw std::runtime_error(amdnr_last_error(nr));
            AmdnrFrame x{}; x.image = image.handle; x.format = format; x.width = W; x.height = H; x.layout_before = x.layout_after = image.layout; x.colour_space = space == 2 ? AMDNR_COLOUR_HDR10 : space == 3 ? AMDNR_COLOUR_SCRGB : AMDNR_COLOUR_SDR;
            AmdnrResult e = AMDNR_OK; ctx.one_shot([&](VkCommandBuffer cmd) { e = amdnr_record_dispatch(nr, cmd, &x); }); if (e) throw std::runtime_error(amdnr_last_error(nr));
            r.emplace_back(n * bpp); ctx.download(image, r.back().data(), n * bpp); if (f > 10) { sum += amdnr_get_last_gpu_time_ms(nr); ++got; }
        }
        uint32_t a = 0, b = 0; amdnr_get_work_extent(nr, &a, &b); if (spread == 1) std::printf("network at %ux%u\n", a, b); amdnr_destroy(nr); *ms = float(sum / std::max(got, 1)); return r; };
    const auto flicker = [&](const std::vector<std::vector<char>>& r) { if (!mn) return 0.0; double s = 0; size_t c = 0; for (int f = 11; f < frames; ++f) for (uint32_t y = 1; y < H; y += 2) for (uint32_t x = 1; x < W; x += 2) { float v[2]; if (!from(f, x, y, v)) continue; const size_t i = size_t(y) * W + x, j = size_t(v[1] + .5f) * W + size_t(v[0] + .5f); float a[3], b[3], p[3], q[3]; value(pic.data() + size_t(f) * n * bpp, i, a); value(pic.data() + size_t(f - 1) * n * bpp, j, b); if (std::fabs(a[1] - b[1]) > 6) continue; value(r[size_t(f)].data(), i, p); value(r[size_t(f - 1)].data(), j, q); s += std::fabs((p[1] - a[1]) - (q[1] - b[1])); ++c; } return s / double(std::max<size_t>(c, 1)); };
    const auto error = [&](const std::vector<std::vector<char>>& a, const std::vector<std::vector<char>>& b, double* e) { double s[2] = {}; size_t c[2] = {}; for (int f = 11; f < frames; ++f) for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) { const size_t i = size_t(y) * W + x; float p[3], q[3]; value(a[size_t(f)].data(), i, p); value(b[size_t(f)].data(), i, q); const double v = (std::fabs(p[0] - q[0]) + std::fabs(p[1] - q[1]) + std::fabs(p[2] - q[2])) / 3; s[0] += v; ++c[0]; if (dn && edge[size_t(f)][size_t(uint64_t(y) * dh / H) * dw + size_t(uint64_t(x) * dw / W)]) { s[1] += v; ++c[1]; } } for (int k = 0; k < 2; ++k) e[k] = s[k] / double(std::max<size_t>(c[k], 1)); };
    const auto save = [&](const std::string& name, const std::vector<char>& p) { if (!out.empty()) std::ofstream(out + "/" + name + ".raw", std::ios::binary).write(p.data(), long(p.size())); };
    if (nears && dn) {
        float t[4]; const std::vector<std::vector<char>> r[4] = {run(2, {"none", 0, 1}, &t[0]), run(2, {"100 %", 0, 1, 0, 1, 1, 1}, &t[1]), run(2, {"125 %", 0, 1, 0, 1, 1, 1.25f}, &t[2]), run(2, {"150 %", 0, 1, 0, 1, 1, 1.5f}, &t[3])};
        size_t same = 0, cnt[4] = {}, far = 0, touched = 0; double fl[4][4] = {}, ch[4][4] = {}; for (int f = 0; f < frames; ++f) same += r[0][size_t(f)] == r[1][size_t(f)];   // [near, away from edges; near, beside them; between; what is behind, beside a near edge][way]
        for (int f = 11; f < frames; ++f) { const float* d = reinterpret_cast<const float*>(depth.data()) + size_t(f) * dn; for (uint32_t y = 8; y + 8 < H; y += 2) for (uint32_t x = 9; x + 8 < W; x += 2) {
            float lo = 1e9f, hi = -1e9f; for (int v = -6; v <= 6; v += 3) for (int u = -6; u <= 6; u += 3) { const float z = z_of(d[size_t(uint64_t(y + v) * dh / H) * dw + size_t(uint64_t(x + u) * dw / W)]); lo = std::min(lo, z); hi = std::max(hi, z); }
            const size_t i = size_t(y) * W + x, di_ = size_t(uint64_t(y) * dh / H) * dw + size_t(uint64_t(x) * dw / W); if (lo > far_from) { ++far; if (std::memcmp(r[0][size_t(f)].data() + i * bpp, r[3][size_t(f)].data() + i * bpp, bpp)) { bool thin = false; for (int v = -7; v <= 7; ++v) for (int u = -7; u <= 7; ++u) thin |= z_of(d[size_t(uint64_t(y + v) * dh / H) * dw + size_t(uint64_t(x + u) * dw / W)]) < far_from - 1; touched += !thin; } }   // thin: something near that the wider steps above missed
            const int k = hi < far_from - 2.5f ? 0 : z_of(d[di_]) < far_from - 2.5f && edge[size_t(f)][di_] ? 1 : lo < far_from - 2.5f && z_of(d[di_]) > far_from - 1 ? 3 : lo < far_from - 1 ? 2 : -1; float v[2]; if (k < 0 || !mn || !from(f, x, y, v)) continue;
            const size_t j = size_t(v[1] + .5f) * W + size_t(v[0] + .5f); float p[3], q[3]; value(pic.data() + size_t(f) * n * bpp, i, p); value(pic.data() + size_t(f - 1) * n * bpp, j, q); if (std::fabs(p[1] - q[1]) > 6) continue; ++cnt[k];
            for (int w = 0; w < 4; ++w) { float g[3], h[3]; value(r[w][size_t(f)].data(), i, g); value(r[w][size_t(f - 1)].data(), j, h); fl[k][w] += std::fabs((g[1] - p[1]) - (h[1] - q[1])); ch[k][w] += std::fabs(g[1] - p[1]); } } }
        std::printf("at 100 %%: %zu of %d frames the same to the bit\n", same, frames);
        for (int k = 0; k < 4; ++k) { const double m = double(std::max<size_t>(cnt[k], 1)); std::printf("%-18s %8zu places  change %.3f -> x%.3f, x%.3f   flicker %.4f -> x%.3f, x%.3f\n", k == 0 ? "near" : k == 1 ? "near, at an edge" : k == 2 ? "in between" : "behind, beside", cnt[k], ch[k][0] / m, ch[k][2] / ch[k][0], ch[k][3] / ch[k][0], fl[k][0] / m, fl[k][2] / fl[k][0], fl[k][3] / fl[k][0]); }
        std::printf("from %.1f, far places changed %.4f %% of %zu, cost %.2f ms\n", far_from, 100.0 * double(touched) / double(std::max<size_t>(far, 1)), far, t[3] - t[0]); for (int w : {0, 2, 3}) save(w ? w == 2 ? "subject_125" : "subject_150" : "subject_100", r[w].back()); save("subject_game", std::vector<char>(pic.begin() + long(size_t(frames - 1) * n * bpp), pic.begin() + long(size_t(frames) * n * bpp))); return same == size_t(frames) && !touched ? 0 : 1;
    }
    if (grains) {
        float t[3]; const auto a = run(2, {"none", 0, 1}, &t[0]), b = run(2, {"at 0", 0, 1, 0, 1, 1, 1, 0}, &t[1]), c = run(2, {"at 100 %", 0, 1, 0, 1, 1, 1, 1}, &t[2]); size_t same = 0; for (int f = 0; f < frames; ++f) same += a[size_t(f)] == b[size_t(f)];
        std::printf("at 0: %zu of %d frames the same to the bit; at 100 %%: %.2f ms more\n", same, frames, t[2] - t[0]); save("grain_0", b.back()); save("grain_100", c.back()); return same == size_t(frames) ? 0 : 1;
    }
    if (fars && dn) {
        float t[3]; const auto a = run(2, {"none", 0, 1}, &t[0]), c = run(2, {"at 50 %", 0, 1, 0, .5f, .5f}, &t[2]);
        double fl[2][2] = {}, less[2][2] = {}; size_t cnt[2] = {}, near = 0, touched = 0;   // [far field, near][without, with]
        for (int f = 11; f < frames; ++f) { const float* d = reinterpret_cast<const float*>(depth.data()) + size_t(f) * dn; for (uint32_t y = 8; y + 8 < H; y += 2) for (uint32_t x = 9; x + 8 < W; x += 2) {
            float lo = 1e9f, hi = -1e9f; for (int v = -6; v <= 6; v += 3) for (int u = -6; u <= 6; u += 3) { const float z = z_of(d[size_t(uint64_t(y + v) * dh / H) * dw + size_t(uint64_t(x + u) * dw / W)]); lo = std::min(lo, z); hi = std::max(hi, z); }
            const size_t i = size_t(y) * W + x; const int k = lo > far_from + 1.75f ? 0 : hi < far_from ? 1 : -1; if (k < 0) continue; if (k) { ++near; touched += std::memcmp(a[size_t(f)].data() + i * bpp, c[size_t(f)].data() + i * bpp, bpp) != 0; }
            float v[2]; if (!mn || !from(f, x, y, v)) continue; const size_t j = size_t(v[1] + .5f) * W + size_t(v[0] + .5f); float p[3], q[3]; value(pic.data() + size_t(f) * n * bpp, i, p); value(pic.data() + size_t(f - 1) * n * bpp, j, q); if (std::fabs(p[1] - q[1]) > 6) continue; ++cnt[k];
            for (int w = 0; w < 2; ++w) { float g[3], h[3]; value((w ? c : a)[size_t(f)].data(), i, g); value((w ? c : a)[size_t(f - 1)].data(), j, h); fl[k][w] += std::fabs((g[1] - p[1]) - (h[1] - q[1])); less[k][w] += std::fabs(g[1] - p[1]); } } }
        for (int k = 0; k < 2; ++k) { const double m = double(std::max<size_t>(cnt[k], 1)); std::printf("%-5s %8zu places  flicker %.4f -> %.4f   change %.3f -> %.3f\n", k ? "near" : "far", cnt[k], fl[k][0] / m, fl[k][1] / m, less[k][0] / m, less[k][1] / m); }
        std::printf("from %.1f, near places changed %.4f %%, cost %.2f ms\n", far_from, 100.0 * double(touched) / double(std::max<size_t>(near, 1)), t[2] - t[0]); save("far_100", a.back()); save("far_50", c.back()); return 0;
    }
    if (huds) {
        float t[4]; const std::vector<std::vector<char>> r[4] = {run(2, {"learned, off", 0, 0}, &t[0]), run(2, {"learned", 0, 0, 1}, &t[1]), run(2, {"motion, off", 0, 1}, &t[2]), run(2, {"motion", 0, 1, 1}, &t[3])};
        const auto mask = [&](int w, int f) { std::vector<uint8_t> m(n, 0); for (size_t i = 0; i < n; ++i) { float a[3], b[3], c[3]; value(pic.data() + size_t(f) * n * bpp, i, a); value(r[2 * w][size_t(f)].data(), i, b); value(r[2 * w + 1][size_t(f)].data(), i, c); float was = 0, now = 0; for (int q = 0; q < 3; ++q) { was += std::fabs(b[q] - a[q]); now += std::fabs(c[q] - a[q]); } m[i] = was < 3 ? 2 : now * 3 <= was; } return m; };   // 2: the network changes nothing here, so nothing can be told
        const auto last = mask(0, frames - 1); std::vector<uint8_t> near(n, 0); for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) if (last[size_t(y) * W + x] == 1) for (int v = -16; v <= 16; v += 4) for (int u = -16; u <= 16; u += 4) if (const int X = int(x) + u, Y = int(y) + v; X >= 0 && Y >= 0 && X < int(W) && Y < int(H)) near[size_t(Y) * W + size_t(X)] = 1;
        std::printf("cost: learned %.2f ms, by motion %.2f ms\n", t[1] - t[0], t[3] - t[2]);
        for (const int f : {3, 4, 6, 10, 30, 60, frames - 1}) if (f < frames) for (int w = 0; w < 2; ++w) { const auto m = mask(w, f); size_t has = 0, of = 0, else_ = 0; for (size_t i = 0; i < n; ++i) { if (last[i] == 1 && m[i] != 2) { ++of; has += m[i] == 1; } else_ += m[i] == 1 && !near[i]; } std::printf("frame %2d  %-8s  %5.1f %% of the learned mask's %zu   elsewhere %.3f %% of the picture\n", f, w ? "motion" : "learned", 100.0 * double(has) / double(std::max<size_t>(of, 1)), of, 100.0 * double(else_) / double(n));
            if (!out.empty()) { std::ofstream o(out + "/hud_" + (w ? "motion_" : "learned_") + std::to_string(f) + ".ppm", std::ios::binary); o << "P6 " << W << ' ' << H << " 255\n"; for (size_t i = 0; i < n; ++i) { float a[3]; value(pic.data() + size_t(f) * n * bpp, i, a); for (int q = 0; q < 3; ++q) o.put(char(uint8_t(m[i] == 1 ? (q == 1 ? 0 : 255) : a[q]))); } } }
        return 0;
    }
    float ms = 0; const auto truth = run(1, {"every frame", 0, 0}, &ms); std::printf("all  every frame  flicker %.3f  %.2f ms\n", flicker(truth), ms); save("every_frame", truth.back());
    for (const uint32_t spread : {2u, 3u, 4u}) { if (only && uint32_t(only) != spread) continue; for (const Way& w : {Way{"no game data", 0, 0}, Way{"edge guard", 1, 0}, Way{"game motion", 0, 1}, Way{"both", 1, 1}}) { if ((w.guard > 0 && !dn) || (w.follow > 0 && !mn)) continue; const auto r = run(spread, w, &ms); double e[2]; error(r, truth, e); std::printf("1/%u  %-12s all %.3f  edges %.3f  flicker %.3f  %.2f ms\n", spread, w.name, e[0], e[1], flicker(r), ms); std::fflush(stdout); save(std::string(w.name) + "_" + std::to_string(spread), r.back()); } }
    return ok ? 0 : 1;
} catch (const std::exception& e) { std::fprintf(stderr, "clip_test: %s\n", e.what()); return 1; }
