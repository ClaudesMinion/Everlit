#include "pads.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/input.h>
#include <map>
#include <mutex>
#include <poll.h>
#include <pthread.h>
#include <string>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <thread>
#include <unistd.h>
#include <dirent.h>

namespace amdnr {
namespace {
using Clock = std::chrono::steady_clock;
constexpr float kPush = 0.6f, kBack = 0.4f;   // the stick is a direction from here on, and until it is back there
constexpr int kDirs[4] = {BTN_DPAD_LEFT, BTN_DPAD_RIGHT, BTN_DPAD_UP, BTN_DPAD_DOWN};

struct Pad {
    int fd = -1; float lo[2] = {}, hi[2] = {}, at[2] = {};
    std::map<int, bool> down;   // its buttons
    bool hat[4] = {}, stick[4] = {}, moved = false;
};
struct State {
    std::mutex lock;
    std::vector<std::pair<int, bool>> events; std::map<int, int> held;   // on how many pads (and for a direction in how many ways)
    void set(int code, bool on) {   // under the lock
        int& n = held[code]; const bool was = n > 0; n = std::max(0, n + (on ? 1 : -1));
        if (was != (n > 0)) { if (events.size() > 512) events.clear(); events.push_back({code, n > 0}); }   // nobody takes them: the game shows nothing
    }
};
State& state() { static State* s = new State; return *s; }   // never freed: the thread outlives main()

bool bit(const unsigned long* b, int n) { return b[n / (8 * sizeof(long))] >> (n % (8 * sizeof(long))) & 1; }
class Reader {
    std::map<std::string, Pad> pads_; std::map<std::string, bool> not_pads_;
    void add(const std::string& name) {
        if (name.rfind("event", 0) || pads_.count(name) || not_pads_.count(name)) return;
        const int fd = open(("/dev/input/" + name).c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) return;   // not ours to read, or not yet: its rights are set a moment after it appears, which is told too (IN_ATTRIB)
        unsigned long keys[KEY_MAX / (8 * sizeof(long)) + 1] = {}, axes[ABS_MAX / (8 * sizeof(long)) + 1] = {};
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys); ioctl(fd, EVIOCGBIT(EV_ABS, sizeof axes), axes);
        if (!bit(keys, BTN_SOUTH) || !(bit(axes, ABS_X) || bit(axes, ABS_HAT0X) || bit(keys, BTN_DPAD_UP))) { close(fd); not_pads_[name] = true; return; }
        Pad p; p.fd = fd;
        for (int a = 0; a < 2; ++a) { input_absinfo i{}; if (bit(axes, ABS_X + a) && ioctl(fd, EVIOCGABS(ABS_X + a), &i) == 0) { p.lo[a] = float(i.minimum); p.hi[a] = float(i.maximum); } }
        Pad& mine = pads_[name] = p; catch_up(mine);
    }
    // What is held as the pad is first seen, or after events were lost
    void catch_up(Pad& p) {
        unsigned long keys[KEY_MAX / (8 * sizeof(long)) + 1] = {}; ioctl(p.fd, EVIOCGKEY(sizeof keys), keys);
        std::lock_guard g(state().lock);
        for (int c = BTN_JOYSTICK; c < KEY_MAX; ++c) if (bit(keys, c) != (p.down.count(c) && p.down[c])) button(p, c, bit(keys, c));
        for (const int a : {ABS_X, ABS_Y, ABS_HAT0X, ABS_HAT0Y}) { input_absinfo i{}; if (ioctl(p.fd, EVIOCGABS(a), &i) == 0 && i.maximum > i.minimum) axis(p, a, i.value); }
        lean(p);
    }
    static void button(Pad& p, int code, bool on) { if (p.down[code] != on) { p.down[code] = on; state().set(code, on); } }
    static void way(bool& was, int dir, bool on) { if (was != on) { was = on; state().set(kDirs[dir], on); } }
    static void axis(Pad& p, int code, int v) {
        if (code == ABS_HAT0X || code == ABS_HAT0Y) { const int d = code == ABS_HAT0X ? 0 : 2; way(p.hat[d], d, v < 0); way(p.hat[d + 1], d + 1, v > 0); return; }
        const int a = code - ABS_X; if (a < 0 || a > 1 || p.hi[a] <= p.lo[a]) return;
        p.at[a] = 2 * (float(v) - p.lo[a]) / (p.hi[a] - p.lo[a]) - 1; p.moved = true;
    }
    static void lean(Pad& p) {   // once a report is whole: both axes come in one
        p.moved = false;
        const float x = std::abs(p.at[0]), y = std::abs(p.at[1]);
        // One direction at a time, the one it is pushed furthest in; leant over it stays with the first until that is let go
        const auto to = [&](int d) { return (d & 1 ? 1.0f : -1.0f) * p.at[d / 2]; };
        for (int d = 0; d < 4; ++d) if (p.stick[d] && to(d) <= kBack) way(p.stick[d], d, false);
        for (int d = 0; d < 4; ++d) if (!p.stick[0] && !p.stick[1] && !p.stick[2] && !p.stick[3] && to(d) > kPush && to(d) >= (d / 2 ? x : y)) way(p.stick[d], d, true);
    }
    void drop(const std::string& name) {
        const auto i = pads_.find(name); if (i == pads_.end()) return;
        { std::lock_guard g(state().lock); for (auto& [c, on] : i->second.down) if (on) state().set(c, false); for (int d = 0; d < 4; ++d) { if (i->second.hat[d]) state().set(kDirs[d], false); if (i->second.stick[d]) state().set(kDirs[d], false); } }
        close(i->second.fd); pads_.erase(i);
    }
    bool read(Pad& p) {   // false: it is gone
        input_event e[64];
        for (;;) {
            const ssize_t n = ::read(p.fd, e, sizeof e);
            if (n < 0) return errno == EAGAIN || errno == EINTR;
            if (n == 0) return false;
            for (size_t i = 0; i < size_t(n) / sizeof *e; ++i) {
                if (e[i].type == EV_SYN && e[i].code == SYN_DROPPED) { catch_up(p); continue; }
                std::lock_guard g(state().lock);
                if (e[i].type == EV_KEY && e[i].code >= BTN_JOYSTICK && e[i].value < 2) button(p, e[i].code, e[i].value == 1);
                else if (e[i].type == EV_ABS) axis(p, e[i].code, e[i].value);
                else if (e[i].type == EV_SYN && p.moved) lean(p);
            }
        }
    }
public:
    void run() {
        const int watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (watch >= 0) inotify_add_watch(watch, "/dev/input", IN_CREATE | IN_ATTRIB | IN_DELETE);
        if (DIR* d = opendir("/dev/input")) { while (const dirent* e = readdir(d)) add(e->d_name); closedir(d); }
        for (;;) {
            std::vector<pollfd> f; std::vector<std::string> names; f.push_back({watch, POLLIN, 0});
            for (auto& [n, p] : pads_) { f.push_back({p.fd, POLLIN, 0}); names.push_back(n); }
            if (::poll(f.data(), f.size(), -1) < 0 && errno != EINTR) return;
            for (size_t i = 0; i < names.size(); ++i) if (f[i + 1].revents && !read(pads_[names[i]])) drop(names[i]);
            if (f[0].revents & POLLIN) {
                alignas(inotify_event) char b[4096];
                for (ssize_t n; (n = ::read(watch, b, sizeof b)) > 0;) for (char* at = b; at < b + n;) {
                    const auto* e = reinterpret_cast<const inotify_event*>(at); at += sizeof *e + e->len; if (!e->len) continue;
                    if (e->mask & IN_DELETE) { drop(e->name); not_pads_.erase(e->name); } else add(e->name);
                }
            } else if (f[0].revents) return;
        }
    }
};
}  // namespace

Pads& pads() { static Pads p; return p; }
void Pads::take(std::vector<std::pair<int, bool>>& out, bool select_alone) {
    static const bool started = [] {   // with the first frame that asks; signals stay the game's
        sigset_t all, was; sigfillset(&all); pthread_sigmask(SIG_SETMASK, &all, &was);
        std::thread([] { pthread_setname_np(pthread_self(), "everlit-pads"); Reader().run(); }).detach();
        pthread_sigmask(SIG_SETMASK, &was, nullptr); return true;
    }();
    (void)started;
    static Clock::time_point since{}; static bool fired = false;
    State& s = state(); std::lock_guard g(s.lock);
    out.insert(out.end(), s.events.begin(), s.events.end()); s.events.clear();
    const auto on = [&](int c) { const auto i = s.held.find(c); return i != s.held.end() && i->second > 0; };
    bool held = on(BTN_SELECT) && (select_alone || on(BTN_START));
    if (select_alone) for (const auto& [c, n] : s.held) held &= c == BTN_SELECT || n == 0;
    if (!held) { since = {}; if (!on(BTN_SELECT) && !on(BTN_START)) fired = false; return; }
    const auto now = Clock::now(); if (since == Clock::time_point{}) since = now;
    if (!fired && now - since >= std::chrono::milliseconds(500)) { fired = true; out.push_back({kPadOpen, true}); }
}
}  // namespace amdnr
