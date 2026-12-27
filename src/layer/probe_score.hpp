// Does an image without a name hold the game's depth or motion? Plain numbers in, plain numbers out (docs/GATES.md, the game data probe)
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <map>
#include <string>
#include <vector>

namespace amdnr {
constexpr float kDepthLine = 0.20f, kPlaneLine = 0.40f, kPlaneTyped = 0.20f, kMotionLine = 0.55f;   // the lines a candidate has to be above; kPlaneTyped: made in a depth format
constexpr float kDepthWrong = 0.07f, kMotionWrong = 0.25f;   // no better than chance (wrong images in RDR 0.00 to 0.03 and 0.07 to 0.14, vectors at random 0.17)

// One check of the image in use. kUnsure: the picture gives nothing to judge by (still, dark, a menu, loading), which is no failure
enum class Verdict { kPass, kUnsure, kMarginal, kWrong };
// The image in use (docs/GATES.md, step 1.4). Its checks lead a weight, slowly, so that nothing is seen to switch: a hard scene lowers it, and it comes back.
// Only a full second of plainly wrong ones, or no image, stops it at once; it returns by itself after three good seconds
struct Health {
    static constexpr double kHard = 1.0, kHealed = 3.0, kGap = 2.0; static constexpr float kSlow = 2.0f, kFade = 5.0f, kDoubt = 0.5f;   // kDoubt: where a scene that is only under the line leads, above the 0.3 that 1/3 and 1/4 need
    float weight = 0, target = 1; bool resting = false, waiting = false, fading = false;   // resting: after a hard failure. waiting: just learned, for the next cut. fading: coming back
    uint32_t checks = 0, passes = 0, wrong = 0, good = 0, failures = 0, off = 0; float before = 1;   // off: checks in a row that did not pass; before: where the weight was led before the first of them
    double wrong_since = 0, good_since = 0, last = -10;
    void begin(bool at_once) { *this = {.failures = failures}; weight = at_once ? 1.f : 0.f; waiting = !at_once; }
    void fail() { if (!resting) ++failures; weight = 0; resting = true; fading = waiting = false; wrong = good = off = 0; }
    bool check(Verdict v, double now) {   // true: a hard failure, now
        // one bad check and then nothing to judge by: it was the cut to a loading screen, which nothing explains, and must not lead the weight for as long as the screen lasts
        if (v == Verdict::kUnsure) { if (off == 1 && !resting) { target = before; off = wrong = 0; } return false; }
        if (now - last > kGap) wrong = good = off = 0;   // from before a menu
        last = now; ++checks; passes += v == Verdict::kPass;
        if (v != Verdict::kWrong) wrong = 0; else if (!wrong++) wrong_since = now;
        if (v != Verdict::kPass) good = 0; else if (!good++) good_since = now;
        if (v == Verdict::kPass) off = 0; else if (!off++) before = target;
        target = v == Verdict::kPass ? 1.f : v == Verdict::kMarginal ? kDoubt : 0.f;
        if (resting) { if (good >= 5 && now - good_since >= kHealed) { resting = false; fading = true; target = 1; } return false; }
        if (wrong < 3 || now - wrong_since < kHard - 0.05) return false;
        fail(); return true;
    }
    void step(float dt, bool cut) {   // once a frame
        if (resting) { weight = 0; return; }
        if (cut && (waiting || fading)) { waiting = fading = false; weight = target; }
        if (waiting) return;
        const float by = dt / (fading ? kFade : kSlow); weight = weight < target ? std::min(target, weight + by) : std::max(target, weight - by);
        if (weight >= target) fading = false;
    }
};

struct Cell { float luma, depth, vx, vy, mx, my, sure, still, ours, by[12], unused[3]; };   // amdnr_probe.comp's. From `still` on: how far this place is from the last picture where it is,
// moved by our motion, and by the candidate's in each way it may be written (unit * 4 + flip); 9: cannot tell

struct DepthScore {
    bool alive = false, scored = false, broken = false;   // not one flat value; the picture and it had edges to compare; not numbers
    float score = 0;    // how much more often than by chance its steps lie on the picture's edges: 0 as chance has it, 1 always
    float plane = 0;    // the share of it that is made of planes, as real depth is and a picture's brightness is not
    float mid = 0;      // the middle value: nearly all of a scene lies at the far end of a depth buffer
    bool distance = false;   // it reads best as the distance itself, not as a depth buffer
    float low = 0, high = 0;   // nearly all its values lie between, for showing it
    float lean = 0;     // the bottom of the screen less the top: above 0 near is the high end
    bool pass(bool typed) const { return score >= kDepthLine && plane >= (typed ? kPlaneTyped : kPlaneLine); }   // typed: made in a depth format
    Verdict verdict(bool typed) const { return broken ? Verdict::kWrong : !alive || !scored ? Verdict::kUnsure : pass(typed) ? Verdict::kPass : score < kDepthWrong ? Verdict::kWrong : Verdict::kMarginal; }
};
inline DepthScore score_depth(const std::vector<Cell>& c, int w, int h, bool typed) {
    DepthScore out; const size_t n = size_t(w) * h;
    if (c.size() < n || w < 48 || h < 32) return out;
    std::vector<float> v(n), s; for (size_t i = 0; i < n; ++i) { v[i] = c[i].depth; if (!std::isfinite(v[i])) { out.broken = true; return out; } }
    s = v; std::sort(s.begin(), s.end());
    size_t run = 1, most = 1; for (size_t i = 1; i < n; ++i) { run = s[i] == s[i - 1] ? run + 1 : 1; most = std::max(most, run); }
    if (most > n * 98 / 100 || s[n - 1 - n / 100] == s[n / 100]) return out;
    out.alive = true; out.mid = s[n / 2]; out.low = s[n / 50]; out.high = s[n - 1 - n / 50];
    double top = 0, low = 0; for (int y = 0; y < h / 4; ++y) for (int x = 0; x < w; ++x) { top += v[size_t(y) * w + x]; low += v[size_t(h - 1 - y) * w + x]; }
    out.lean = float((low - top) / (std::fabs(low) + std::fabs(top) + 1e-12));

    // the picture's edges, a cell wide of them each way: the best fifth
    std::vector<float> g(n, 0.f), e(n, 0.f);
    for (int y = 1; y < h - 1; ++y) for (int x = 1; x < w - 1; ++x) { const size_t i = size_t(y) * w + x; g[i] = std::max(std::fabs(c[i + 1].luma - c[i - 1].luma), std::fabs(c[i + w].luma - c[i - w].luma)); }
    for (int y = 1; y < h - 1; ++y) for (int x = 1; x < w - 1; ++x) { const size_t i = size_t(y) * w + x; for (const long o : {-1L - w, long(-w), 1L - w, -1L, 0L, 1L, w - 1L, long(w), w + 1L}) e[i] = std::max(e[i], g[size_t(long(i) + o)]); }
    s = e; std::nth_element(s.begin(), s.begin() + long(n * 8 / 10), s.end()); const float edge = std::max(s[n * 8 / 10], 0.012f);
    if (size_t(std::count_if(e.begin(), e.end(), [&](float x) { return x >= edge; })) < n / 20) return out;   // a dark or empty picture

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
        if (typed && sloped <= n / 20) continue;   // flat pieces: a mask, not a scene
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
    bool alive = false, scored = false, broken = false, moving = false;   // some vector is not zero; the camera moved and our own motion was there to compare; not numbers; by our own motion the picture moves
    float score = 0;     // the share of moving, textured, covered cells where it agrees with ours
    float covered = 0;   // the share of the screen with a vector
    int unit = 0, flip = 0;   // 0 parts of the frame, 1 of half of it, 2 pixels of its own; flip 1: x, 2: y the other way than last less now
    bool pass() const { return score >= kMotionLine; }
    Verdict verdict() const { return broken || (!alive && moving) ? Verdict::kWrong : !alive || !scored ? Verdict::kUnsure : pass() ? Verdict::kPass : score < kMotionWrong ? Verdict::kWrong : Verdict::kMarginal; }
};
inline MotionScore score_motion(const std::vector<Cell>& c, int w, int h, int cw, int ch, float zero, float net_w, float net_h) {
    MotionScore out; const size_t n = size_t(w) * h; if (c.size() < n) return out;
    std::vector<size_t> use; size_t with = 0; double all = 0;
    for (int y = 1; y < h - 1; ++y) for (int x = 1; x < w - 1; ++x) {
        const size_t i = size_t(y) * w + x; const Cell& a = c[i];
        if (!std::isfinite(a.vx) || !std::isfinite(a.vy)) { out.broken = true; return out; }
        const bool on = std::fabs(a.vx - zero) + std::fabs(a.vy - zero) > 1e-7f; with += on;
        const float tex = std::fabs(c[i + 1].luma - c[i - 1].luma) + std::fabs(c[i + w].luma - c[i - w].luma), px = std::hypot(a.mx * net_w, a.my * net_h);
        if (a.sure > 0.6f && tex > 0.02f && px > 1.0f) { all += 1; if (on) use.push_back(i); }
    }
    out.covered = float(double(with) / double(n)); out.alive = with > n / 1000;
    out.moving = all >= double(n) / 50;
    if (!out.alive || !out.moving || use.size() < 60) return out;
    out.scored = true;
    for (int unit = 0; unit < 3; ++unit) for (int flip = 0; flip < 4; ++flip) {
        const float ux = (unit == 0 ? 1.f : unit == 1 ? .5f : 1.f / float(cw)) * (flip & 1 ? -1.f : 1.f), uy = (unit == 0 ? 1.f : unit == 1 ? .5f : 1.f / float(ch)) * (flip & 2 ? -1.f : 1.f); size_t ok = 0;
        for (const size_t i : use) { const float mx = c[i].mx * net_w, my = c[i].my * net_h; ok += std::hypot((c[i].vx - zero) * ux * net_w - mx, (c[i].vy - zero) * uy * net_h - my) < 0.8f + 0.25f * std::hypot(mx, my); }
        if (const float q = float(ok) / float(use.size()); q > out.score) { out.score = q; out.unit = unit; out.flip = flip; }
    }
    return out;
}

// Does it explain the picture? The last picture moved by the candidate's vectors against this one, beside our own estimate's try at the same (docs/GATES.md, step 1.2)
constexpr float kExplainLine = 0.60f, kExplainWrong = 0.30f, kParallaxLine = 0.35f;
struct Explained {
    bool scored = false, broken = false; int unit = 0, flip = 0; size_t cells = 0;
    float score = 0;     // the share of the places that can be explained where the candidate does, and as well as we do
    float ours = 0;      // the share of them our own estimate explains
    Verdict verdict() const { return broken ? Verdict::kWrong : !scored ? Verdict::kUnsure : score >= kExplainLine ? Verdict::kPass : score < kExplainWrong ? Verdict::kWrong : Verdict::kMarginal; }
};
inline Explained score_explained(const std::vector<Cell>& c, int w, int h) {
    Explained out; const size_t n = size_t(w) * h; if (c.size() < n) return out;
    const auto good = [](float e, float still) { return e < 0.6f * still; };
    size_t all[12] = {}, ok[12] = {}, us[12] = {};
    for (int y = 1; y < h - 1; ++y) for (int x = 1; x < w - 1; ++x) {
        const Cell& a = c[size_t(y) * w + x];
        if (!std::isfinite(a.vx) || !std::isfinite(a.vy)) { out.broken = true; return out; }
        if (a.still > 8 || a.still < 0.012f) continue;   // nothing moved here that could be seen
        const bool we = good(a.ours, a.still);
        for (int k = 0; k < 12; ++k) { const bool it = good(a.by[k], a.still); if (!it && !we) continue;   // just uncovered, or changed by itself: nobody can explain it
            ++all[k]; us[k] += we; ok[k] += it && a.by[k] <= 1.25f * a.ours + 0.004f; }
    }
    for (int k = 0; k < 12; ++k) if (all[k] >= std::max<size_t>(n / 100, 60)) if (const float q = float(ok[k]) / float(all[k]); !out.scored || q > out.score) { out.scored = true; out.score = q; out.ours = float(us[k]) / float(all[k]); out.unit = k / 4; out.flip = k % 4; out.cells = all[k]; }
    return out;
}

// Of motion and depth together: what turning the camera leaves of the motion goes with 1 / distance, by one shift of the camera for the whole picture, against the same
// with the depth put elsewhere: 0 as chance has it, 1 always. A picture's brightness comes near it, so the planes test stays beside it
struct DepthMotion { bool moved = false; float parallax = 0; float t[3] = {}; bool distance = false; };
struct Way { float x, y; bool sure; };   // last less now, parts of the screen
inline float parallax_fit(const std::vector<Way>& m, const std::vector<float>& z, int w, int h, float aspect, float* t, double* turned) {
    // u = a0 + a1 x + a2 y + x (a6 x + a7 y) + z (t0 - x t2), v = a3 + a4 x + a5 y + y (a6 x + a7 y) + z (t1 - y t2); z: 1 / distance to a scale, the turning takes its zero
    struct Row { double a[11], b; }; std::vector<Row> r; std::vector<double> weight;
    double mean = 0, dev = 0; size_t k = 0; for (size_t i = 0; i < z.size(); ++i) if (m[i].sure) { mean += z[i]; ++k; } if (k < 200) return -1; mean /= double(k); for (size_t i = 0; i < z.size(); ++i) if (m[i].sure) dev += (z[i] - mean) * (z[i] - mean); dev = std::sqrt(dev / double(k)); if (dev < 1e-9) return -1;
    for (int y = 1; y < h - 1; y += 3) for (int x = 1 + y / 3 % 2 * 2; x < w - 1; x += 4) { const size_t i = size_t(y) * w + x; if (!m[i].sure) continue;
        const double X = 2.0 * x / w - 1, Y = (2.0 * y / h - 1) / aspect, Z = (z[i] - mean) / dev, u = m[i].x, v = m[i].y / aspect;
        r.push_back({{1, X, Y, 0, 0, 0, X * X, X * Y, Z, 0, -X * Z}, u}); r.push_back({{0, 0, 0, 1, X, Y, X * Y, Y * Y, 0, Z, -Y * Z}, v}); }
    if (r.size() < 400) return -1;
    weight.assign(r.size() / 2, 1.0);
    const auto solve = [&](int n, double* s) {
        double A[11][12] = {}; for (size_t i = 0; i < r.size(); ++i) { const double q = weight[i / 2]; if (q > 0) for (int a = 0; a < n; ++a) { for (int b = a; b < n; ++b) A[a][b] += q * r[i].a[a] * r[i].a[b]; A[a][11] += q * r[i].a[a] * r[i].b; } }
        for (int a = 0; a < n; ++a) { A[a][a] *= 1 + 1e-7; A[a][a] += 1e-12; for (int b = 0; b < a; ++b) A[a][b] = A[b][a]; }
        for (int a = 0; a < n; ++a) { int p = a; for (int b = a + 1; b < n; ++b) if (std::fabs(A[b][a]) > std::fabs(A[p][a])) p = b; std::swap(A[a], A[p]); if (std::fabs(A[a][a]) < 1e-14) return false;
            for (int b = 0; b < n; ++b) if (b != a) { const double f = A[b][a] / A[a][a]; for (int q = a; q < n; ++q) A[b][q] -= f * A[a][q]; A[b][11] -= f * A[a][11]; } }
        for (int a = 0; a < 11; ++a) s[a] = a < n ? A[a][11] / A[a][a] : 0; return true; };
    std::vector<double> e(weight.size()), o; double s[11];
    const auto left = [&](const double* q) { for (size_t i = 0; i < e.size(); ++i) { e[i] = 0; for (int j = 0; j < 2; ++j) { double d = r[2 * i + j].b; for (int a = 0; a < 11; ++a) d -= q[a] * r[2 * i + j].a[a]; e[i] += d * d; } } };
    for (int round = 0; round < 3; ++round) {   // what moves by itself, and vectors that are wrong here and there, are left out
        if (!solve(11, s)) return -1;
        left(s); o = e; const size_t at = o.size() * 8 / 10; std::nth_element(o.begin(), o.begin() + long(at), o.end()); for (size_t i = 0; i < e.size(); ++i) weight[i] = e[i] <= o[at] ? 1 : 0;
    }
    if (!solve(11, s)) return -1;
    left(s); double full = 0, turn = 0; for (size_t i = 0; i < e.size(); ++i) full += weight[i] * e[i];
    for (int i = 0; i < 3; ++i) t[i] = float(s[8 + i] / dev);
    if (!solve(8, s)) return -1;
    left(s); double n = 0; for (size_t i = 0; i < e.size(); ++i) { turn += weight[i] * e[i]; n += weight[i]; }
    *turned = std::sqrt(turn / n) / 2;   // what turning alone leaves, parts of the screen's width
    return float(1 - full / std::max(turn, 1e-18));
}
inline DepthMotion score_depth_motion(const std::vector<Cell>& c, const std::vector<Way>& m, int w, int h, float aspect, bool typed) {
    DepthMotion out; const size_t n = size_t(w) * h; std::vector<float> z(n), y(n);
    for (int form = 0; form < (typed ? 1 : 2); ++form) {
        for (size_t i = 0; i < n; ++i) z[i] = form ? 1 / std::max(std::fabs(c[i].depth), 1e-6f) : c[i].depth;
        float t[3], u[3]; double turned = 0, q; const float fit = parallax_fit(m, z, w, h, aspect, t, &turned); if (fit < 0 || turned < 0.00025) continue;   // under two thirds of a pixel at 2560: a turn, or no motion
        float chance = 0; int k = 0; for (const auto& [dx, dy] : {std::pair{w / 3, 0}, {w / 2, h / 3}, {0, h / 2}}) {   // the same depth, mirrored and moved
            for (int Y = 0; Y < h; ++Y) for (int X = 0; X < w; ++X) y[size_t(Y) * w + X] = z[size_t((h - 1 - Y + dy) % h) * w + size_t((w - 1 - X + dx) % w)];
            if (const float g = parallax_fit(m, y, w, h, aspect, u, &q); g >= 0) { chance += g; ++k; } }
        if (!k) continue; chance /= float(k); out.moved = true;
        if (const float s = std::max(0.f, (fit - chance) / std::max(1 - chance, 0.05f)); s >= out.parallax) { out.parallax = s; out.distance = form; std::copy(t, t + 3, out.t); }
    }
    return out;
}

// Learning (docs/GATES.md, step 1.3): every image like it is one signature, whatever becomes of the image itself, and what its checks said is kept with it
struct Need { uint32_t checks = 1500; double seconds = 180; uint32_t cuts = 3; double every = 0.045; };   // every: seconds between two readings while learning   // of play that could tell, before anything is decided
struct Tally {
    uint32_t told = 0, passed = 0, votes[12] = {}; float mean = 0, mid = 0, distance = 0, plane = 0, parallax = 0;
    void add(Verdict v, float score) { if (v == Verdict::kUnsure) return; ++told; passed += v == Verdict::kPass; mean += (score - mean) / float(std::min(told, 2000u)); }
    float share() const { return told ? float(passed) / float(told) : 0; }
    int way() const { return int(std::max_element(votes, votes + 12) - votes); }   // unit * 4 + flip
    int near_end() const { return distance > 0.5f ? 2 : mid < 0.5f ? 0 : 1; }     // 0 the high end, 1 the low end, 2 it is the distance itself
};
inline std::string size_of(const std::string& s) { const size_t a = s.find(' '); return a == std::string::npos ? "" : s.substr(a + 1, s.find(' ', a + 1) - a - 1); }   // of a signature: "D32FS8 0.667 u27 n1"
struct Learner {   // of one kind
    std::map<std::string, Tally> all; uint32_t told = 0; double seconds = 0, last = -1; bool favours = false;   // favours: some were read more often than others
    void add(const std::string& signature, Verdict v, float score, double now) {
        if (v == Verdict::kUnsure) return;
        ++told; if (last >= 0 && now > last && now - last < 1) seconds += now - last;   // menus and loading screens tell nothing and do not count
        last = std::max(last, now); all[signature].add(v, score);
    }
    bool enough(const Need& n, uint32_t cuts) const { return told >= n.checks && seconds >= n.seconds && cuts >= n.cuts; }
    uint32_t seen(const Need& n) const {   // often enough to go by: a twentieth of all checks, or, where many images share them (Gears has 31), half of what each gets on average
        return std::max(10u, std::max(std::min(20u, n.checks / 6), std::min(n.checks / 20, told / uint32_t((favours ? 8 : 2) * std::max<size_t>(all.size(), 1))))); }
    bool open(const Need& n) const {   // one that was right each time or nearly, and was asked too seldom to say so: no "none" yet, for up to three times the wait
        if (told >= 3 * n.checks) return false;
        for (const auto& x : all) if (x.second.told >= 3 && x.second.told < seen(n) && x.second.share() >= 0.5f) return true;
        return false;
    }
    const std::pair<const std::string, Tally>* best(const Need& n) const {   // null: none of them
        const std::pair<const std::string, Tally>* b = nullptr; const auto worth = [](const Tally& t) { return t.share() * t.mean; };
        for (const auto& x : all) if (x.second.told >= seen(n) && x.second.share() >= 0.5f && (!b || worth(x.second) > worth(b->second))) b = &x;
        return b;
    }
    // One plainly it, after a third of the wait: right nearly always, and no other so much as now and then. Depth only once the motion is known, and of its size: the game makes the two together
    // (RDR, Gears). The same kind of image again (n1, n2) is no other. As many cuts as ever: a film at the start is not the game. null: wait for enough()
    const std::pair<const std::string, Tally>* early(const Need& n, uint32_t cuts, bool depth, const std::string& motion) const {
        const std::string size = size_of(motion); if (cuts < n.cuts || seconds < n.seconds / 3 || (depth && size.empty())) return nullptr;
        const auto* b = best(n); if (!b || b->second.told < std::max(30u, n.checks / (depth ? 25 : 15)) || b->second.share() < (depth ? 0.7f : 0.9f) || (depth && size_of(b->first) != size)) return nullptr;
        const auto kind = [](const std::string& s) { return s.substr(0, s.rfind(' ')); };
        for (const auto& x : all) if (kind(x.first) != kind(b->first) && (!depth || size_of(x.first) == size) && (x.second.told < 10 ? x.second.passed > 0 : x.second.share() > 0.35f)) return nullptr;
        return b;
    }
};
}  // namespace amdnr
