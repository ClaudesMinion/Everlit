// The frame limiter: holds the game to a frame time, and measures what its frames need.
//   pace()   once per present, on the presenting thread, with no lock of the layer's held: it sleeps
//   the rest any time, from any thread
#pragma once
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <mutex>
#include <string>
#include <time.h>
#include <unistd.h>

namespace amdnr {
// How busy the GPU is, 0..1, a mean over the last second. 1 where the driver doesn't say: the frame time alone decides then.
class GpuBusy {
public:
    ~GpuBusy() { if (fd_ >= 0) close(fd_); }
    float read(std::chrono::steady_clock::time_point now) {
        if (!looked_) { looked_ = true; find(); }
        if (fd_ < 0) return 1.0f;
        if (now - last_ < std::chrono::milliseconds(100)) return mean_;
        last_ = now;
        char t[16] = {};
        if (pread(fd_, t, sizeof t - 1, 0) <= 0) return mean_;
        ring_[n_++ % 10] = float(std::atoi(t)) / 100;
        const int have = std::min(n_, 10); float sum = 0;
        for (int i = 0; i < have; ++i) sum += ring_[i];
        return mean_ = sum / float(have);
    }
    void reset() { n_ = 0; }
private:
    void find() {
        for (int i = 0; i < 10 && fd_ < 0; ++i) {
            const std::string at = "/sys/class/drm/card" + std::to_string(i) + "/device/";
            std::string vendor; std::ifstream(at + "vendor") >> vendor;
            if (vendor == "0x1002") fd_ = open((at + "gpu_busy_percent").c_str(), O_RDONLY | O_CLOEXEC);
        }
    }
    bool looked_ = false; int fd_ = -1, n_ = 0; float ring_[10] = {}, mean_ = 1.0f;
    std::chrono::steady_clock::time_point last_{};
};

class Pacer {
public:
    using clock = std::chrono::steady_clock;
    struct Stats {
        float work_ms = 0;      // what the game, NR and frame generation need for a frame, 95th percentile, without our sleep
        float period_ms = 0;    // the whole frame, mean
        float missed = 0;       // share of frames that came too late for the limit
        float busy = 0;         // GPU, 0..1
        float sustain = 0;      // frames per second it can hold with some GPU time spare; 0 until two seconds are measured
    };
    // fps 0: no limit, only measure. gpu: the GPU's load is wanted too.
    void pace(double fps, bool gpu) {
        std::unique_lock g(lock_, std::try_to_lock);
        if (!g) return;   // a second presenting thread: let it through
        const auto now = clock::now();
        if (reset_.exchange(false) || (begun_ && now - last_ > std::chrono::seconds(1))) forget();
        const bool timed = begun_;
        const float work = timed ? ms(now - last_) : 0;
        const float busy = gpu ? busy_.read(now) : 0;   // before the sleep, which hides the up to 2 ms the driver takes for it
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
        } else { since_ = end; told_ = end; }
        last_ = end; begun_ = true;
        if (end - told_ >= std::chrono::milliseconds(500)) { told_ = end; tell(gpu ? busy : 1.0f, gpu && end - since_ >= std::chrono::seconds(2)); }
    }
    void reset() { reset_ = true; }   // what was measured no longer counts
    // The last half second's numbers; `turn` changes with each new set
    Stats stats(unsigned* turn = nullptr) const { std::lock_guard g(stats_lock_); if (turn) *turn = turn_; return stats_; }
private:
    static constexpr int kRing = 120;
    static float ms(clock::duration d) { return std::chrono::duration<float, std::milli>(d).count(); }
    void forget() { begun_ = false; have_ = head_ = 0; deadline_ = {}; busy_.reset(); std::lock_guard g(stats_lock_); stats_ = {}; ++turn_; }
    void tell(float busy, bool settled) {
        Stats s; s.busy = busy;
        float w[kRing], sum = 0; int late = 0;
        for (int i = 0; i < have_; ++i) { w[i] = work_[i]; sum += period_[i]; late += missed_[i]; }
        if (!have_) return;
        const int at = std::min(have_ - 1, have_ * 95 / 100);
        std::nth_element(w, w + at, w + have_);
        s.work_ms = w[at]; s.period_ms = sum / float(have_); s.missed = float(late) / float(have_);
        if (settled) s.sustain = std::clamp(1000.0f / std::max(s.busy * s.period_ms / (1 - headroom()), s.work_ms * 1.02f), 20.0f, 240.0f);
        std::lock_guard g(stats_lock_); stats_ = s; ++turn_;
    }
    // The GPU time kept spare. AMDNR_HEADROOM: another share, for testing.
    static float headroom() {
        static const float h = [] { const char* e = std::getenv("AMDNR_HEADROOM"); const float v = e ? std::strtof(e, nullptr) : 0.08f; return v >= 0 && v <= 0.3f ? v : 0.08f; }();
        return h;
    }
    static void sleep_until(clock::time_point t) {
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count() - 200'000;   // wake 0.2 ms early
        const timespec ts{time_t(ns / 1'000'000'000), long(ns % 1'000'000'000)};
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr) == EINTR) {}
        while (clock::now() < t) __builtin_ia32_pause();
    }
    std::mutex lock_; clock::time_point last_{}, deadline_{}, since_{}, told_{}; bool begun_ = false;
    float work_[kRing] = {}, period_[kRing] = {}; bool missed_[kRing] = {}; int head_ = 0, have_ = 0;
    GpuBusy busy_; std::atomic<bool> reset_{false};
    mutable std::mutex stats_lock_; Stats stats_; unsigned turn_ = 0;
};
}  // namespace amdnr
