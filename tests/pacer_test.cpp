// pacer_test: what Framerate smoothing decides for games made of numbers, and that the pacer keeps time. No GPU.
#include <cstdio>
#include <vector>
#include "../src/layer/pacer.hpp"
using namespace amdnr;
using Clock = Pacer::clock;
static int bad = 0;
static void check(bool ok, const char* what) { std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }

struct Game {   // milliseconds a frame takes on the GPU and on the CPU, and the screen's shortest frame
    float gpu, cpu, screen;
    Pacer::Stats at(float limit) const {
        Pacer::Stats s; const float need = std::max({gpu, cpu, screen}), want = limit > 0 ? 1000 / limit : 0;
        s.period_ms = std::max(need, want); s.busy = gpu / s.period_ms; s.missed = want < need ? 1.0f : 0.0f;
        s.work_ms = want > need ? cpu : need;   // held back enough, a game waits for neither the GPU nor the screen
        s.sustain = Pacer::sustain(s);
        return s;
    }
};
struct Result { int fps, changes; };
static Result smooth(const Game& g, Smoother& s, Clock::time_point& now, int seconds) {
    int changes = 0;
    for (int i = 0; i < 2 * seconds; ++i) { now += std::chrono::milliseconds(500); changes += s.step(g.at(float(s.fps)), now); }
    return {s.fps, changes};
}
int main() {
    auto now = Clock::now();
    { Smoother s; const Result r = smooth({15, 5, 6.06f}, s, now, 120); std::printf("GPU 15 ms: %d fps, %d changes, GPU %.0f%%\n", r.fps, r.changes, 1.5f * float(r.fps));
      check(r.fps == 61 && r.changes == 1, "limited by the GPU: 8 % spare, set once");
      const Result h = smooth({20, 5, 6.06f}, s, now, 30); check(h.fps == 46 && h.changes == 1, "a heavier scene: one step down");
      const Result l = smooth({12, 5, 6.06f}, s, now, 30); check(l.fps == 77 && l.changes == 1, "a lighter scene: one step up"); }
    { Smoother s; const Result r = smooth({3, 10, 6.06f}, s, now, 120); std::printf("CPU 10 ms: %d fps, %d changes\n", r.fps, r.changes); check(r.fps == 98 && r.changes == 1, "limited by the CPU"); }
    { Smoother s; const Result r = smooth({2, 1, 6.06f}, s, now, 55); std::printf("screen 165 Hz: %d fps, %d changes\n", r.fps, r.changes); check(r.fps == 162 && r.changes == 1, "limited by the screen: stays below it, no hunting"); }
    { Smoother s; Pacer::Stats load = Game{5, 5, 6.06f}.at(0); load.work_ms = 60; load.period_ms = 20; load.sustain = Pacer::sustain(load);
      for (int i = 0; i < 6; ++i) { now += std::chrono::milliseconds(500); s.step(load, now); }
      check(s.fps == 0, "loading is not taken for the game's speed");
      s.step({}, now); check(s.fps == 0, "a new swapchain starts over"); }
    {   // the clock: 150 frames at 100 per second, a late one in the middle
        Pacer p; std::vector<double> ms; auto last = Clock::now();
        for (int i = 0; i < 150; ++i) { if (i == 75) p.pace(0, false), last = Clock::now(); p.pace(100, false); const auto t = Clock::now(); if (i > 1 && i != 75 && i != 76) ms.push_back(std::chrono::duration<double, std::milli>(t - last).count()); last = t; }
        std::sort(ms.begin(), ms.end()); std::printf("100 fps: median %.3f ms\n", ms[ms.size() / 2]);
        check(ms[ms.size() / 2] > 9.95 && ms[ms.size() / 2] < 10.05, "the pacer keeps time");
    }
    return bad != 0;
}
