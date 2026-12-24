// The frame limiter: holds the game to a frame time, and measures what its frames need.
//   pace()   once per present, on the presenting thread, with no lock of the layer's held: it sleeps
//   the rest any time, from any thread
#pragma once
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <time.h>
#include <unistd.h>
#include <utility>
#include "../env.hpp"

namespace amdnr {
// How busy the GPU is, 0..1, a mean over the last second. 1 where the driver doesn't say: the frame time alone decides then.
// Read on a thread of its own: the driver takes up to 2 ms for it, more than a game the CPU limits has to spare in a frame.
class GpuBusy {
public:
    ~GpuBusy() { stop(); }
    void start() {
        if (thread_.joinable()) return;
        stop_ = false; mean_ = 1.0f;
        sigset_t all, was; sigfillset(&all); pthread_sigmask(SIG_SETMASK, &all, &was);   // the game's signals are not for this thread
        thread_ = std::thread([this] { run(); });
        pthread_sigmask(SIG_SETMASK, &was, nullptr);
    }
    void stop() {
        if (!thread_.joinable()) return;
        { std::lock_guard g(lock_); stop_ = true; }
        wake_.notify_all(); thread_.join();
    }
    float mean() const { return mean_; }
    void reset() { reset_ = true; }
private:
    void run() {
        const int fd = find();
        float ring[10] = {}; int n = 0;
        std::unique_lock g(lock_);
        while (fd >= 0 && !stop_) {
            g.unlock();
            if (reset_.exchange(false)) n = 0;
            char t[16] = {};
            if (pread(fd, t, sizeof t - 1, 0) > 0) {
                ring[n++ % 10] = float(std::atoi(t)) / 100;
                const int have = std::min(n, 10); float sum = 0;
                for (int i = 0; i < have; ++i) sum += ring[i];
                mean_ = sum / float(have);
            }
            g.lock(); wake_.wait_for(g, std::chrono::milliseconds(100), [this] { return stop_; });
        }
        if (fd >= 0) close(fd);
    }
    static int find() {
        for (int i = 0; i < 10; ++i) {
            const std::string at = "/sys/class/drm/card" + std::to_string(i) + "/device/";
            std::string vendor; std::ifstream(at + "vendor") >> vendor;
            if (vendor == "0x1002") if (const int fd = open((at + "gpu_busy_percent").c_str(), O_RDONLY | O_CLOEXEC); fd >= 0) return fd;
        }
        return -1;
    }
    std::thread thread_; std::mutex lock_; std::condition_variable wake_; bool stop_ = false;
    std::atomic<bool> reset_{false}; std::atomic<float> mean_{1.0f};
};

class Pacer {
public:
    using clock = std::chrono::steady_clock;
    struct Stats {
        float work_ms = 0;      // what the game, NR and frame generation need for a frame, 95th percentile, without our sleep
        float work_mean = 0;    // the same, mean: how far the two are apart says how uneven the frames are
        float period_ms = 0;    // the whole frame, mean
        float missed = 0;       // share of frames that came too late for the limit
        float busy = 0;         // GPU, 0..1
        float now_ms = 0, now_work = 0, now_late = 0;   // period, work and late share of the last half second alone, means
        float sustain = 0;      // frames per second it can hold with some GPU time spare; 0 until two seconds are measured
    };
    // fps 0: no limit, only measure. gpu: the GPU's load is wanted too.
    void pace(double fps, bool gpu) {
        std::unique_lock g(lock_, std::try_to_lock);
        if (!g) return;   // a second presenting thread: let it through
        const auto now = clock::now();
        const bool fresh = reset_.exchange(false) || !begun_ || now - last_ > std::chrono::seconds(1) || (gpu && !gpu_);
        if (fresh) forget(now);
        const bool timed = !fresh; gpu_ = gpu;
        const float work = timed ? ms(now - last_) : 0;
        if (gpu) busy_.start(); else busy_.stop();
        bool late = false;
        if (fps > 0) {
            const auto period = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(1.0 / fps));
            if (deadline_ > now + period) deadline_ = now + period;   // the limit was just raised
            if (deadline_ > now) sleep_until(deadline_);
            else late = deadline_ != clock::time_point{};
            deadline_ = std::max(now, deadline_) + period;   // late: start again from here, never run fast to catch up
        } else deadline_ = {};
        const auto end = clock::now();
        if (timed) {
            work_[head_] = work; period_[head_] = ms(end - last_); missed_[head_] = late;
            head_ = (head_ + 1) % kRing; have_ = std::min(have_ + 1, kRing);
            ++now_n_; now_ms_ += ms(end - last_); now_work_ += work; now_late_ += late;
        }
        last_ = end; begun_ = true;
        if (end - told_ >= std::chrono::milliseconds(500)) { told_ = end; tell(gpu ? busy_.mean() : 1.0f, gpu && end - since_ >= std::chrono::seconds(2)); }
    }
    void reset() { reset_ = true; }   // what was measured no longer counts
    // The last half second's numbers; `turn` changes with each new set
    Stats stats(unsigned* turn = nullptr) const { std::lock_guard g(stats_lock_); if (turn) *turn = turn_; return stats_; }
    static float sustain(const Stats& s) { return hold(s.busy * s.period_ms, s.work_ms, margin(s)); }
    // The rate that leaves the GPU its spare time and fits the frame's work, whichever asks for more: a game the CPU limits
    // is held just below what it reaches, however idle the GPU
    static float hold(float gpu_ms, float work_ms, float margin = 0.02f, float spare = headroom()) { return std::clamp(1000.0f / std::max(gpu_ms / (1 - spare), work_ms * (1 + margin)), 20.0f, 240.0f); }
    // For Framerate smoothing: just below the rate the game reaches by itself. From the mean, not the slowest 5 %: in an uneven game
    // those cost a quarter of the frames (docs/GATES.md), and a held GPU lowers its clock, so it never looks idle enough to go back up.
    static float reach(const Stats& s) { return s.sustain > 0 ? hold(s.busy * s.period_ms, s.work_mean, 0.02f, headroom() / 2) : 0; }
    static float reach_now(const Stats& s) { return hold(s.busy * s.now_ms, s.now_work, 0.02f, headroom() / 2); }   // of the last half second alone
    // On top of the slowest 5 %: 2 % for even frames, up to 5 % for uneven ones (docs/GATES.md)
    static float margin(const Stats& s) { return s.work_mean > 0 ? std::clamp(0.02f + 0.5f * (s.work_ms / s.work_mean - 1), 0.02f, 0.05f) : 0.02f; }
private:
    static constexpr int kRing = 120;
    static float ms(clock::duration d) { return std::chrono::duration<float, std::milli>(d).count(); }
    void forget(clock::time_point now) { have_ = head_ = now_n_ = now_late_ = 0; now_ms_ = now_work_ = 0; since_ = told_ = now; busy_.reset(); std::lock_guard g(stats_lock_); stats_ = {}; ++turn_; }
    void tell(float busy, bool settled) {
        Stats s; s.busy = busy;
        float w[kRing], sum = 0, all = 0; int late = 0;
        for (int i = 0; i < have_; ++i) { w[i] = work_[i]; all += w[i]; sum += period_[i]; late += missed_[i]; }
        if (!have_) return;
        const int at = std::min(have_ - 1, have_ * 95 / 100);
        std::nth_element(w, w + at, w + have_);
        s.work_ms = w[at]; s.work_mean = all / float(have_); s.period_ms = sum / float(have_); s.missed = float(late) / float(have_);
        if (now_n_) { const float n = float(now_n_); s.now_ms = now_ms_ / n; s.now_work = now_work_ / n; s.now_late = float(now_late_) / n; }
        now_n_ = now_late_ = 0; now_ms_ = now_work_ = 0;
        if (settled) s.sustain = sustain(s);
        std::lock_guard g(stats_lock_); stats_ = s; ++turn_;
    }
    // The GPU time kept spare. EVERLIT_HEADROOM: another share, for testing.
    static float headroom() {
        static const float h = [] { const char* e = own_env("HEADROOM"); const float v = e ? std::strtof(e, nullptr) : 0.08f; return v >= 0 && v <= 0.3f ? v : 0.08f; }();
        return h;
    }
    static void sleep_until(clock::time_point t) {
        if (t - clock::now() < std::chrono::milliseconds(1)) { while (clock::now() < t) __builtin_ia32_pause(); return; }   // so short a sleep can end late
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count() - 200'000;   // wake 0.2 ms early
        const timespec ts{time_t(ns / 1'000'000'000), long(ns % 1'000'000'000)};
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr) == EINTR) {}
        while (clock::now() < t) __builtin_ia32_pause();
    }
    std::mutex lock_; clock::time_point last_{}, deadline_{}, since_{}, told_{}; bool begun_ = false, gpu_ = false;
    float work_[kRing] = {}, period_[kRing] = {}; bool missed_[kRing] = {}; int head_ = 0, have_ = 0, now_n_ = 0, now_late_ = 0; float now_ms_ = 0, now_work_ = 0;
    GpuBusy busy_; std::atomic<bool> reset_{false};
    mutable std::mutex stats_lock_; Stats stats_; unsigned turn_ = 0;
};

// Framerate smoothing: a limit that follows what the game can hold. step() with every new set of numbers.
// Down after one second of late frames, up only after five seconds of a lighter load.
struct Smoother {
    using clock = Pacer::clock;
    int fps = 0;   // the limit, 0 until measured
    bool step(const Pacer::Stats& s, clock::time_point now) {
        const float can = Pacer::reach(s);
        if (can <= 0) { light_ = heavy_ = late_ = begun_ = {}; return std::exchange(fps, 0) != 0; }
        if (begun_ == clock::time_point{}) begun_ = now;
        if (!fps) {
            if (s.work_ms > 1.5f * s.period_ms && now - begun_ < std::chrono::seconds(10)) return false;   // still loading: not what the game needs
            return set(can);
        }
        // Of the last two half seconds, the better: the older numbers may be another scene's, a single half second is too uneven
        const float half = Pacer::reach_now(s), recent = std::max(half, std::exchange(half_, half));
        if (s.now_late <= 0.3f) late_ = {};
        else if (late_ == clock::time_point{}) late_ = now - std::chrono::milliseconds(500);   // these numbers are half a second's
        if (late_ != clock::time_point{} && now - late_ >= std::chrono::seconds(1)) {
            // Late soon after a rise, though the GPU has time: the CPU, the screen or the game's own limit holds it back, and our
            // sleep had hidden that. Back to what it had, or to what it reaches now if that is more; the next try waits longer.
            const float want = std::min(can, recent);
            if (before_ && late_ - raised_ <= std::chrono::seconds(3) && s.busy < 0.9f) {
                until_ = now + wait_; wait_ = std::min(2 * wait_, std::chrono::seconds(240));
                return set(std::max(float(std::exchange(before_, 0)), want));
            }
            if (recent < 0.9f * float(fps) || can < 0.92f * float(fps)) { until_ = {}; wait_ = std::chrono::seconds(15); return set(want); }   // the game did slow down; less than that is only unevenness
        }
        const auto held = [&](bool so, clock::time_point& since) {
            if (!so) { since = {}; return false; }
            if (since == clock::time_point{}) since = now;
            return now - since >= std::chrono::seconds(5);
        };
        const float up = 1.08f * float(fps), down = 0.92f * float(fps);
        if (held(recent > up && now >= until_, light_) && can > up) { before_ = fps; raised_ = now; return set(can); }
        return held(can < down, heavy_) && set(can);
    }
private:
    bool set(float f) { light_ = heavy_ = late_ = {}; return std::exchange(fps, std::clamp(int(std::lround(f)), 20, 240)) != fps; }
    int before_ = 0; float half_ = 0; std::chrono::seconds wait_{15}; clock::time_point light_{}, heavy_{}, late_{}, begun_{}, raised_{}, until_{};
};

// Auto FG: the multiplier, 2 to 4, that lets real frames times multiplier reach the target. step() with every new set of numbers.
struct Ladder {
    using clock = Pacer::clock;
    int step(const Pacer::Stats& s, int target, int m, clock::time_point now) {   // the multiplier to use from here
        const auto held = [&](bool so, clock::time_point& since, int seconds) {
            if (!so) { since = {}; return false; }
            if (since == clock::time_point{}) since = now;
            return now - since >= std::chrono::seconds(seconds);
        };
        const auto cap = [&](int n) { return float(target) / float(n); };
        const bool known = s.sustain > 0;
        const bool up = held(known && m < 4 && s.sustain < cap(m) * 0.97f, low_, 1);
        const bool down = held(known && m > 2 && now >= stay_ && s.sustain >= cap(m - 1) * 1.05f, high_, 3);
        if (now - changed_ < std::chrono::seconds(4) || !(up || down)) return m;
        low_ = high_ = {}; changed_ = now;
        if (up && now - down_ < std::chrono::seconds(8)) stay_ = now + std::chrono::seconds(60);   // the step down did not hold: a held game can hide what it needs
        if (!up) down_ = now;
        return up ? m + 1 : m - 1;
    }
private:
    clock::time_point low_{}, high_{}, changed_{}, stay_{}, down_{};
};
}  // namespace amdnr
