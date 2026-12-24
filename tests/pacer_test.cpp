// pacer_test: what Framerate smoothing decides for games made of numbers, and that the pacer keeps time. No GPU.
#include <cstdio>
#include <random>
#include <vector>
#include "../src/layer/pacer.hpp"
using namespace amdnr;
using Clock = Pacer::clock;
static int bad = 0;
static void check(bool ok, const char* what) { std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }

struct Game {   // milliseconds a frame takes on the GPU and on the CPU, and the screen's shortest frame
    float gpu, cpu, screen; bool queues = false;   // queues: frames pile up while the limiter sleeps, so the CPU's time doesn't show
    Pacer::Stats at(float limit) const {
        Pacer::Stats s; const float need = std::max({gpu, cpu, screen}), want = limit > 0 ? 1000 / limit : 0;
        s.period_ms = std::max(need, want); s.busy = gpu / s.period_ms; s.missed = want < need ? 1.0f : 0.0f;
        s.work_ms = want > need ? (queues ? 0.3f : cpu) : need;   // held back enough, a game waits for neither the GPU nor the screen
        s.work_mean = s.work_ms; s.now_ms = s.period_ms; s.now_work = s.work_ms; s.now_late = s.missed;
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
      check(r.fps == 64 && r.changes == 1, "limited by the GPU: 4 % spare, set once");
      const Result h = smooth({20, 5, 6.06f}, s, now, 30); check(h.fps == 48 && h.changes == 1, "a heavier scene: one step down, GPU time spare again");
      const Result l = smooth({12, 5, 6.06f}, s, now, 30); check(l.fps == 80 && l.changes == 1, "a lighter scene: one step up"); }
    { Smoother s; const Result r = smooth({3, 10, 6.06f}, s, now, 120); std::printf("CPU 10 ms: %d fps, %d changes\n", r.fps, r.changes); check(r.fps == 98 && r.changes == 1, "limited by the CPU"); }
    { Smoother s; const Result r = smooth({2, 1, 6.06f}, s, now, 55); std::printf("screen 165 Hz: %d fps, %d changes\n", r.fps, r.changes); check(r.fps >= 160 && r.fps <= 162 && r.changes <= 5, "limited by the screen: stays below it, two tries in a minute"); }
    {   // how fast: seconds until the limit moves
        const auto wait = [&](Game from, Game to) { Smoother s; smooth(from, s, now, 20); const int was = s.fps; double t = 0; while (s.fps == was && t < 20) { now += std::chrono::milliseconds(500); t += 0.5; s.step(to.at(float(s.fps)), now); } return t; };
        const double down = wait({15, 5, 6}, {17, 5, 6}), cpu = wait({3, 10, 6}, {3, 13, 6}), up = wait({15, 5, 6}, {10, 5, 6});
        std::printf("down after %.1f s (GPU), %.1f s (CPU), up after %.1f s\n", down, cpu, up);
        check(down <= 1 && cpu <= 1, "late frames: down after a second"); check(up >= 5, "never up before five seconds");
        Smoother s; smooth({15, 5, 6}, s, now, 20); const int was = s.fps;   // half a second of late frames
        now += std::chrono::milliseconds(500); s.step(Game{25, 5, 6}.at(float(s.fps)), now); smooth({15, 5, 6}, s, now, 10); check(s.fps == was, "a short stutter changes nothing");
    }
    { Smoother s; const Result h = smooth({3, 10, 6}, s, now, 10); const Result b = smooth({3, 14, 6}, s, now, 10), l = smooth({3, 10, 6}, s, now, 10);
      std::printf("CPU 10, 14, 10 ms: %d, %d, %d fps\n", h.fps, b.fps, l.fps); check(b.fps == 70 && l.fps == 98, "limited by the CPU: down and up again with the scene"); }
    { Smoother s; const Result r = smooth({3, 10, 6, true}, s, now, 55); std::printf("CPU 10 ms, hidden by the queue: %d fps, %d changes\n", r.fps, r.changes); check(r.fps == 98 && r.changes <= 5, "limited by the CPU behind a queue: two tries in a minute");
      const Result m = smooth({3, 10, 6, true}, s, now, 240); std::printf("  four minutes more: %d changes\n", m.changes); check(m.changes <= 6, "  tries again, less and less often"); }
    for (const bool queues : {false, true}) {   // a heavy moment of any length, then the old load
        double worst = 0; int least = 999;
        for (int half = 1; half <= 16; ++half) {
            Smoother s; const Game g{3, 10, 6, queues}, heavy{3, 16, 6, queues}; smooth(g, s, now, 40); const int was = s.fps;
            for (int i = 0; i < half; ++i) { now += std::chrono::milliseconds(500); s.step(heavy.at(float(s.fps)), now); }
            least = std::min(least, s.fps); double t = 0;
            while (s.fps < was && t < 100) { now += std::chrono::milliseconds(500); t += 0.5; s.step(g.at(float(s.fps)), now); }
            worst = std::max(worst, t);
        }
        std::printf("heavy moments of 0.5 to 8 s%s: down to %d, back within %.1f s\n", queues ? ", queue" : "", least, worst);
        check(least < 70 && worst <= (queues ? 25 : 5.5), queues ? "behind a queue: back within 25 seconds" : "back up within five seconds, however short the heavy moment");
    }
    {   // a game with its own limit of 30, CPU nearly full: an hour
        for (const bool queues : {false, true}) { Smoother s; int low = 999, n = 0; const Game g{12, 33.33f, 0, queues}; smooth(g, s, now, 10); for (int i = 0; i < 7200; ++i) { now += std::chrono::milliseconds(500); n += s.step(g.at(float(s.fps)), now); low = std::min(low, s.fps); }
          std::printf("own limit of 30%s, an hour: never below %d, now %d, %d changes\n", queues ? ", queue" : "", low, s.fps, n); check(low == 29, "the game's own limit: no creeping down"); }
    }
    { Smoother s; Pacer::Stats load = Game{5, 5, 6.06f}.at(0); load.work_ms = 60; load.period_ms = load.work_mean = 20; load.sustain = Pacer::sustain(load);
      for (int i = 0; i < 6; ++i) { now += std::chrono::milliseconds(500); s.step(load, now); }
      check(s.fps == 0, "loading is not taken for the game's speed");
      s.step({}, now); check(s.fps == 0, "a new swapchain starts over"); }
    {   // GTA 6 as logged on 2026-12-24: 32 fps, the slowest 5 % of its frames at 39 ms, GPU 98 % busy, and 82 % when held to 24 because its clock falls
        for (const float need : {31.2f, 25.0f, 16.0f}) {
            std::mt19937 rnd(7); std::lognormal_distribution<float> uneven(0, 0.14f);
            double free_dev = 0; float free_fps = 0;
            for (const bool on : {false, true}) {
                Smoother s; std::vector<float> work, period; std::vector<bool> missed; double t = 0, told = 0, dev = 0, sum = 0; size_t half = 0; int n = 0, low = 999, changes = 0; float last = 0;
                const auto start = now;
                while (t < 180'000) {
                    const float w = need * uneven(rnd), want = on && s.fps ? 1000.0f / float(s.fps) : 0;
                    const float f = std::max(w, want); work.push_back(w); period.push_back(f); missed.push_back(w > want && want > 0); t += f;
                    if (t > 60'000) { sum += f; dev += std::abs(f - last); ++n; } last = f;
                    if (t - told < 500) continue;
                    told = t; Pacer::Stats st; const size_t from = work.size() > 120 ? work.size() - 120 : 0; std::vector<float> v(work.begin() + long(from), work.end());
                    for (size_t i = from; i < work.size(); ++i) { st.work_mean += work[i]; st.period_ms += period[i]; } st.work_mean /= float(v.size()); st.period_ms /= float(v.size());
                    std::sort(v.begin(), v.end()); st.work_ms = v[v.size() * 95 / 100];
                    for (size_t i = half; i < work.size(); ++i) { st.now_work += work[i]; st.now_ms += period[i]; st.now_late += missed[i]; }
                    const float k = float(work.size() - half); half = work.size(); st.now_work /= k; st.now_ms /= k; st.now_late /= k;
                    st.busy = 0.98f * std::pow(std::min(1.0f, need * 1.01f / st.period_ms), 0.62f);
                    if (t > 2000) st.sustain = Pacer::sustain(st);
                    changes += s.step(st, start + std::chrono::milliseconds(long(t))); if (t > 60'000) low = std::min(low, s.fps);
                }
                now += std::chrono::seconds(200); const float fps = float(1000.0 * n / sum); dev /= n;
                if (!on) { free_dev = dev; free_fps = fps; continue; }
                std::printf("uneven game, %.1f fps: smoothing %.1f fps, limit %d (lowest %d), %d changes; frame to frame %.1f ms, was %.1f\n", free_fps, fps, s.fps, low, changes, dev, free_dev);
                check(fps > 0.90f * free_fps, "an uneven game keeps nine tenths of its frames"); check(dev < 0.8 * free_dev, "  and is steadier for it"); check(changes <= 12, "  without wandering");
            }
        }
    }
    // Auto FG: every generated frame costs 1.5 ms of GPU time here
    const auto ladder = [&](float gpu, int target, int m, int seconds) {
        Ladder l; Result r{m, 0}; auto last = now - std::chrono::seconds(10); double nearest = 1e9; now += std::chrono::seconds(10);
        for (int i = 0; i < 2 * seconds; ++i) {
            now += std::chrono::milliseconds(500);
            const int next = l.step(Game{gpu + 1.5f * float(r.fps - 1), 4, 0}.at(float(target) / float(r.fps)), target, r.fps, now);
            if (next != r.fps) { if (r.changes) nearest = std::min(nearest, std::chrono::duration<double>(now - last).count()); last = now; ++r.changes; r.fps = next; }
        }
        std::printf("GPU %.0f ms for %d: %dx, %d changes\n", gpu, target, r.fps, r.changes);
        check(nearest >= 4, "never two changes within 4 seconds");
        return r;
    };
    { Ladder l; int m = 2, n = 0; now += std::chrono::seconds(10); for (int i = 0; i < 120; ++i) { now += std::chrono::milliseconds(500); const int to = l.step(Game{3, 20, 0, true}.at(120.0f / float(m)), 120, m, now); n += to != m; m = to; }
      std::printf("CPU 20 ms behind a queue, for 120: %dx, %d changes\n", m, n); check(m == 3 && n <= 3, "limited by the CPU: 3x, one try at 2x, then it stays"); }
    check(ladder(8, 120, 2, 60).fps == 2, "60 real frames held: 2x");
    check(ladder(17, 120, 2, 60).fps == 3, "60 not held, 40 held: 3x");
    check(ladder(30, 160, 2, 60).fps == 4, "never enough: 4x and no further");
    check(ladder(8, 120, 4, 60).fps == 2, "time to spare at 4x: back to 2x");
    { int most = 0; for (float g = 4; g < 40; g += 0.25f) for (int t : {90, 120, 144, 160}) { Ladder l; int m = 2, n = 0; for (int i = 0; i < 240; ++i) { now += std::chrono::milliseconds(500); const int to = l.step(Game{g + 1.5f * float(m - 1), 4, 0}.at(float(t) / float(m)), t, m, now); n += to != m; m = to; } most = std::max(most, n); now += std::chrono::seconds(10); }
      std::printf("any steady load, two minutes: at most %d changes\n", most); check(most <= 2, "no steady load makes it go back and forth"); }
    {   // the clock: 150 frames at 100 per second, a late one in the middle
        Pacer p; std::vector<double> ms; auto last = Clock::now();
        for (int i = 0; i < 150; ++i) { if (i == 75) p.pace(0, false), last = Clock::now(); p.pace(100, false); const auto t = Clock::now(); if (i > 1 && i != 75 && i != 76) ms.push_back(std::chrono::duration<double, std::milli>(t - last).count()); last = t; }
        std::sort(ms.begin(), ms.end()); std::printf("100 fps: median %.3f ms\n", ms[ms.size() / 2]);
        check(ms[ms.size() / 2] > 9.95 && ms[ms.size() / 2] < 10.05, "the pacer keeps time");
    }
    return bad != 0;
}
