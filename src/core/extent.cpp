// What the network works at for a screen and a quality. Arithmetic only: the engine asks, and the desktop app's window
#include "extent.hpp"
#include "nr_native_plan.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

namespace amdnr::extent {
// ---- work-extent snapping (tools/vitpad.py, docs/GATES.md items 3 and 4) -------------------------------------
// Predicted GPU ms of OPT Ultra on the 8060S from the plan's token count; only the ordering matters here.
constexpr double kTokensA = 3.644144e-06, kTokensB = 0.7943;

struct PlanInfo { bool zero = false; double ms = 0; };

PlanInfo plan_info(uint32_t w, uint32_t h) {
    const std::string text = nr::make_native_plan(w, h, nr::NetworkModel::SmallFp8).text;
    struct Step { int block, layer, a, b; long tokens; std::string type; };
    std::vector<Step> steps;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream f(line);
        std::vector<std::string> t;
        for (std::string x; f >> x;) t.push_back(x);
        if (t.size() < 18) continue;
        steps.push_back({std::stoi(t[0]), std::stoi(t[1]), std::stoi(t[3]), std::stoi(t[4]), std::stol(t[5]), t[17]});
    }
    int vit_first = -1;
    long tokens = 0;
    for (const Step& s : steps) {
        tokens += s.tokens;
        if (s.type.rfind("CCVit1D", 0) == 0 && (vit_first < 0 || s.block < vit_first)) vit_first = s.block;
    }
    PlanInfo info;
    info.ms = kTokensA * double(tokens) + kTokensB;
    if (vit_first < 1) return info;
    auto get = [&](int block, int& a, int& b) {
        for (const Step& s : steps) if (s.block == block && s.layer == 0) { a = s.a; b = s.b; return; }
    };
    int hw = 0, ww = 0, hc = 0, wc = 0, rh = 0, rw = 0;
    get(0, hw, ww);
    get(vit_first - 1, hc, wc);
    get(vit_first, rh, rw);
    const int ih = (hw + 31) / 32, iw = (ww + 31) / 32;
    const int zr = (ih + 1) / 2, zc = (iw + 1) / 2, gr = (hc + 1) / 2, gc = (wc + 1) / 2;
    const int zero_rows = std::max(0, rh - std::max(zr, gr)), zero_cols = std::max(0, rw - std::max(zc, gc));
    info.zero = zero_rows > 0 || zero_cols > 0;
    return info;
}

// Extents that answer most like native for their time, measured with tests/size_test.cpp on two sets of 16 pictures
// (docs/GATES.md): how close the answer comes jumps with the exact extent, so a larger one is often worse. In order of
// cost; `widest`: the widest screen it is good on (0: any).
struct Extent { uint32_t w, h, widest; };
constexpr Extent k16x10[] = {{928, 576, 0}, {1024, 640, 0}, {1088, 672, 0}, {1136, 704, 1920}, {1280, 800, 0}, {1344, 832, 0}, {1408, 888, 1920},
                             {1552, 960, 0}, {1664, 1040, 0}, {1728, 1088, 0}, {1856, 1168, 0}, {2048, 1296, 0}, {2112, 1328, 0}, {2352, 1472, 0}};
constexpr Extent k16x9[] = {{960, 544, 0}, {1024, 576, 0}, {1088, 616, 0}, {1152, 640, 1920}, {1408, 800, 0}, {1600, 896, 0}, {1856, 1056, 0}, {2112, 1200, 0}};

// The dearest measured extent within `cost` for a picture of W x H; false: another shape, or out of the tables' range.
// `screen`: the width of the screen when W x H is a foveated run's picture, else 0. A foveated run may cost a little more
// than asked (10 %, at 16:9 13 %): the extents are few, and the next lower one loses more than that saves.
bool measured_extent(uint32_t W, uint32_t H, double cost, uint32_t screen, uint32_t* ow, uint32_t* oh) {
    const double aspect = double(W) / double(H);
    const auto pick = [&](const Extent* e, size_t n, double shape, double over) {
        if (std::fabs(aspect / shape - 1.0) > 0.015 || cost > plan_info(e[n - 1].w, e[n - 1].h).ms * 1.1) return false;
        for (size_t i = n; i-- > 0;)
            if (e[i].w <= W && e[i].h <= H && (!e[i].widest || (screen ? screen : W) <= e[i].widest) &&
                plan_info(e[i].w, e[i].h).ms <= cost * (screen ? over : 1.0) + 0.05) { *ow = e[i].w; *oh = e[i].h; return true; }
        return false;
    };
    return pick(k16x10, std::size(k16x10), 1.6, 1.10) || pick(k16x9, std::size(k16x9), 16.0 / 9.0, 1.13);
}

// The work extent for `scale` of W x H: a measured one, else the largest zero-padded extent (aspect within 1 %) whose predicted cost is
// at most the plain rounded extent's, else the zero-padded extent nearest in area. 1.0: the frame itself.
void snap_extent(uint32_t W, uint32_t H, float scale, uint32_t* ow, uint32_t* oh, uint32_t screen) {
    if (scale >= 0.999f) { *ow = W; *oh = H; return; }
    const auto r8 = [](double v) { return uint32_t(std::max(8.0, std::round(v / 8.0) * 8.0)); };
    const uint32_t rw = std::min(W, r8(W * scale)), rh = std::min(H, r8(H * scale));
    const double cost = plan_info(rw, rh).ms;
    if (measured_extent(W, H, cost, screen, ow, oh)) return;
    const double aspect = double(W) / double(H);
    uint32_t best_w = 0, best_h = 0;
    uint64_t best_px = 0;
    uint32_t near_w = 0, near_h = 0;
    double near_d = 1e300;
    for (int64_t w = int64_t(rw) - 96; w <= int64_t(rw) + 48; w += 8) {
        if (w < 64 || w > int64_t(W)) continue;
        const uint32_t base = r8(double(w) / aspect);
        for (int d : {-8, 0, 8}) {
            const int64_t h = int64_t(base) + d;
            if (h < 64 || h > int64_t(H) || std::fabs((double(w) / double(h)) / aspect - 1.0) > 0.01) continue;
            const PlanInfo p = plan_info(uint32_t(w), uint32_t(h));
            if (!p.zero) continue;
            const uint64_t px = uint64_t(w) * uint64_t(h);
            if (p.ms <= cost + 0.05 && px > best_px) { best_px = px; best_w = uint32_t(w); best_h = uint32_t(h); }
            const double dist = std::fabs(double(px) - double(rw) * double(rh));
            if (dist < near_d) { near_d = dist; near_w = uint32_t(w); near_h = uint32_t(h); }
        }
    }
    if (best_px) { *ow = best_w; *oh = best_h; return; }
    if (near_w) { *ow = near_w; *oh = near_h; return; }
    *ow = rw; *oh = rh;   // nothing safe nearby (tiny frames): the plain extent
}

// Faster: the smallest extents that still answer like native as well as Fast, Foveated does. Fastest: the smallest that still does a
// useful part of it; below, the time hardly falls (docs/GATES.md). The same on every screen they are at most half as wide as. Balanced and
// High, on screens around 2560 wide and at 1920: even steps between Fast and Native. None is ever foveated: squeezing them further only loses. False: another preset or shape, or a small frame.
bool fixed_extent(AmdnrPreset p, uint32_t W, uint32_t H, uint32_t* ow, uint32_t* oh, bool full) {
    const auto shape = [&](double s) { return std::fabs(double(W) / double(H) / s - 1.0) <= 0.015; };
    const bool tall = shape(1.6), wide = shape(16.0 / 9.0);
    if (full && (tall || wide) && (W == 1920 || (W >= 2560 && W <= 2880))) {   // the Full network's own, against its own Native (docs/GATES.md); elsewhere the small network's
        constexpr Extent own[2][2][3] = {{{{1600, 1000, 0}, {1344, 840, 0}, {992, 624, 0}}, {{1696, 952, 0}, {1424, 800, 0}, {1056, 592, 0}}},
                                         {{{1344, 896, 0}, {1280, 800, 0}, {944, 592, 0}}, {{1440, 808, 0}, {1152, 640, 0}, {1024, 576, 0}}}};
        const int n = p == AMDNR_PRESET_HIGH ? 0 : p == AMDNR_PRESET_BALANCED ? 1 : p == AMDNR_PRESET_FASTER ? 2 : -1;
        if (n >= 0) { const Extent e = own[W == 1920][wide][n]; *ow = e.w; *oh = e.h; return true; }
    }
    if ((p == AMDNR_PRESET_BALANCED || p == AMDNR_PRESET_HIGH) && (tall || wide) && W >= 2560 && W <= 2880) {
        const Extent e = p == AMDNR_PRESET_HIGH ? Extent{1472, 1040, 0} : Extent{1344, 832, 0};
        *ow = e.w; *oh = e.h;
        return true;
    }
    if (W == 1920 && (tall || wide) && (p == AMDNR_PRESET_HIGH || p == AMDNR_PRESET_BALANCED || p == AMDNR_PRESET_FASTER)) {   // measured there by themselves (docs/GATES.md)
        const Extent e = tall ? p == AMDNR_PRESET_HIGH ? Extent{1344, 896, 0} : p == AMDNR_PRESET_BALANCED ? Extent{1152, 816, 0} : Extent{960, 576, 0}
                              : p == AMDNR_PRESET_HIGH ? Extent{1408, 816, 0} : p == AMDNR_PRESET_BALANCED ? Extent{1152, 640, 0} : Extent{960, 544, 0};
        *ow = e.w; *oh = e.h;
        return true;
    }
    if ((p != AMDNR_PRESET_FASTER && p != AMDNR_PRESET_FASTEST) || (!tall && !wide)) return false;
    const bool measured = W >= 2560 && W <= 2880;   // where 896x560 was measured against 832x528
    const Extent e = p == AMDNR_PRESET_FASTEST ? Extent{640, 384, 0} : wide ? Extent{960, 544, 0} : measured ? Extent{896, 560, 0} : Extent{832, 528, 0};
    if (e.w * 2 > W) return false;
    *ow = e.w; *oh = e.h;
    return true;
}

// Full's smallest size keeps 49 to 52 % of its Native on screens 1920 wide and 35 to 37 % at 2560: under 45 % it is not worth its time
bool offered(AmdnrPreset p, uint32_t W, bool full) { return !full || p != AMDNR_PRESET_FASTEST || W <= 1920; }

// What the network runs at when the borders of w x h are squeezed, on a screen W wide; the middle has to stay pixel to pixel
bool fovea_fits(uint32_t w, uint32_t h, uint32_t nw, uint32_t nh) { return !((w - nw) % 2 || (h - nh) % 2 || nw > w || nh > h); }
void squeezed_extent(uint32_t w, uint32_t h, float share, uint32_t W, uint32_t* nw, uint32_t* nh) {
    if (w == 1920 && h == 1200 && share == 0.85f) { *nw = 1664; *nh = 1184; }   // Native there: 90 % of Native's change where 1728x1088 gives 87 %
    else snap_extent(w, h, share, nw, nh, W);
    if (!fovea_fits(w, h, *nw, *nh)) { *nw = w; *nh = h; }
}

float preset_scale(AmdnrPreset p, float custom) {
    switch (p) {
    case AMDNR_PRESET_NATIVE: return 1.0f;
    case AMDNR_PRESET_HIGH: return 0.85f;
    case AMDNR_PRESET_BALANCED: return 0.73f;
    case AMDNR_PRESET_FAST: return 0.59f;
    case AMDNR_PRESET_FASTER: return 0.50f;
    case AMDNR_PRESET_FASTEST: return 0.40f;
    case AMDNR_PRESET_CUSTOM: default: return custom;
    }
}

bool preset_extent(AmdnrPreset preset, bool foveated, uint32_t W, uint32_t H, uint32_t* width, uint32_t* height, bool full) {
    if (!offered(preset, W, full)) preset = AMDNR_PRESET_FASTER;
    uint32_t w = W, h = H, nw = 0, nh = 0;
    try {
        const bool least = fixed_extent(preset, W, H, &w, &h, full);
        if (!least) snap_extent(W, H, preset_scale(preset, 1.0f), &w, &h);
        nw = w; nh = h;
        if (foveated && !least) squeezed_extent(w, h, 0.85f, W, &nw, &nh);
        if (width) *width = nw; if (height) *height = nh;
        return !least;
    } catch (...) { if (width) *width = 0; if (height) *height = 0; return false; }
}
}  // namespace amdnr::extent
