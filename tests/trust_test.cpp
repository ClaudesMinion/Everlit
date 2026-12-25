// trust_test: when the image in use is let go (src/layer/probe_score.hpp), without a GPU
#include "../src/layer/probe_score.hpp"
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
    return bad != 0;
}
