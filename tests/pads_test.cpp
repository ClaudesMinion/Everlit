// pads_test: the pad reader (src/layer/pads.cpp) against pads made for it with uinput. Exit 77 (skipped): no right to make them.
#include "../src/layer/pads.hpp"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/uinput.h>
#include <string>
#include <sys/ioctl.h>
#include <thread>
#include <unistd.h>
using Clock = std::chrono::steady_clock;
static int bad = 0;
static double longest = 0;
static void wait(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
struct Pad {
    int fd = -1;
    explicit Pad(const char* name) {
        fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK); if (fd < 0) return;
        ioctl(fd, UI_SET_EVBIT, EV_KEY); ioctl(fd, UI_SET_EVBIT, EV_ABS);
        for (int c : {BTN_SOUTH, BTN_EAST, BTN_X, BTN_Y, BTN_TL, BTN_TR, BTN_SELECT, BTN_START, BTN_MODE}) ioctl(fd, UI_SET_KEYBIT, c);
        for (int a : {ABS_X, ABS_Y, ABS_HAT0X, ABS_HAT0Y}) { uinput_abs_setup s{}; s.code = uint16_t(a); s.absinfo.minimum = a < ABS_HAT0X ? -32768 : -1; s.absinfo.maximum = a < ABS_HAT0X ? 32767 : 1; ioctl(fd, UI_ABS_SETUP, &s); }
        uinput_setup u{}; u.id = {BUS_VIRTUAL, 0x1209, 0xE7E7, 1}; std::snprintf(u.name, sizeof u.name, "%s", name); ioctl(fd, UI_DEV_SETUP, &u); ioctl(fd, UI_DEV_CREATE); wait(400);   // its rights take a moment
    }
    ~Pad() { if (fd >= 0) { ioctl(fd, UI_DEV_DESTROY); close(fd); } }
    void send(int type, int code, int v) { input_event e[2]{}; e[0].type = uint16_t(type); e[0].code = uint16_t(code); e[0].value = v; e[1].type = EV_SYN; if (write(fd, e, sizeof e) < 0) ++bad; }
    void key(int c, bool on) { send(EV_KEY, c, on); }
    void stick(float x, float y) { input_event e[3]{}; for (int a = 0; a < 2; ++a) { e[a].type = EV_ABS; e[a].code = uint16_t(ABS_X + a); e[a].value = int((a ? y : x) * 32767); } e[2].type = EV_SYN; if (write(fd, e, sizeof e) < 0) ++bad; }
};
static std::string got(int ms = 60, bool alone = false) {   // what comes in that time, frame by frame
    std::string r; for (const auto end = Clock::now() + std::chrono::milliseconds(ms); Clock::now() < end; wait(5)) {
        std::vector<std::pair<int, bool>> e; const auto t = Clock::now(); amdnr::pads().take(e, alone); longest = std::max(longest, std::chrono::duration<double, std::milli>(Clock::now() - t).count());
        for (const auto& [c, on] : e) r += std::string(on ? "+" : "-") + (c == amdnr::kPadOpen ? "OPEN" : c == BTN_SOUTH ? "A" : c == BTN_SELECT ? "sel" : c == BTN_START ? "start" : c == BTN_DPAD_LEFT ? "left" : c == BTN_DPAD_RIGHT ? "right" : c == BTN_DPAD_UP ? "up" : c == BTN_DPAD_DOWN ? "down" : "?") + " ";
    }
    return r;
}
static void is(const char* what, const std::string& a, const std::string& b) { if (a != b) { std::printf("%s: got \"%s\", not \"%s\"\n", what, a.c_str(), b.c_str()); ++bad; } else std::printf("%s: ok\n", what); }
int main() {
    got();   // the reader runs before there is a pad
    Pad one("Everlit test pad 1"); if (one.fd < 0) return 77;
    is("plugged in later", got(), "");
    one.key(BTN_SOUTH, 1); is("A", got(), "+A "); one.key(BTN_SOUTH, 0); is("A let go", got(), "-A ");
    one.send(EV_ABS, ABS_HAT0Y, 1); one.send(EV_ABS, ABS_HAT0Y, 0); is("D-pad", got(), "+down -down ");
    one.stick(0.3f, 0.2f); is("stick at rest, roughly", got(), ""); one.stick(0.7f, 0.1f); is("stick pushed", got(), "+right ");
    for (float x : {0.55f, 0.65f, 0.5f, 0.9f, 0.45f}) one.stick(x, 0.2f); is("one push is one step, however it trembles", got(), "");
    one.stick(0.7f, 0.75f); is("leant over it stays with the first", got(), ""); one.stick(0, 0); is("let go", got(), "-right "); one.stick(-0.1f, -1); one.stick(0, 0); is("up", got(), "+up -up ");
    one.key(BTN_SELECT, 1); is("Select alone", got(800), "+sel "); one.key(BTN_SELECT, 0); got();
    one.key(BTN_START, 1); is("Start alone", got(800), "+start "); one.key(BTN_START, 0); got();
    one.key(BTN_SELECT, 1); one.key(BTN_START, 1); is("both, too short", got(350), "+sel +start "); one.key(BTN_START, 0); is("let go before", got(400), "-start ");
    one.key(BTN_START, 1); is("both for half a second: once", got(1500), "+start +OPEN "); one.key(BTN_START, 0); one.key(BTN_SELECT, 0); is("and let go", got(), "-start -sel ");
    one.key(BTN_SELECT, 1); is("set to Select alone", got(700, true), "+sel +OPEN "); one.key(BTN_SELECT, 0); got(60, true);
    one.key(BTN_SELECT, 1); one.key(BTN_SOUTH, 1); is("not with another button", got(700, true), "+sel +A "); one.key(BTN_SOUTH, 0); one.key(BTN_SELECT, 0); got(60, true);
    {
        Pad two("Everlit test pad 2");
        one.key(BTN_SOUTH, 1); two.key(BTN_SOUTH, 1); is("the same button on two pads: one press", got(), "+A "); one.key(BTN_SOUTH, 0); is("still held on the other", got(), ""); two.key(BTN_SOUTH, 0); is("on neither", got(), "-A ");
        two.key(BTN_SOUTH, 1); two.stick(1, 0); is("second pad", got(), "+A +right ");
    }
    is("pulled out while held", got(300), "-A -right ");
    { Pad again("Everlit test pad 2"); again.key(BTN_SOUTH, 1); again.key(BTN_SOUTH, 0); is("plugged back in", got(), "+A -A "); }
    std::printf("the longest a frame waited: %.3f ms\n", longest); if (longest > 2) ++bad;
    return bad != 0;
}
