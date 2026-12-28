// guide_test: what the game's own depth and motion (amdnr_set_game_data) do for the picture, on a scene whose both are known.
//   guide_test [--size W H] [--frames N] [--preset native|quality|balanced|performance|ultra] [--spread 2|3|4|0 (all)] [--jitter] [--moving-only] [--wrong] [--alike] [--speed X] [--way "edge guard"|"game motion"|both|none] [--out DIR] [--gate] [--root DIR]
// A camera slides and turns over a floor with boxes, some of which move. The truth for the carry step is the same network run on every frame
// (spread 1, not steady): how far each way of carrying is from it, in 8-bit steps, everywhere and within 6 pixels of an object's edge.
// --jitter: depth and motion are of a picture shifted by up to half a pixel, as a game's are. --moving-only: vectors on what moves by itself only.
// --wrong: the vectors point elsewhere. --alike: every surface has the same brightness. --gate: fails unless no data is bit for bit what it is without, and the edges get better (--wrong: no worse).
#include "amdnr_vk.h"
#include "nrvk.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>
struct V { float x, y, z; };
static uint32_t hash(uint32_t a, uint32_t b, uint32_t c) { uint32_t h = a * 0x9E3779B1u ^ b * 0x85EBCA77u ^ c * 0xC2B2AE3Du; h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; return h ^ h >> 15; }
static float unit(uint32_t h) { return float(h >> 8) / 16777216.f; }
static float noise(float x, float y, uint32_t s) {
    const float fx = std::floor(x), fy = std::floor(y); const int X = int(fx), Y = int(fy); float u = x - fx, v = y - fy; u = u * u * (3 - 2 * u); v = v * v * (3 - 2 * v);
    const auto h = [&](int a, int b) { return unit(hash(uint32_t(a), uint32_t(b), s)); };
    return (h(X, Y) * (1 - u) + h(X + 1, Y) * u) * (1 - v) + (h(X, Y + 1) * (1 - u) + h(X + 1, Y + 1) * u) * v;
}
struct Camera { V at; float yaw; };
static float g_whole = 0;   // the last run's GPU time a frame, everything in it, the mean
static float g_speed = 1;   // of the camera and of what moves
static Camera camera(int f) { const float t = float(f) * g_speed; return {{2.2f * std::sin(t * 0.03f), 1.7f, t * 0.05f}, 0.2f * std::sin(t * 0.035f)}; }
struct Box { V lo, hi; uint32_t id; float swing; };
static float slide(const Box& b, int f) { return b.swing * std::sin(float(f) * g_speed * 0.11f + float(b.id)); }
struct Hit { float r, g, b, z, mx, my; uint32_t id; };
static const std::vector<Box> kBoxes = [] {
    std::vector<Box> v;
    for (uint32_t i = 0; i < 60; ++i) { const float x = (unit(hash(i, 1, 7)) - 0.5f) * 22, z = 4 + float(i) * 0.8f, s = 0.3f + unit(hash(i, 2, 7)) * 0.9f, h = 0.6f + unit(hash(i, 3, 7)) * 3.5f; if (std::fabs(x) > 1.5f) v.push_back({{x - s, 0, z - s}, {x + s, h, z + s}, i + 1, i % 3 ? 0.f : 0.9f}); }
    return v;
}();
static bool g_alike = false;   // every surface of one brightness: nothing but depth tells them apart
static Hit trace(int f, float px, float py, uint32_t W, uint32_t H) {
    const Camera c = camera(f), l = camera(f - 1); const float cs = std::cos(c.yaw), sn = std::sin(c.yaw), lc = std::cos(l.yaw), ls = std::sin(l.yaw), fov = 0.75f, aspect = float(W) / float(H);
    const float u = px / float(W), v = py / float(H), rx = (2 * u - 1) * fov * aspect, ry = (1 - 2 * v) * fov; const V d{rx * cs + sn, ry, cs - rx * sn};
    float best = 1e9f; const Box* on = nullptr; int side = 1;
    if (d.y < -1e-5f) { best = -c.at.y / d.y; if (best > 200) best = 1e9f; }
    for (const Box& b : kBoxes) {
        const float o[3] = {c.at.x - slide(b, f), c.at.y, c.at.z}, D[3] = {d.x, d.y, d.z}, lo[3] = {b.lo.x, b.lo.y, b.lo.z}, hi[3] = {b.hi.x, b.hi.y, b.hi.z}; float a = 1e-3f, e = best; int ax = 0; bool hit = true;
        for (int i = 0; i < 3 && hit; ++i) { const float inv = 1 / (std::fabs(D[i]) < 1e-8f ? 1e-8f : D[i]); float p = (lo[i] - o[i]) * inv, r = (hi[i] - o[i]) * inv; if (p > r) std::swap(p, r); if (p > a) { a = p; ax = i; } e = std::min(e, r); hit = a < e; }
        if (hit && a > 2e-3f) { best = a; on = &b; side = ax; }
    }
    Hit h{.45f + .2f * v, .6f + .15f * v, .85f, 1e9f, 0, 0, 0}; const float far = std::min(best, 1e5f);
    V p{c.at.x + d.x * far, c.at.y + d.y * far, c.at.z + d.z * far};
    if (best < 1e8f) {
        const float X = on ? p.x - slide(*on, f) : p.x, a = side == 0 ? p.z : X, b = side == 1 ? p.z : p.y, lod = std::min(1.f, 6 / best); const uint32_t id = on ? on->id : 0;
        const float t = .5f + (noise(a * 3, b * 3, id) - .5f) * .7f + (noise(a * 14, b * 14, id + 99) - .5f) * .7f * lod, s = side == 1 ? 1.f : side == 0 ? .55f : .75f;
        h.r = t * s * (.35f + .6f * unit(hash(id, 5, 1))); h.g = t * s * (.35f + .6f * unit(hash(id, 6, 1))); h.b = t * s * (.35f + .6f * unit(hash(id, 7, 1))); if (g_alike) { const float l = .2126f * h.r + .7152f * h.g + .0722f * h.b, w = (.30f + .06f * (t - .5f)) / std::max(l, .02f); h.r = std::min(h.r * w, 1.f); h.g = std::min(h.g * w, 1.f); h.b = std::min(h.b * w, 1.f); }
        h.z = best; h.id = on && on->swing > 0 ? 1 : 0;
        if (on) p.x += slide(*on, f - 1) - slide(*on, f);
    }
    const V w{p.x - l.at.x, p.y - l.at.y, p.z - l.at.z}; const float zz = w.x * ls + w.z * lc, xx = w.x * lc - w.z * ls;
    h.mx = (xx / zz / (fov * aspect) + 1) / 2 - u; h.my = (1 - w.y / zz / fov) / 2 - v;
    return h;
}
static uint16_t half(float f) { uint32_t x; std::memcpy(&x, &f, 4); const int e = int(x >> 23 & 255) - 112; if (e <= 0) return uint16_t(x >> 16 & 0x8000); return uint16_t((x >> 16 & 0x8000) | uint32_t(e) << 10 | (x >> 13 & 1023)); }
struct Shown { std::vector<uint8_t> rgba, edge, fresh;   // near an object's edge; come into view within the last three frames
    std::vector<float> depth, true_motion; std::vector<uint16_t> motion; };

int main(int argc, char** argv) try {
    setenv("EVERLIT_STALE_MS", "60000", 0);   // frames come slower here than in a game
    uint32_t W = 1920, H = 1200; int frames = 40, only = 0; bool jitter = false, moving = false, wrong = false, gate = false; std::string preset = "performance", out, what, root = std::string(std::getenv("HOME")) + "/.local/share/everlit/root";
    for (int i = 1; i < argc; ++i) { const std::string a = argv[i];
        if (a == "--size") { W = uint32_t(atoi(argv[++i])); H = uint32_t(atoi(argv[++i])); } else if (a == "--frames") frames = atoi(argv[++i]); else if (a == "--preset") preset = argv[++i]; else if (a == "--spread") only = atoi(argv[++i]); else if (a == "--jitter") jitter = true;
        else if (a == "--moving-only") moving = true; else if (a == "--wrong") wrong = true; else if (a == "--alike") g_alike = true; else if (a == "--speed") g_speed = float(atof(argv[++i])); else if (a == "--gate") gate = true; else if (a == "--way") what = argv[++i]; else if (a == "--out") out = argv[++i]; else if (a == "--root") root = argv[++i]; else return 2; }
    const size_t n = size_t(W) * H; std::vector<Shown> film(static_cast<size_t>(frames));
    {
        std::vector<std::thread> t; const uint32_t T = std::clamp(std::thread::hardware_concurrency() * 3 / 4, 1u, 16u); std::atomic<int> next{0};
        for (uint32_t k = 0; k < T; ++k) t.emplace_back([&] { for (int f; (f = next++) < frames;) {
            Shown& s = film[size_t(f)]; s.rgba.resize(4 * n); s.edge.assign(n, 0); s.depth.resize(n); s.motion.resize(2 * n); s.true_motion.resize(2 * n);
            const float jx = jitter ? unit(hash(uint32_t(f), 1, 3)) - .5f : 0, jy = jitter ? unit(hash(uint32_t(f), 2, 3)) - .5f : 0;
            for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) {
                const size_t i = size_t(y) * W + x; const Hit h = trace(f + 1, float(x) + .5f, float(y) + .5f, W, H), g = jitter ? trace(f + 1, float(x) + .5f + jx, float(y) + .5f + jy, W, H) : h;
                const float c[3] = {h.r, h.g, h.b}; for (int q = 0; q < 3; ++q) s.rgba[4 * i + size_t(q)] = uint8_t(255 * std::clamp(c[q], 0.f, 1.f)); s.rgba[4 * i + 3] = 255;
                s.true_motion[2 * i] = h.mx; s.true_motion[2 * i + 1] = h.my; s.depth[i] = g.z > 1e8f ? 0.f : 0.1f / g.z; float mx = g.mx, my = g.my; if (moving && !g.id) mx = my = 0; if (wrong) { mx = .02f; my = -.015f; }
                s.motion[2 * i] = half(mx); s.motion[2 * i + 1] = half(my);
            }
            std::vector<uint8_t> e(n, 0); const auto d = [&](size_t i) { return std::log2(std::max(s.depth[i], 1e-5f)); };
            for (uint32_t y = 1; y < H; ++y) for (uint32_t x = 1; x < W; ++x) { const size_t i = size_t(y) * W + x; e[i] = std::fabs(d(i) - d(i - 1)) > .35f || std::fabs(d(i) - d(i - W)) > .35f; }
            for (uint32_t y = 6; y + 6 < H; ++y) for (uint32_t x = 6; x + 6 < W; ++x) if (e[size_t(y) * W + x]) for (int v = -6; v <= 6; ++v) std::memset(&s.edge[size_t(int(y) + v) * W + x - 6], 1, 13);
        } });
        for (auto& x : t) x.join();
    }
    for (int f = 3; f < frames; ++f) {   // along the true motion, frame by frame, to where another object was
        Shown& s = film[size_t(f)]; s.fresh.assign(n, 0);
        for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) {
            float px = float(x) + .5f, py = float(y) + .5f; float z = film[size_t(f)].depth[size_t(y) * W + x];
            for (int b = 0; b < 3; ++b) {
                const Shown& t = film[size_t(f - b)]; const size_t i = size_t(py) * W + size_t(px); px += t.true_motion[2 * i] * float(W); py += t.true_motion[2 * i + 1] * float(H);
                if (px < 1 || py < 1 || px >= float(W) - 1 || py >= float(H) - 1) break;
                const float q = film[size_t(f - b - 1)].depth[size_t(py) * W + size_t(px)]; if (std::fabs(std::log2(std::max(q, 1e-5f) / std::max(z, 1e-5f))) > .35f) { s.fresh[size_t(y) * W + x] = 1; break; } z = q;
            }
        }
    }
    nrvk::Context ctx; ctx.create();
    auto image = ctx.image(W, H, VK_FORMAT_R8G8B8A8_UNORM, true), depth = ctx.image(W, H, VK_FORMAT_R32_SFLOAT, true), motion = ctx.image(W, H, VK_FORMAT_R16G16_SFLOAT, true);
    const std::string weights = std::string(std::getenv("HOME")) + "/.local/share/everlit/weights/310.9.16";
    AmdnrDevice dev{}; dev.instance = ctx.instance; dev.physical_device = ctx.physical; dev.device = ctx.device; dev.queue = ctx.queue; dev.queue_family = ctx.family;
    struct Way { const char* name; bool data; float guard, follow; };
    const auto run = [&](const char* q, uint32_t spread, const Way& w, float* ms) {
        AmdnrConfig cfg{}; cfg.weights_dir = weights.c_str(); cfg.shaders_dir = root.c_str(); cfg.temporal_cadence = 1; cfg.frame_format = VK_FORMAT_R8G8B8A8_UNORM; cfg.game_data = w.data;
        cfg.preset = !std::strcmp(q, "native") ? AMDNR_PRESET_NATIVE : !std::strcmp(q, "quality") ? AMDNR_PRESET_HIGH : !std::strcmp(q, "balanced") ? AMDNR_PRESET_BALANCED : !std::strcmp(q, "ultra") ? AMDNR_PRESET_FASTEST : AMDNR_PRESET_FASTER;
        AmdnrContext nr = nullptr; if (amdnr_create(&dev, &cfg, W, H, &nr)) throw std::runtime_error(amdnr_last_error(nullptr));
        const AmdnrControls k{1.0f, 203.0f, spread > 1 ? 1.0f : 0.0f, spread, 1.0f, 1.0f}; amdnr_set_controls(nr, &k);
        std::vector<std::vector<uint8_t>> r; double sum = 0; int got = 0; g_whole = 0;
        for (const Shown& s : film) {
            ctx.upload(image, s.rgba.data(), 4 * n); ctx.upload(depth, s.depth.data(), 4 * n); ctx.upload(motion, s.motion.data(), 4 * n);
            if (w.data) { AmdnrGameData g{depth.view, depth.layout, 0, w.guard, motion.view, motion.layout, 1, 1, 0, w.follow}; if (amdnr_set_game_data(nr, &g)) throw std::runtime_error(amdnr_last_error(nr)); }
            AmdnrFrame f{}; f.image = image.handle; f.format = VK_FORMAT_R8G8B8A8_UNORM; f.width = W; f.height = H; f.layout_before = f.layout_after = image.layout; f.colour_space = AMDNR_COLOUR_SDR;
            AmdnrResult e = AMDNR_OK; ctx.one_shot([&](VkCommandBuffer cmd) { e = amdnr_record_dispatch(nr, cmd, &f); }); if (e) throw std::runtime_error(amdnr_last_error(nr));
            r.emplace_back(4 * n); ctx.download(image, r.back().data(), 4 * n); if (r.size() > 10) { float p[5]; g_whole += (amdnr_get_last_gpu_time_ms(nr) - g_whole) / float(got + 1); amdnr_get_last_gpu_split_ms(nr, p); sum += p[3]; ++got; }
        }
        amdnr_destroy(nr); if (ms) *ms = float(sum / std::max(got, 1)); return r;
    };
    struct Err { double all, edge, fresh; };
    const auto error = [&](const std::vector<std::vector<uint8_t>>& a, const std::vector<std::vector<uint8_t>>& b) {
        double s[3] = {}; size_t c[3] = {};
        for (size_t f = 10; f < a.size(); ++f) for (size_t i = 0; i < n; ++i) { int v = 0; for (size_t q = 0; q < 3; ++q) v += std::abs(int(a[f][4 * i + q]) - int(b[f][4 * i + q])); const bool in[3] = {true, film[f].edge[i] != 0, film[f].fresh[i] != 0}; for (int k = 0; k < 3; ++k) if (in[k]) { s[k] += v; ++c[k]; } }
        for (int k = 0; k < 3; ++k) s[k] /= double(3 * std::max<size_t>(c[k], 1)); return Err{s[0], s[1], s[2]};
    };
    // how much the light it adds changes from frame to frame, followed along the true motion; places come into view left out
    const auto flicker = [&](const std::vector<std::vector<uint8_t>>& a) {
        double t = 0; size_t c = 0; for (size_t f = 11; f < a.size(); ++f) for (uint32_t y = 0; y < H; y += 2) for (uint32_t x = 0; x < W; x += 2) {
            const size_t i = size_t(y) * W + x; if (film[f].fresh[i]) continue;
            const float px = float(x) + film[f].true_motion[2 * i] * float(W), py = float(y) + film[f].true_motion[2 * i + 1] * float(H); if (px < 0 || py < 0 || px >= float(W - 1) || py >= float(H - 1)) continue;
            const size_t X = size_t(px), Y = size_t(py); const float u = px - float(X), v = py - float(Y), k[4] = {(1 - u) * (1 - v), u * (1 - v), (1 - u) * v, u * v}; const size_t j[4] = {Y * W + X, Y * W + X + 1, Y * W + W + X, Y * W + W + X + 1};
            float d = 0; for (size_t q = 0; q < 3; ++q) { d += float(a[f][4 * i + q]) - float(film[f].rgba[4 * i + q]); for (int n_ = 0; n_ < 4; ++n_) d -= k[n_] * (float(a[f - 1][4 * j[n_] + q]) - float(film[f - 1].rgba[4 * j[n_] + q])); }
            t += std::fabs(d) / 3; ++c; }
        return t / double(std::max<size_t>(c, 1)); };
    const auto save = [&](const std::string& name, const std::vector<uint8_t>& p) { if (!out.empty()) std::ofstream(out + "/" + name + ".rgba8", std::ios::binary).write(reinterpret_cast<const char*>(p.data()), long(p.size())); };
    const Way none{"off", false, 0, 0}, zero{"zero", true, 0, 0}, ways[3] = {{"edge guard", true, 1, 0}, {"game motion", true, 0, 1}, {"both", true, 1, 1}};
    const auto truth = run(preset.c_str(), 1, none, nullptr); const float own_ms = g_whole; const auto native = run("native", 1, none, nullptr); bool ok = true; const size_t pick = film.size() - 1; save("game", film[pick].rgba); save("every_frame", truth[pick]); save("native", native[pick]);
    const auto say = [&](uint32_t spread, const char* name, const Err& a, const Err& b, float ms, double fl) { std::printf("%s 1/%u  %-12s from every frame: all %.3f edges %.3f uncovered %.3f | from Native: all %.3f edges %.3f uncovered %.3f | %.2f of %.2f ms | flicker %.3f\n", preset.c_str(), spread, name, a.all, a.edge, a.fresh, b.all, b.edge, b.fresh, ms, g_whole, fl); std::fflush(stdout); };
    { const Err e{}; g_whole = own_ms; say(1, "every frame", e, error(truth, native), 0, flicker(truth)); }
    for (const uint32_t spread : {2u, 3u, 4u}) {
        if (only && uint32_t(only) != spread) continue;
        float ms = 0; const auto off = run(preset.c_str(), spread, none, &ms); const Err a = error(off, truth), an = error(off, native); save("off_" + std::to_string(spread), off[pick]);
        say(spread, "off", a, an, ms, flicker(off));
        if (gate) { const bool same = run(preset.c_str(), spread, zero, nullptr) == off; std::printf("no data: %s\n", same ? "bit for bit the same" : "DIFFERENT"); ok &= same; }
        for (const Way& w : ways) {
            if (!what.empty() && what != w.name) continue;
            const auto r = run(preset.c_str(), spread, w, &ms); const Err b = error(r, truth); std::string file = w.name; std::replace(file.begin(), file.end(), ' ', '_'); save(file + "_" + std::to_string(spread), r[pick]);
            const Err bn = error(r, native); say(spread, w.name, b, bn, ms, flicker(r));
            if (gate) ok &= wrong ? b.edge < 1.05 * a.edge && b.all < 1.05 * a.all : b.edge < a.edge && b.all < 1.01 * a.all;
        }
    }
    if (gate) std::printf("%s\n", ok ? "ok" : "WRONG");
    return ok ? 0 : 1;
} catch (const std::exception& e) { std::fprintf(stderr, "guide_test: %s\n", e.what()); return 1; }
