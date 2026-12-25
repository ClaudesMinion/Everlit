// Does an image without a name hold the game's depth or motion? Plain numbers in, plain numbers out (docs/GATES.md, the game data probe)
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace amdnr {
constexpr float kDepthLine = 0.20f, kPlaneLine = 0.40f, kMotionLine = 0.55f;   // the lines a candidate has to be above
constexpr int kLockAfter = 60, kDropAfter = 3;

struct Cell { float luma, depth, vx, vy, mx, my, sure, unused; };   // amdnr_probe.comp's

struct DepthScore {
    bool alive = false, scored = false;   // not one flat value; the picture and it had edges to compare
    float score = 0;    // how much more often than by chance its steps lie on the picture's edges: 0 as chance has it, 1 always
    float plane = 0;    // the share of it that is made of planes, as real depth is and a picture's brightness is not
    float mid = 0;      // the middle value: nearly all of a scene lies at the far end of a depth buffer
    bool distance = false;   // it reads best as the distance itself, not as a depth buffer
    float lean = 0;     // the bottom of the screen less the top: above 0 near is the high end
    bool pass(bool typed) const { return score >= kDepthLine && (typed || plane >= kPlaneLine); }   // typed: made in a depth format
};
inline DepthScore score_depth(const std::vector<Cell>& c, int w, int h, bool typed) {
    DepthScore out; const size_t n = size_t(w) * h;
    if (c.size() < n || w < 48 || h < 32) return out;
    std::vector<float> v(n), s; for (size_t i = 0; i < n; ++i) { v[i] = c[i].depth; if (!std::isfinite(v[i])) return out; }
    s = v; std::sort(s.begin(), s.end());
    size_t run = 1, most = 1; for (size_t i = 1; i < n; ++i) { run = s[i] == s[i - 1] ? run + 1 : 1; most = std::max(most, run); }
    if (most > n * 98 / 100 || s[n - 1 - n / 100] == s[n / 100]) return out;
    out.alive = true; out.mid = s[n / 2];
    double top = 0, low = 0; for (int y = 0; y < h / 4; ++y) for (int x = 0; x < w; ++x) { top += v[size_t(y) * w + x]; low += v[size_t(h - 1 - y) * w + x]; }
    out.lean = float((low - top) / (std::fabs(low) + std::fabs(top) + 1e-12));

    // the picture's edges, a cell wide of them each way: the best fifth
    std::vector<float> g(n, 0.f), e(n, 0.f);
    for (int y = 1; y < h - 1; ++y) for (int x = 1; x < w - 1; ++x) { const size_t i = size_t(y) * w + x; g[i] = std::max(std::fabs(c[i + 1].luma - c[i - 1].luma), std::fabs(c[i + w].luma - c[i - w].luma)); }
    for (int y = 1; y < h - 1; ++y) for (int x = 1; x < w - 1; ++x) { const size_t i = size_t(y) * w + x; for (const long o : {-1L - w, long(-w), 1L - w, -1L, 0L, 1L, w - 1L, long(w), w + 1L}) e[i] = std::max(e[i], g[size_t(long(i) + o)]); }
    s = e; std::nth_element(s.begin(), s.begin() + long(n * 8 / 10), s.end()); const float edge = std::max(s[n * 8 / 10], 0.012f);

    // a step: where it bends, for a plane is a straight line in a depth buffer. Against the far end's value, which end that may be
    for (int form = 0; form < (typed ? 2 : 3); ++form) {
        const auto at = [&](size_t i) { return form == 0 ? v[i] : form == 1 ? 1.0f - v[i] : 1.0f / std::max(std::fabs(v[i]), 1e-6f); };
        std::vector<float> d(n, 0.f); size_t flat = 0, sloped = 0;
        for (int y = 1; y < h - 1; ++y) for (int x = 1; x < w - 1; ++x) {
            const size_t i = size_t(y) * w + x; const float m = at(i);
            for (const size_t o : {size_t(1), size_t(w)}) {
                const float a = at(i - o), b = at(i + o), bend = std::fabs(a - 2 * m + b), slope = std::fabs(b - a), big = std::max({std::fabs(a), std::fabs(b), std::fabs(m)});
                if (big < 1e-9f) continue;
                d[i] = std::max(d[i], bend / big);
                if (slope > 1e-5f * big) { ++sloped; flat += bend < 0.2f * slope; }
            }
        }
        const float plane = sloped > n / 20 ? float(flat) / float(sloped) : 0;
        s = d; std::nth_element(s.begin(), s.begin() + long(n * 94 / 100), s.end()); const float step = std::max(s[n * 94 / 100], 0.02f);
        const auto hits = [&](int dx, int dy) { size_t on = 0, all = 0;
            for (int y = 1; y < h - 1; ++y) for (int x = 1; x < w - 1; ++x) if (d[size_t(y) * w + x] >= step) { const int X = x + dx, Y = y + dy; if (X < 1 || Y < 1 || X >= w - 1 || Y >= h - 1) continue; ++all; on += e[size_t(Y) * w + X] >= edge; }
            return all > n / 400 ? float(on) / float(all) : -1.f; };
        const float hit = hits(0, 0); if (hit < 0) continue;
        float chance = 0; int k = 0; for (const auto& [dx, dy] : {std::pair{13, 0}, {-13, 0}, {0, 9}, {0, -9}, {19, 7}, {-19, -7}, {21, -8}, {-21, 8}}) if (const float q = hits(dx, dy); q >= 0) { chance += q; ++k; }
        if (!k) continue;
        chance /= float(k); out.scored = true;
        const float score = (hit - chance) / std::max(1 - chance, 0.05f);
        if (typed ? score > out.score : plane + score > out.plane + out.score) { out.score = std::max(score, 0.f); out.plane = plane; out.distance = form == 2; }
    }
    return out;
}

struct MotionScore {
    bool alive = false, scored = false;   // some vector is not zero; the camera moved and our own motion was there to compare
    float score = 0;     // the share of moving, textured, covered cells where it agrees with ours
    float covered = 0;   // the share of the screen with a vector
    int unit = 0, flip = 0;   // 0 parts of the frame, 1 of half of it, 2 pixels of its own; flip 1: x, 2: y the other way than last less now
    bool pass() const { return score >= kMotionLine; }
};
inline MotionScore score_motion(const std::vector<Cell>& c, int w, int h, int cw, int ch, float zero, float net_w, float net_h) {
    MotionScore out; const size_t n = size_t(w) * h; if (c.size() < n) return out;
    std::vector<size_t> use; size_t with = 0; double all = 0;
    for (int y = 1; y < h - 1; ++y) for (int x = 1; x < w - 1; ++x) {
        const size_t i = size_t(y) * w + x; const Cell& a = c[i];
        if (!std::isfinite(a.vx) || !std::isfinite(a.vy)) return out;
        const bool on = std::fabs(a.vx - zero) + std::fabs(a.vy - zero) > 1e-7f; with += on;
        const float tex = std::fabs(c[i + 1].luma - c[i - 1].luma) + std::fabs(c[i + w].luma - c[i - w].luma), px = std::hypot(a.mx * net_w, a.my * net_h);
        if (a.sure > 0.6f && tex > 0.02f && px > 1.0f) { all += 1; if (on) use.push_back(i); }
    }
    out.covered = float(double(with) / double(n)); out.alive = with > n / 1000;
    if (!out.alive || all < double(n) / 50 || use.size() < 60) return out;
    out.scored = true;
    for (int unit = 0; unit < 3; ++unit) for (int flip = 0; flip < 4; ++flip) {
        const float ux = (unit == 0 ? 1.f : unit == 1 ? .5f : 1.f / float(cw)) * (flip & 1 ? -1.f : 1.f), uy = (unit == 0 ? 1.f : unit == 1 ? .5f : 1.f / float(ch)) * (flip & 2 ? -1.f : 1.f); size_t ok = 0;
        for (const size_t i : use) { const float mx = c[i].mx * net_w, my = c[i].my * net_h; ok += std::hypot((c[i].vx - zero) * ux * net_w - mx, (c[i].vy - zero) * uy * net_h - my) < 0.8f + 0.25f * std::hypot(mx, my); }
        if (const float q = float(ok) / float(use.size()); q > out.score) { out.score = q; out.unit = unit; out.flip = flip; }
    }
    return out;
}
}  // namespace amdnr
