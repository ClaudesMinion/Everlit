// trust_test: when the image in use is let go (src/layer/probe_score.hpp), without a GPU
#include "../src/layer/probe_score.hpp"
#include <cmath>
#include <cstdio>
#include <functional>
using namespace amdnr;
static int bad = 0;
// one check every `step` seconds for `length`; when it was let go, or -1
static double run(double step, double length, const std::function<Verdict(double)>& f, Verdict* why = nullptr) {
    Trust t; for (double now = 0; now < length; now += step) if (t.lost(f(now), now)) { if (why) *why = t.why; return now; }
    return -1;
}
static void is(const char* what, bool ok, double at) { std::printf("%-58s %s (%.2f s)\n", what, ok ? "ok" : "WRONG", at); bad += !ok; }
int main() {
    const auto P = Verdict::kPass, U = Verdict::kUnsure, M = Verdict::kMarginal, W = Verdict::kWrong; Verdict why{};
    for (const double step : {0.10, 0.133, 0.20}) {   // 100, 75 and about 30 fps
        double t = run(step, 20, [&](double n) { return n < 5 ? P : W; }, &why) - 5; is("plainly wrong: gone within about half a second", t >= 0 && t < 0.62 && why == W, t);
        t = run(step, 20, [&](double n) { return n < 5 ? P : M; }, &why) - 5; is("under the line: gone after two seconds, not before", t > 1.0 && t < 2.4 && why == M, t);
        t = run(step, 60, [&](double n) { return n > 5 && n < 6 ? M : P; }); is("a second under the line: kept", t < 0, t);
        t = run(step, 60, [&](double n) { return n < 5 ? P : U; }); is("nothing to judge by for a minute: kept", t < 0, t);
        t = run(step, 60, [&](double n) { return std::fmod(n, 10) < 0.45 && n > 1 ? M : std::fmod(n, 10) < 5 ? U : P; }); is("misses either side of menus do not add up: kept", t < 0, t);
        int i = 0; t = run(step, 60, [&](double) { return ++i % 2 ? M : P; }); is("every other one under the line: kept", t < 0, t);
        i = 0; t = run(step, 20, [&](double n) { return n < 5 ? P : ++i % 2 ? W : M; }, &why) - 5; is("wrong and nearly wrong in turn: gone within a second or so", t >= 0 && t < 1.3 && why == W, t);
    }
    DepthScore d; is("a flat depth is no failure", d.verdict(true) == U, 0); d.broken = true; is("a depth that is not numbers is", d.verdict(true) == W, 0);
    MotionScore m; is("no vectors, nothing moving: no failure", m.verdict() == U, 0); m.moving = true; is("no vectors while the picture moves is", m.verdict() == W, 0);
    // does it explain the picture (step 1.2)
    const int w = 96, h = 54; const auto grid = [&](float theirs, float ours, float still) { std::vector<Cell> c(size_t(w) * h); for (Cell& x : c) { x = {}; x.vx = 0.01f; x.still = still; x.ours = ours; for (float& b : x.by) b = 9; x.by[6] = theirs; } return c; };
    Explained e = score_explained(grid(.01f, .01f, .1f), w, h); is("explains it as well as we do: right, in its own way", e.verdict() == P && e.unit == 1 && e.flip == 2, e.score);
    e = score_explained(grid(.01f, .2f, .1f), w, h); is("explains it where our own estimate fails: right", e.verdict() == P, e.score);
    e = score_explained(grid(.09f, .01f, .1f), w, h); is("we explain it and it does not: wrong", e.verdict() == W, e.score);
    e = score_explained(grid(.2f, .2f, .1f), w, h); is("nobody can explain it: nothing to tell by", e.verdict() == U, e.score);
    e = score_explained(grid(.0f, .0f, .001f), w, h); is("a still picture: nothing to tell by", e.verdict() == U, e.score);
    auto n = grid(.01f, .01f, .1f); n[size_t(w) * 20 + 20].vx = NAN; is("vectors that are not numbers: wrong", score_explained(n, w, h).verdict() == W, 0);
    // motion that goes with the depth: a camera sliding past planes at several distances
    std::vector<Way> way(size_t(w) * h); auto c = grid(0, 0, 0); std::vector<Cell> o = c;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { const size_t i = size_t(y) * w + x; const float z = .05f + .1f * float((x / 12 * 7 + y / 9 * 3) % 8); c[i].depth = z; way[i] = {.01f * z + .002f, .001f, true}; o[i].depth = .05f + .1f * float((x / 7 * 5 + y / 11 * 3) % 8); }
    const float a_ = float(w) / float(h); DepthMotion q = score_depth_motion(c, way, w, h, a_, true); is("the depth the picture moves by", q.moved && q.parallax > .9f, q.parallax);
    q = score_depth_motion(o, way, w, h, a_, true); is("another depth", q.parallax < kParallaxLine, q.parallax);
    for (Way& x : way) x = {.004f, 0, true};
    is("a turn of the camera says nothing", !score_depth_motion(c, way, w, h, a_, true).moved, 0);
    // learning (step 1.3): thirty checks a second
    const Need need; const auto play = [&](double from, double to, const char* name, const std::function<Verdict(int)>& f, Learner& l) { int i = 0; for (double t_ = from; t_ < to; t_ += 1 / 30.) { const Verdict v = f(i++); l.add(name, v, v == P ? .8f : .1f, t_); } };
    { Learner l; play(0, 170, "real", [&](int) { return P; }, l); is("not enough play yet: no verdict", !l.enough(need, 5), l.seconds); play(170, 185, "real", [&](int) { return P; }, l); is("not enough cuts yet: no verdict", !l.enough(need, 2), l.seconds); is("enough of both", l.enough(need, 3) && l.best(need) && l.best(need)->first == "real", l.seconds); }
    { Learner l; play(0, 100, "real", [&](int) { return P; }, l); play(100, 400, "real", [&](int) { return U; }, l); play(400, 470, "real", [&](int) { return P; }, l); is("menus do not count as play", !l.enough(need, 9), l.seconds); }
    { Learner l; play(0, 200, "real", [&](int i) { return i % 10 < 6 ? P : M; }, l); play(0, 200, "wrong", [&](int i) { return i % 10 < 4 ? P : W; }, l); is("the better one, though it is not always right", l.best(need) && l.best(need)->first == "real", 0); }
    { Learner l; play(0, 200, "wrong", [&](int i) { return i % 10 < 4 ? P : W; }, l); is("none that is right most of the time: none", l.enough(need, 3) && !l.best(need), 0); }
    { Learner l; play(0, 200, "wrong", [&](int) { return W; }, l); play(199, 200, "seen for a second", [&](int) { return P; }, l); is("seen too little to be the one", !l.best(need), 0); }
    return bad != 0;
}
