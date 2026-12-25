// nr_bench <root> <in.rgba8> <width> <height> <frames> [network] [layers]
//
// GPU cost of upstream's nr::Runtime on one frame, repeated: the runtime's own timestamp pair
// (Runtime::last_gpu_ms) per frame, not wall time. <root> holds dlssnr-amd/{shaders/, CC_*.bin}
// (and experimental/shaders/ for network 4). network: 0 SILVER, 1 SMALL_FP8 (default), 2 SMALL_FP8_OPTIMIZED, 4 EXPERIMENTAL.
// layers (network 2): 0/1 Quality, 2 Performance, 3 Ultra Performance (int4: the nr_bench_int4 build).
// BENCH_OUT=<file>: after timing, one pass on a freshly uploaded frame, written as RGBA8 (the timed passes
// process the image in place over and over, so their result is not a single application).
// BENCH_COMPOSE="<full.rgba8> <W> <H> <dir>": after BENCH_OUT, the composition stage (upstream wilsjo2_resolve.comp,
// SDR passthrough as a game's SDR frame gets it) puts the network's answer onto the full W x H frame in each
// enlargement mode, written as <dir>/<mode>.rgba8. Needs BENCH_W2 = the wilsjo2 shader folder.
// BENCH_HEALTH=1: broken and far too large values of the network's change on a fresh frame (health.hpp); exit 3 if there are any too many.
// BENCH_INTERVAL=N (N>=2) runs the temporal path (record_engine, zero motion) at cadence N, so frames
// that run the network (NR_FULL) and frames that reuse its edit (NR_REUSE) show up as two clusters.
// Adapted from upstream linux/test/run_frame.cpp.
#include "nr_runtime.hpp"
#include "nrvk.hpp"
#include "nr_wilsjo2.hpp"
#include "health.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>

static uint16_t to_half(float f) {
    if (f <= 0.0f) return 0;
    uint32_t u; std::memcpy(&u, &f, 4);
    const int e = int((u >> 23) & 0xFF) - 127 + 15;
    if (e <= 0) return 0;
    uint32_t h = (uint32_t(e) << 10) | ((u & 0x7FFFFFu) >> 13);
    const uint32_t rest = u & 0x1FFFu;
    if (rest > 0x1000u || (rest == 0x1000u && (h & 1u))) ++h;
    return uint16_t(h);
}

static double pct(std::vector<float> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, size_t(p * (v.size() - 1) + 0.5))];
}

static std::vector<uint8_t> to_rgba8(const std::vector<uint16_t>& got) {
    std::vector<uint8_t> rgba(got.size());
    for (size_t i = 0; i < got.size(); ++i) {
        const uint16_t h = got[i];
        const int e = (h >> 10) & 0x1F, m = h & 0x3FF;
        float f = e == 0 ? std::ldexp(float(m), -24) : std::ldexp(float(m | 0x400), e - 25);
        if (h & 0x8000) f = -f;
        rgba[i] = uint8_t(std::lround(std::fmin(1.0f, std::fmax(0.0f, f)) * 255.0f));
    }
    return rgba;
}

// The composition stage on the answer now in `answer` (work size), against the frame that was downscaled to make the
// network's input (`proxy_half`, its RGBA16F); see BENCH_COMPOSE above.
static void compose(nrvk::Context& ctx, const nr::HostDevice& host, nrvk::Context::Image& answer,
                    const std::vector<uint16_t>& proxy_half, const char* spec) {
    namespace w2 = nr::wilsjo2;
    char path[1024], dir[1024]; unsigned W = 0, H = 0;
    if (std::sscanf(spec, "%1023s %u %u %1023s", path, &W, &H, dir) != 4) throw std::runtime_error("BENCH_COMPOSE: <full> <W> <H> <dir>");
    const char* shaders = std::getenv("BENCH_W2");
    if (!shaders) throw std::runtime_error("BENCH_COMPOSE needs BENCH_W2");
    std::ifstream file(path, std::ios::binary);
    const std::vector<uint8_t> full((std::istreambuf_iterator<char>(file)), {});
    if (full.size() != size_t(W) * H * 4) throw std::runtime_error("BENCH_COMPOSE: full frame size");
    std::vector<uint16_t> full_half(full.size());
    for (size_t i = 0; i < full.size(); ++i) full_half[i] = to_half(float(full[i]) / 255.0f);
    const VkFormat f16 = VK_FORMAT_R16G16B16A16_SFLOAT;
    auto proxy = ctx.image(answer.w, answer.h, f16, true, true, true);
    auto orig = ctx.image(W, H, f16, true, true, true);
    auto target = ctx.image(W, H, f16, true, true, true);
    auto classic = ctx.image(W, H, f16, true, true, true);
    ctx.upload(proxy, proxy_half.data(), proxy_half.size() * 2);
    ctx.upload(orig, full_half.data(), full_half.size() * 2);
    for (auto* im : {&answer, &proxy, &orig, &target, &classic}) ctx.transition(*im, VK_IMAGE_LAYOUT_GENERAL);
    const auto as = [](const nrvk::Context::Image& im) {
        w2::Image r; r.image = im.handle; r.format = im.format; r.width = im.w; r.height = im.h;
        r.layout = VK_IMAGE_LAYOUT_GENERAL; return r;
    };
    w2::Stage stage(host, shaders);
    const bool native = answer.w == W && answer.h == H;
    const float scale = float(answer.w) / float(W);
    struct M { const char* name; uint32_t transfer, scaler; };
    std::vector<M> modes = native ? std::vector<M>{{"composed", 1, 0}} :
        std::vector<M>{{"bilinear", 0, 0}, {"matched", 1, 0}, {"field", 2, 0}, {"edge", 3, 0},
                       {"classic-bilinear", 4, 0}, {"classic-catmull", 4, 1}, {"classic-lanczos", 4, 2}, {"classic-easu", 4, 3}};
    // BENCH_COMPOSE_T="1.25,1.5": also edge-aware (composed at native) at these Detail strengths (TransferStrength),
    // written as edge_t<value>.rgba8 / composed_t<value>.rgba8
    std::vector<float> strengths(modes.size(), 1.0f);
    std::vector<std::string> names;
    for (const M& m : modes) names.push_back(m.name);
    if (const char* ts = std::getenv("BENCH_COMPOSE_T")) {
        std::string list = ts;
        for (size_t at = 0; at <= list.size();) {
            const size_t comma = std::min(list.find(',', at), list.size());
            const std::string v = list.substr(at, comma - at);
            at = comma + 1;
            if (v.empty()) continue;
            modes.push_back(native ? M{"composed", 1, 0} : M{"edge", 3, 0});
            strengths.push_back(std::stof(v));
            names.push_back(std::string(native ? "composed" : "edge") + "_t" + v);
        }
    }
    for (size_t mi = 0; mi < modes.size(); ++mi) {
        const M& m = modes[mi];
        w2::Settings s;
        s.transfer = m.transfer;
        s.transfer_strength = strengths[mi];
        ctx.one_shot([&](VkCommandBuffer cmd) {
            w2::Image t1 = as(answer);
            if (m.transfer == 4 && !native) {
                w2::Dispatch c;
                c.t0 = as(answer); c.u0 = as(classic);
                c.constants.mode = w2::kClassicUp; c.constants.width = W; c.constants.height = H;
                c.constants.debug_view = m.scaler;
                stage.record(cmd, c);
                t1 = as(classic);
            }
            w2::Dispatch d;
            d.t0 = as(proxy); d.t1 = t1; d.t2 = as(orig); d.u0 = as(target);
            d.constants = w2::resolve_constants(s, w2::Constants{}, true, W, H, scale);
            stage.record(cmd, d);
            stage.end_recording();
        });
        std::vector<uint16_t> got(full_half.size());
        ctx.download(target, got.data(), got.size() * 2);
        const auto rgba = to_rgba8(got);
        const std::string out = std::string(dir) + "/" + names[mi] + ".rgba8";
        std::ofstream(out, std::ios::binary).write(reinterpret_cast<const char*>(rgba.data()), std::streamsize(rgba.size()));
        std::printf("composed %s\n", out.c_str());
    }
}

int main(int argc, char** argv) try {
    if (argc < 6) { std::fprintf(stderr, "usage: nr_bench <root> <in.rgba8> <w> <h> <frames> [network]\n"); return 2; }
    const uint32_t width = uint32_t(atoi(argv[3])), height = uint32_t(atoi(argv[4]));
    const int frames = atoi(argv[5]);
    const int network = argc > 6 ? atoi(argv[6]) : 1;
    const int layers = argc > 7 ? atoi(argv[7]) : -1;
    const int interval = std::getenv("BENCH_INTERVAL") ? atoi(std::getenv("BENCH_INTERVAL")) : 1;
    const bool engine = interval >= 2;

    std::ifstream file(argv[2], std::ios::binary);
    const std::vector<uint8_t> input((std::istreambuf_iterator<char>(file)), {});
    if (input.size() != size_t(width) * height * 4) { std::fprintf(stderr, "input is not %ux%u RGBA8\n", width, height); return 2; }
    // RGBA16F with sampled+storage usage, as an engine hands it over: the network works on it in place.
    std::vector<uint16_t> half(input.size());
    for (size_t i = 0; i < input.size(); ++i) half[i] = to_half(float(input[i]) / 255.0f);
    const VkFormat format = VK_FORMAT_R16G16B16A16_SFLOAT;

    nrvk::Context ctx;
    ctx.create();
    auto image = ctx.image(width, height, format, true, true, true);
    ctx.upload(image, half.data(), half.size() * 2);

    nr::HostDevice host;
    host.instance = ctx.instance; host.physical = ctx.physical; host.device = ctx.device;
    host.queue = ctx.queue; host.queue_family = ctx.family;
    nr::RuntimeConfig config;
    config.root = argv[1]; config.width = width; config.height = height;
    config.colour_format = format; config.network = network; config.layers = layers;
    config.reuse = engine;   // the cadence's stored edit and motion accumulator (RDNA3 seamless N)
    nr::TemporalConfig temporal;
    temporal.enable = engine;
    temporal.shaders = std::string(argv[1]) + "/dlssnr-amd/shaders/temporal";
    nr::Runtime runtime(host, config, nr::ControlMaskConfig{}, temporal);
    std::printf("device %s | network %d experimental %d optimized %d", ctx.gpu_name.c_str(),
                int(runtime.network()), int(runtime.small_fp8_experimental()), int(runtime.small_fp8_optimized()));
#if NR_INT4
    std::printf(" layers %d int4 %d", runtime.layers(), int(runtime.int4()));
#endif
    std::printf(" | %ux%u | interval %d\n", width, height, interval);

    nr::ColourFrame frame;
    frame.image = image.handle; frame.format = format; frame.width = width; frame.height = height;
    frame.before = image.layout; frame.after = image.layout;
    frame.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                  VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
    nr::Controls controls;
    controls.temporal.interval = interval;
    controls.reuse_every = engine ? interval : 0;   // what the runtime's cadence actually reads
    nrvk::Context::Image motion{};
    nr::EngineFrame ef;
    if (engine) {
        motion = ctx.image(width, height, VK_FORMAT_R16G16_SFLOAT, true, true, true);
        const std::vector<uint8_t> zero(size_t(width) * height * 4, 0);
        ctx.upload(motion, zero.data(), zero.size());
        ef.colour = frame;
        ef.motion.image = motion.handle; ef.motion.format = VK_FORMAT_R16G16_SFLOAT;
        ef.motion.width = width; ef.motion.height = height;
        ef.motion.before = motion.layout; ef.motion.after = motion.layout;
        ef.motion.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
        ef.feature = 1;
    }
    auto pass = [&] {
        nr::RecordResult r{};
        if (engine) {
            ctx.one_shot([&](VkCommandBuffer cmd) { r = runtime.record_engine(cmd, ef, controls).frame; });
            ef.reset = false;
        } else {
            ctx.one_shot([&](VkCommandBuffer cmd) { r = runtime.record(cmd, frame, controls); });
        }
        if (!r.applied) throw std::runtime_error("the network was not applied");
    };

    for (int i = 0; i < 8; ++i) pass();                    // warm-up: pipelines, first touch, timing ring
    std::vector<float> gpu, wall;
    float last = -1;
    for (int i = 0; i < frames; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        pass();
        wall.push_back(std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count());
        // The timing ring is read without waiting: 0 means this frame's pair is not back yet.
        const float g = runtime.last_gpu_ms();
        if (g > 0) gpu.push_back(g);
        last = g;
    }
    (void)last;
    const auto tc = runtime.temporal_counts();
    std::printf("gpu_ms  n=%zu p50 %.2f  p95 %.2f  min %.2f  max %.2f  | avg %.2f network %.2f\n",
                gpu.size(), pct(gpu, .5), pct(gpu, .95), pct(gpu, 0), pct(gpu, 1), runtime.average_gpu_ms(), runtime.average_network_ms());
    if (engine) {
        // Two clusters, from the per-frame wall times (every frame has one; the GPU ring reports only some):
        // split at the midpoint of min and max. Each frame is submitted and waited on its own, so wall ~ GPU.
        const float mid = (pct(wall, 0) + pct(wall, 1)) / 2;
        std::vector<float> hi, lo;
        for (float g : wall) (g > mid ? hi : lo).push_back(g);
        std::printf("NR_FULL  n=%zu p50 %.2f max %.2f | NR_REUSE n=%zu p50 %.2f max %.2f | counts full %llu reconstructed %llu\n",
                    hi.size(), pct(hi, .5), pct(hi, 1), lo.size(), pct(lo, .5), pct(lo, 1),
                    (unsigned long long)tc.full, (unsigned long long)tc.reconstructed);
    }
    std::printf("wall_ms p50 %.2f (submit+wait per frame)\n", pct(wall, .5));
    if (std::getenv("BENCH_HEALTH")) {
        ctx.upload(image, half.data(), half.size() * 2);
        pass();
        std::vector<uint16_t> got(half.size()); ctx.download(image, got.data(), got.size() * 2);
        const auto value = [](uint16_t h) {
            const int e = (h >> 10) & 0x1F, m = h & 0x3FF;
            const float f = e == 31 ? (m ? NAN : INFINITY) : e == 0 ? std::ldexp(float(m), -24) : std::ldexp(float(m | 0x400), e - 25);
            return h & 0x8000 ? -f : f;
        };
        Health health; for (size_t i = 0; i < got.size(); ++i) if (i % 4 < 3) health.add(value(half[i]), value(got[i]));
        health.print("network");
        if (!Health::works() || !health.good()) return 3;
    }
    if (const char* out = std::getenv("BENCH_OUT")) {
        if (engine) throw std::runtime_error("BENCH_OUT is for single-frame runs (no BENCH_INTERVAL)");
        ctx.upload(image, half.data(), half.size() * 2);
        pass();
        std::vector<uint16_t> got(half.size());
        ctx.download(image, got.data(), got.size() * 2);
        std::vector<uint8_t> rgba(got.size());
        for (size_t i = 0; i < got.size(); ++i) {
            const uint16_t h = got[i];
            const int e = (h >> 10) & 0x1F, m = h & 0x3FF;
            float f = e == 0 ? std::ldexp(float(m), -24) : std::ldexp(float(m | 0x400), e - 25);
            if (h & 0x8000) f = -f;
            rgba[i] = uint8_t(std::lround(std::fmin(1.0f, std::fmax(0.0f, f)) * 255.0f));
        }
        std::ofstream(out, std::ios::binary).write(reinterpret_cast<const char*>(rgba.data()), std::streamsize(rgba.size()));
        std::printf("wrote %s\n", out);
        if (const char* comp = std::getenv("BENCH_COMPOSE")) compose(ctx, host, image, half, comp);
    }
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}
