// trust_test: when the image in use is let go (src/layer/probe_score.hpp), without a GPU
#include "../src/layer/probe_score.hpp"
#include <cmath>
#include <cstdio>
#include <functional>
using namespace amdnr;
static int bad = 0;
struct Ran { double failed = -1; float least = 1, end = 0; Health h; };   // when it failed first, the least weight before that, the weight at the end
static Ran run(double step, double length, const std::function<Verdict(double)>& f, const std::function<bool(double)>& cut = {}) {
    Ran r; r.h.begin(true); double next = 0;
    for (double now = 0; now < length; now += 1 / 60.) {
        if (now >= next) { next = now + step; if (r.h.check(f(now), now) && r.failed < 0) r.failed = now; }
        r.h.step(1 / 60.f, cut && cut(now)); if (r.failed < 0) r.least = std::min(r.least, r.h.weight);
    }
    r.end = r.h.weight; return r;
}
static void is(const char* what, bool ok, double at) { std::printf("%-58s %s (%.2f s)\n", what, ok ? "ok" : "WRONG", at); bad += !ok; }
int main() {
    const auto P = Verdict::kPass, U = Verdict::kUnsure, M = Verdict::kMarginal, W = Verdict::kWrong;
    for (const double step : {0.33, 0.5}) {
        Ran t = run(step, 20, [&](double n) { return n < 5 ? P : W; }); is("plainly wrong: stopped after a second, not before", t.failed - 5 > 0.9 && t.failed - 5 < 1.8 && t.end == 0 && t.h.failures == 1, t.failed - 5);
        t = run(step, 60, [&](double n) { return n > 5 && n < 35 ? M : P; }); is("half a minute under the line: lower, no failure", t.failed < 0 && t.least > 0.45f && t.least < 0.55f && t.end == 1, t.least);
        t = run(step, 60, [&](double n) { return n > 5 && n < 5.7 ? W : P; }); is("half a second of wrong: hardly seen", t.failed < 0 && t.least > 0.4f && t.end == 1, t.least);
        t = run(step, 60, [&](double n) { return n < 5 ? P : U; }); is("nothing to judge by for a minute: as it was", t.failed < 0 && t.end == 1, t.least);
        t = run(step, 20, [&](double n) { return n < 5 ? P : n < 5 + step ? W : n < 12 ? U : P; }); is("one wrong at the cut to a loading screen: hardly seen", t.failed < 0 && t.least > 0.7f && t.end == 1, t.least);
        t = run(step, 12, [&](double n) { return n < 5 ? P : n < 5 + step ? M : U; }); is("one under the line, then nothing to judge by: the same", t.failed < 0 && t.least > 0.7f && t.end == 1, t.least);
        int bad_ones = 0; t = run(step, 12, [&](double n) { return n < 5 ? P : bad_ones++ < 2 ? W : U; }); is("two wrong in a row are believed", t.failed < 0 && t.end == 0, t.end);
        t = run(step, 60, [&](double n) { return std::fmod(n, 10) < 0.45 && n > 1 ? W : std::fmod(n, 10) < 5 ? U : P; }); is("misses either side of menus do not add up", t.failed < 0, t.least);
        int i = 0; t = run(step, 60, [&](double) { return ++i % 2 ? W : P; }); is("every other one wrong: no failure", t.failed < 0, t.least);
        t = run(step, 9.4, [&](double n) { return n < 5 || n > 6.6 ? P : W; }); is("not back within three good seconds", t.failed > 0 && t.end == 0, t.end);
        t = run(step, 18, [&](double n) { return n < 5 || n > 6.6 ? P : W; }); is("back slowly after them", t.failed > 0 && t.end == 1, t.end);
        t = run(step, 11, [&](double n) { return n < 5 || n > 6.6 ? P : W; }, [](double n) { return n > 10.8; }); is("or at once at a cut", t.end == 1, t.end);
    }
    { Health h; h.begin(false); for (int i = 0; i < 600; ++i) h.step(1 / 60.f, false); is("just learned: nothing until a cut", h.weight == 0, h.weight); h.step(1 / 60.f, true); is("and all of it at the cut", h.weight == 1, h.weight); }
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
    {   // Gears: 31 images share the checks, and the right one had 70 of 1845
        Learner l; double t_ = 0; for (int i = 0; i < 1845; ++i, t_ += .11) { const int who = i % 26; l.add("image " + std::to_string(who), who ? W : i % 5 ? P : M, who ? .02f : .24f, t_); }
        is("the right one among many, each seen seldom", l.enough(need, 3) && l.best(need) && l.best(need)->first == "image 0", double(l.told));
    }
    {   // Black Flag: hundreds of images, and the right one came last and had 7 checks
        Learner l; double t_ = 0; for (int i = 0; i < 1600; ++i, t_ += .12) l.add("image " + std::to_string(i % 60), W, .01f, t_); for (int i = 0; i < 7; ++i, t_ += .12) l.add("right", i % 4 ? P : M, .24f, t_);
        is("one that may be it, asked too seldom: not none yet", l.enough(need, 3) && !l.best(need) && l.open(need), 0);
        Learner m = l; for (int i = 0; i < 40; ++i, t_ += .12) m.add("right", i % 4 ? P : M, .24f, t_); is("and then it", m.best(need) && m.best(need)->first == "right", 0);
        for (int i = 0; i < 40; ++i, t_ += .12) l.add("right", W, .02f, t_); is("or none after all", !l.best(need) && !l.open(need), 0);
        for (int i = 0; i < 3000; ++i, t_ += .12) l.add("image " + std::to_string(i % 60), W, .01f, t_); l.all["new"].told = 3; l.all["new"].passed = 3; is("but not for ever", !l.open(need), 0);
    }
    {   // sooner, where one is plainly it. mix: how many of ten checks each passes, 20 a second in turn
        struct Im { const char* name; int of_ten; }; const auto mix = [&](double length, const std::vector<Im>& v) { Learner l; int i = 0; for (double t_ = 0; t_ < length; t_ += .05, ++i) { const Im& m = v[size_t(i) % v.size()]; const Verdict q = i / int(v.size()) * 7 % 10 < m.of_ten ? P : W; l.add(m.name, q, q == P ? .5f : .05f, t_); } return l; };
        const std::string m = "RG16F 0.670 u1f n1 way0"; const std::vector<Im> gears = {{"R32F 0.670 u1f n1", 8}, {"R16F 0.670 u1f n1", 0}, {"R16F 0.670 u1f n2", 0}, {"D32FS8 0.672 u27 n1", 7}, {"R16F 0.335 uf n1", 6}, {"R32F 0.336 uf n1", 0}};
        const auto e = [&](const Learner& l, uint32_t cuts, bool depth, const std::string& of) { const auto* b = l.early(need, cuts, depth, of); return b ? b->first : std::string("no"); };
        Learner l = mix(65, gears); is("depth of the motion's size, plainly it: after a minute", e(l, 3, true, m) == "R32F 0.670 u1f n1" && !l.enough(need, 3), l.seconds);
        is("not before three cuts", e(l, 2, true, m) == "no", 0); is("not before the motion is known", e(l, 3, true, "") == "no", 0); is("not of another size than the motion", e(l, 3, true, "RG16F 1.000 u1f n1 way0") == "no", 0);
        is("not before a minute", e(mix(50, gears), 3, true, m) == "no", 0);
        l = mix(65, {{"R32F 0.670 u1f n1", 8}, {"R16F 0.670 u1f n1", 5}}); is("two of that size may be it: the whole wait", e(l, 3, true, m) == "no", 0);
        l = mix(65, {{"D32FS8 0.667 u27 n1", 10}, {"D32FS8 0.667 u27 n2", 10}, {"R32F 1.000 u1f n1", 0}}); is("the same image twice is no rival (RDR)", e(l, 3, true, "RG16F 0.667 u1f n1 way8").rfind("D32FS8 0.667", 0) == 0, 0);
        l = mix(65, {{"RG16F 0.667 u1f n1", 10}, {"RG16F 1.000 u1f n1", 0}, {"RG16F 1.000 u1f n2", 1}}); is("motion plainly it: after a minute", e(l, 3, false, "") == "RG16F 0.667 u1f n1", 0);
        l = mix(65, {{"RG16F 0.670 u1f n1", 10}, {"RG16F 0.672 u1f n1", 10}}); is("two motions as good: the whole wait (Gears)", e(l, 3, false, "") == "no", 0);
        l = mix(65, {{"RG16F 0.667 u1f n1", 8}, {"RG16F 1.000 u1f n1", 0}}); is("motion right only most of the time: the whole wait", e(l, 3, false, "") == "no", 0);
    }
    { Learner l; play(0, 200, "wrong", [&](int) { return W; }, l); play(199, 200, "seen for a second", [&](int) { return P; }, l); is("seen too little to be the one", !l.best(need), 0); }
    return bad != 0;
}
