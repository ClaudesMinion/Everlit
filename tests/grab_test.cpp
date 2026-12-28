// grab_test <layer_test> <picture> <config folder>: what is typed, moved and pressed while the menu is open does not reach the game, and nothing stays taken or
// down afterwards. Run by grab.sh in an X server of its own: it types with XTEST and presses a pad made with uinput, which is also read here as a game would.
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <linux/uinput.h>
#include <poll.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
static Display* x; static Window mine; static int bad = 0, pad = -1, pad2 = -1; static std::string out; static size_t seen = 0; static pid_t game = 0;
static void ms(int n) { usleep(useconds_t(n) * 1000); }
static void key(KeySym k, bool on) { XTestFakeKeyEvent(x, XKeysymToKeycode(x, k), on, 0); XSync(x, False); ms(40); }
static void tap(KeySym k) { key(k, true); key(k, false); }
static void press(int code, int v, int type = EV_KEY) { input_event e[2]{}; e[0].type = uint16_t(type); e[0].code = uint16_t(code); e[0].value = v; e[1].type = EV_SYN; if (pad >= 0 && write(pad, e, sizeof e) < 0) ++bad; ms(30); }
static void all_of_it() { for (int i = 0; i < 3; ++i) { tap(XK_s); XTestFakeRelativeMotionEvent(x, i & 1 ? -9 : 9, 4, 0); XTestFakeButtonEvent(x, 1, True, 0); XTestFakeButtonEvent(x, 1, False, 0); XSync(x, False); press(BTN_WEST, 1); press(BTN_WEST, 0); press(ABS_X, i & 1 ? 9000 : -9000, EV_ABS); } ms(150); }
static std::string lines() { std::ifstream f(out); std::string t((std::istreambuf_iterator<char>(f)), {}); std::string r = t.substr(std::min(seen, t.size())); seen = t.size(); return r; }   // since the last call
static int count(const std::string& t, const char* w) { int n = 0; for (size_t a = 0; (a = t.find(w, a)) != std::string::npos; ++a) ++n; return n; }
struct Got { int keys, moves, clicks, menu, pad; std::string text, buttons; };
static Got got() { Got g{}; g.text = lines(); g.keys = count(g.text, " down\ngame: key") + 0; g.keys = count(g.text, "game: key"); g.moves = count(g.text, "game: moved"); g.clicks = count(g.text, "game: button"); g.menu = count(g.text, "pad: page");
    input_event e; while (pad2 >= 0 && read(pad2, &e, sizeof e) == ssize_t(sizeof e)) if (e.type != EV_SYN) { ++g.pad; g.buttons += std::to_string(e.code) + "=" + std::to_string(e.value) + " "; } return g; }
static void is(const char* what, bool ok, const Got& g) { std::printf("%-62s %s   (keys %d, moves %d, clicks %d, pad %d%s)\n", what, ok ? "ok" : "WRONG", g.keys, g.moves, g.clicks, g.pad, ok ? "" : (", pad " + g.buttons + "\n" + g.text.substr(0, 600)).c_str()); std::fflush(stdout); if (!ok) ++bad; }
static bool shared(const Got& g) { return g.keys >= 6 && g.moves >= 2 && g.clicks == 6 && (pad2 < 0 || g.pad >= 8); }
static bool nothing(const Got& g) { return !g.keys && !g.moves && !g.clicks && !g.pad; }
static bool none_down() { char k[32]; XQueryKeymap(x, k); for (char c : k) if (c) return false; return true; }
static void start(char** v, std::vector<const char*> more) {
    std::vector<const char*> a = {v[1], v[2], "1280", "800", "--look", "--frames", "100000"}; a.insert(a.end(), more.begin(), more.end()); a.push_back(nullptr); seen = 0;
    if (!(game = fork())) { const int f = open(out.c_str(), O_CREAT | O_TRUNC | O_WRONLY | O_APPEND, 0600); dup2(f, 1); dup2(f, 2); execv(a[0], const_cast<char**>(a.data())); _exit(1); } ms(1800); got();
}
static void stop() { if (game) { kill(game, SIGKILL); waitpid(game, nullptr, 0); game = 0; ms(200); } }
static int own() { int n = 0; while (XPending(x)) { XEvent e; XNextEvent(x, &e); if (e.type == GenericEvent && XGetEventData(x, &e.xcookie)) { ++n; XFreeEventData(x, &e.xcookie); } } return n; }   // raw events of the pointer and keyboard, as another program sees them
int main(int argc, char** argv) {
    if (argc < 4 || !(x = XOpenDisplay(nullptr))) return 77;
    out = std::string(argv[3]) + "/out"; int op, a, b, M = 2, m = 2; if (!XQueryExtension(x, "XInputExtension", &op, &a, &b)) return 77; XIQueryVersion(x, &M, &m);
    unsigned char mk[4]{}; XIEventMask em{XIAllMasterDevices, 4, mk}; XISetMask(mk, XI_RawMotion); XISetMask(mk, XI_RawKeyPress); XISelectEvents(x, DefaultRootWindow(x), &em, 1);
    if ((pad = open("/dev/uinput", O_WRONLY | O_NONBLOCK)) >= 0) {
        ioctl(pad, UI_SET_EVBIT, EV_KEY); ioctl(pad, UI_SET_EVBIT, EV_ABS); for (int c : {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_SELECT, BTN_START}) ioctl(pad, UI_SET_KEYBIT, c);
        for (int c : {ABS_X, ABS_Y}) { uinput_abs_setup s{}; s.code = uint16_t(c); s.absinfo.minimum = -32768; s.absinfo.maximum = 32767; ioctl(pad, UI_ABS_SETUP, &s); }
        uinput_setup u{}; u.id = {BUS_VIRTUAL, 0x1209, 0xE7E8, 1}; std::strcpy(u.name, "Everlit grab test"); ioctl(pad, UI_DEV_SETUP, &u); ioctl(pad, UI_DEV_CREATE); ms(500);
        char n[64]{}; ioctl(pad, UI_GET_SYSNAME(sizeof n), n); const std::string dir = std::string("/sys/devices/virtual/input/") + n;
        if (DIR* d = opendir(dir.c_str())) { while (const dirent* e = readdir(d)) if (!std::strncmp(e->d_name, "event", 5)) pad2 = open((std::string("/dev/input/") + e->d_name).c_str(), O_RDONLY | O_NONBLOCK); closedir(d); }
    } else std::puts("no right to make a pad: keyboard and mouse only");
    start(argv, {});
    all_of_it(); Got g = got(); is("menu closed: the game gets it", shared(g), g);
    // W is held, as when walking, and the stick's button on the pad; the menu opens
    key(XK_w, true); press(BTN_SOUTH, 1); got(); tap(XK_Insert); ms(150); g = got(); is("opened with W and A held: A is let go for the game", g.menu > 0 && (pad2 < 0 || g.buttons.find("304=0") != std::string::npos), g);
    press(BTN_SOUTH, 0); key(XK_w, false); ms(100); g = got(); is("W let go: the game hears of it", g.text.find("game: key 17 up") != std::string::npos, g);
    all_of_it(); g = got(); is("menu open: nothing", nothing(g) && g.menu > 0, g);
    tap(XK_bracketright); tap(XK_bracketright); tap(XK_Down); ms(100); g = got(); is("the menu is worked with it", nothing(g) && g.text.find("pad: page 2") != std::string::npos, g);
    press(BTN_TR, 1); press(BTN_TR, 0); ms(100); g = got(); is("and with the pad", nothing(g) && (pad2 < 0 || g.text.find("pad: page 3") != std::string::npos), g);
    tap(XK_Insert); ms(200); g = got(); all_of_it(); g = got(); is("closed: the game gets it again", shared(g) && !g.menu && none_down(), g);
    // another window takes the keyboard
    tap(XK_Insert); ms(200); got(); all_of_it(); g = got(); is("open once more: nothing", nothing(g) && g.menu > 0, g);
    mine = XCreateSimpleWindow(x, DefaultRootWindow(x), 0, 0, 1280, 800, 0, 0, 0); XMapRaised(x, mine); XSync(x, False); ms(100); XSetInputFocus(x, mine, RevertToParent, CurrentTime); XSync(x, False); ms(400); { Window w; int how; XGetInputFocus(x, &w, &how); std::printf("  the keyboard is with %s\n", w == mine ? "it" : "someone else"); } own(); got();
    all_of_it(); g = got(); const int heard = own(); std::printf("  others hear %d\n", heard); is("another window has the keyboard: given back", heard >= 6 && (pad2 < 0 || g.pad >= 8), g); XDestroyWindow(x, mine); XSync(x, False);
    stop();
    // killed with the menu open, another program's window behind it; first with it closed, to compare
    const auto behind = [] { mine = XCreateSimpleWindow(x, DefaultRootWindow(x), 0, 0, 1280, 800, 0, 0, 0); XSelectInput(x, mine, KeyPressMask); XMapWindow(x, mine); XSync(x, False); ms(300); };
    const auto typed = [] { int n = 0, raw = 0; while (XPending(x)) { XEvent e; XNextEvent(x, &e); if (e.type == KeyPress) ++n; else if (e.type == GenericEvent && XGetEventData(x, &e.xcookie)) { ++raw; XFreeEventData(x, &e.xcookie); } } std::printf("  the window behind gets %d keys, %d raw events\n", n, raw); return n == 3 ? raw : 0; };
    behind(); start(argv, {}); stop(); ms(300); typed(); all_of_it(); const int plain = typed(); is("killed with the menu closed", plain > 0, got());
    start(argv, {}); tap(XK_Insert); ms(200); own(); got(); all_of_it(); g = got(); int h = own(); is("a new game, menu open: nothing, for others neither", nothing(g) && g.menu > 0 && h == 0, g);
    stop(); ms(300); typed(); all_of_it(); g = got(); h = typed(); is("killed with it open: everything is back, as with it closed", h == plain && (pad2 < 0 || g.pad >= 8) && none_down(), g); XDestroyWindow(x, mine); XSync(x, False);
    // no frame for a while with the menu open
    start(argv, {"--stall", "900", "4"}); tap(XK_Insert); ms(200); got(); while (lines().find("stands still") == std::string::npos) ms(20);
    ms(1500); own(); got(); all_of_it(); g = got(); h = own(); is("it stands still for 1.5 s: everything is back", h >= 6 && (pad2 < 0 || g.pad >= 8), g);
    ms(2500); own(); got(); all_of_it(); g = got(); h = own(); is("it goes on: taken again", nothing(g) && h == 0 && g.menu > 0, g); stop();
    // turned off
    setenv("EVERLIT_INPUT_GRAB", "0", 1); start(argv, {}); tap(XK_Insert); ms(200); got(); all_of_it(); g = got(); is("EVERLIT_INPUT_GRAB=0: shared, as before", shared(g) && g.menu > 0, g); stop();
    if (pad >= 0) ioctl(pad, UI_DEV_DESTROY);
    return bad != 0;
}
