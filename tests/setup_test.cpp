// setup_test <payload> <nvngx_dlssnr.dll> <empty folder> <case> [picture folder]: the AppImage's first start, its window driven without a screen in a home folder of its own.
// payload: usr/lib/everlit of the unpacked AppImage. Cases: fresh (to the end, then updates, report and remove), nocard, faults (each one said in a sentence, and it can go on), full (a folder on a small disk), stopped
#define EVERLIT_APP_TEST
#include "../src/app/main.cpp"
#include <chrono>
#include <csignal>
#include <cstdio>
#include <sys/wait.h>

static int bad = 0;
#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); ++bad; } } while (0)
using Clock = std::chrono::steady_clock;
static std::string to; static fs::path home_dir, payload, dll;
struct Drive {
    SetupPage page{2560, 1600, false}; bool opened = false; Drive() { page.done = [this] { opened = true; }; page.show(); }
    int state(int i) { for (auto* r : page.findChildren<QWidget*>()) if (r->property("step").isValid() && r->property("step").toInt() == i) for (auto* l : r->findChildren<QLabel*>()) if (l->property("state").isValid()) return l->property("state").toInt(); return -1; }
    QString says(int i) { for (auto* r : page.findChildren<QWidget*>()) if (r->property("step").isValid() && r->property("step").toInt() == i) for (auto* l : r->findChildren<QLabel*>()) if (l->objectName() == "detail") return l->text(); return {}; }
    QPushButton* button(int i) { for (auto* r : page.findChildren<QWidget*>()) if (r->property("step").isValid() && r->property("step").toInt() == i) return r->findChild<QPushButton*>(); return nullptr; }
    bool until(std::function<bool()> f, double seconds) { const auto t = Clock::now(); while (!f()) { if (std::chrono::duration<double>(Clock::now() - t).count() > seconds) return false; QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 50); } return true; }
    bool rests(double s) { return until([&] { if (page.finished()) return true; for (int i = 0; i < 4; ++i) if (state(i) == 3) return true; return false; }, s); }
    void shot(const char* n) { QCoreApplication::processEvents(); if (!to.empty()) page.grab().save(QString::fromStdString(to + "/" + n + ".png")); }
    void line(const char* n) { std::printf("%-24s", n); for (int i = 0; i < 4; ++i) std::printf(" | %d %s", state(i), says(i).toUtf8().constData()); std::printf("\n"); std::fflush(stdout); }
};
static fs::path game(bool right) {
    const fs::path d = home_dir / ".local/share/Steam/steamapps/common/Some Game/bin"; fs::create_directories(d); const fs::path f = d / "nvngx_dlssnr.dll"; fs::remove(f);
    if (right) fs::create_symlink(dll, f); else std::ofstream(f) << "another version"; return f;
}
static fs::path fake(const char* name, const char* says, int code) {   // a payload whose graphics check says something else
    const fs::path p = home_dir / name; fs::create_directories(p); for (const auto& e : fs::directory_iterator(payload)) if (e.path().filename() != "everlit-gpu") fs::create_symlink(e.path(), p / e.path().filename());
    std::ofstream(p / "everlit-gpu") << "#!/bin/sh\n[ \"$1\" = check ] || exit 2\nprintf '" << says << "'\nexit " << code << "\n"; fs::permissions(p / "everlit-gpu", fs::perms::owner_all); return p;
}
int main(int argc, char** argv) {
    if (argc < 5) return 1;
    payload = fs::canonical(argv[1]); dll = fs::canonical(argv[2]); home_dir = fs::canonical(argv[3]); const std::string what = argv[4]; if (argc > 5) to = argv[5];
    setenv("HOME", home_dir.c_str(), 1); setenv("EVERLIT_PAYLOAD", payload.c_str(), 1); setenv("QT_QPA_PLATFORM", "offscreen", 1); for (const char* v : {"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "EVERLIT_DATA", "AMDNR_DATA", "APPIMAGE"}) unsetenv(v);
    setenv("APPIMAGE", (home_dir / "Downloads/Everlit.AppImage").c_str(), 1); fs::create_directories(home_dir / "Downloads"); std::ofstream(home_dir / "Downloads/Everlit.AppImage") << "the file itself";
    QApplication app(argc, argv); dress(app); std::error_code ec; const fs::path data = home_dir / ".local/share/everlit";
    if (what == "fresh") {
        const fs::path had = game(true); std::ofstream(home_dir / ".local/share/other") << "not ours"; CHECK(!setup::current());
        { const auto t = Clock::now(); Drive d; d.shot("setup-start"); d.page.start(); CHECK(d.until([&] { return d.state(2) == 1; }, 60)); d.shot("setup-busy"); CHECK(d.rests(170)); d.line("fresh"); d.shot("setup-done"); CHECK(d.page.finished() && d.state(3) == 2 && d.says(3) == "Done."); std::printf("%.0f s from opening it to ready\n", std::chrono::duration<double>(Clock::now() - t).count());
          for (auto* b : d.page.findChildren<QPushButton*>()) if (b->property("open").toBool()) b->click(); CHECK(d.opened); }
        CHECK(setup::current() && setup::weights_right() && amdnr::full_here() && fs::exists(setup::own_app()) && fs::is_symlink(home_dir / ".local/bin/everlit") && !fs::exists(setup::weights() / ".making", ec)); CHECK(fs::is_symlink(had) && !amdnr::everywhere());
        for (const auto& f : fs::directory_iterator(setup::weights())) CHECK(f.path().extension() == ".bin");
        // an update: another version stands there. Settings, weights and caches stay
        amdnr::Settings s; s.light = 1.3f; CHECK(s.save_game("Mine.exe")); amdnr::write_file(data / "version", "0.9\n"); const auto when = fs::last_write_time(setup::weights() / "CC_SMALL_FP8.bin"); std::ofstream(data / "root/dlssnr-amd/kernels.id") << "older\n"; const bool cached = fs::exists(data / "root/dlssnr-amd/CC_SMALL_FP8_OPTIMIZED-ultra/pipeline.cache");
        fs::remove(had); { Drive d; d.page.start(); CHECK(d.rests(120)); d.line("update"); CHECK(d.page.finished()); } CHECK(setup::current() && fs::last_write_time(setup::weights() / "CC_SMALL_FP8.bin") == when && cached == fs::exists(data / "root/dlssnr-amd/CC_SMALL_FP8_OPTIMIZED-ultra/pipeline.cache")); { amdnr::Settings r; r.load("Mine.exe"); CHECK(r.light == 1.3f); }
        // over an install from source: no version file, a layer of its own
        fs::remove(data / "version"); fs::remove(setup::layer()); std::ofstream(setup::layer()) << "built here"; CHECK(!setup::current()); { Drive d; d.page.start(); CHECK(d.rests(120)); d.line("over a source install"); CHECK(d.page.finished()); } CHECK(setup::current() && fs::file_size(setup::layer()) > 100000 && fs::last_write_time(setup::weights() / "CC_SMALL_FP8.bin") == when); { amdnr::Settings r; r.load("Mine.exe"); CHECK(r.light == 1.3f); }
        // a game is running: nothing is touched
        { const pid_t p = fork(); if (!p) { execl("/usr/bin/env", "env", ("LD_PRELOAD=" + setup::layer().string()).c_str(), "sleep", "60", nullptr); _exit(1); } usleep(300000); CHECK(setup::in_use()); const std::string said = setup::place(); CHECK(said.find("Close it") != std::string::npos); CHECK(!setup::remove(false).empty() && fs::exists(setup::layer())); kill(p, SIGKILL); waitpid(p, nullptr, 0); CHECK(!setup::in_use()); }
        // the report
        std::ofstream(data / "last-game.log") << "on in Mine.exe\nread " << home_dir.string() << "/secret\n";
        { Desk k; k.refresh = 165; k.w = 2560; k.h = 1600; Window w(k); w.open_folder = nullptr; w.show(); if (!to.empty()) { QCoreApplication::processEvents(); for (auto* a : w.findChildren<QScrollArea*>()) a->verticalScrollBar()->setValue(a->verticalScrollBar()->maximum()); w.grab().save(QString::fromStdString(to + "/general.png")); }
          w.show_report(); const std::string t = w.findChild<QPlainTextEdit*>()->toPlainText().toStdString(); CHECK(t.find("card=") != std::string::npos && t.find("light = 1.30") != std::string::npos && t.find("~/secret") != std::string::npos && t.find(home_dir.string()) == std::string::npos); if (!to.empty()) { QCoreApplication::processEvents(); w.grab().save(QString::fromStdString(to + "/report.png")); }
          for (auto* b : w.findChildren<QPushButton*>()) if (b->text() == "Save") b->click(); CHECK(fs::exists(data / "report.txt")); fs::remove(data / "report.txt");
          // removed by its button, settings and weights kept; then all
          bool gone = false; w.gone = [&] { gone = true; }; w.show_list(); QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); for (auto* b : w.findChildren<QPushButton*>()) if (b->text() == "Keep them") { b->click(); break; } CHECK(gone); }
        CHECK(!fs::exists(setup::layer()) && !fs::exists(setup::manifest()) && !fs::exists(data / "root") && !fs::exists(setup::own_app()) && setup::weights_there() && fs::exists(amdnr::Settings::game_file("Mine.exe")));
        CHECK(setup::remove(true).empty()); CHECK(!fs::exists(data) && !fs::exists(home_dir / ".config/everlit") && fs::exists(home_dir / ".local/share/other"));
        std::string left; for (const auto& f : fs::recursive_directory_iterator(home_dir, fs::directory_options::skip_permission_denied)) if (!f.is_directory() && f.path().string().find("/.cache/") == std::string::npos) left += f.path().lexically_relative(home_dir).string() + "\n"; std::printf("left behind:\n%s", left.c_str()); CHECK(left.find("verlit/") == std::string::npos);
    } else if (what == "faults") {
        { Drive d; d.page.start(); CHECK(d.rests(60)); d.line("no file"); d.shot("setup-nofile"); CHECK(d.state(1) == 3 && d.says(1) == "Not found in your games." && d.button(1)->text() == "Choose file");
          const fs::path wrong = game(false); d.page.choose = [&] { return QStringList(QString::fromStdString(wrong.string())); }; d.button(1)->click(); CHECK(d.until([&] { return d.state(1) == 3 && d.says(1).startsWith("That is"); }, 20)); d.line("wrong file chosen");
          d.page.choose = [] { return QStringList(QString::fromStdString(dll.string())); }; d.button(1)->click(); CHECK(d.until([&] { return d.state(1) == 2; }, 30)); d.line("right file chosen"); }   // the window closes while it works: nothing half made stays
        CHECK(!setup::weights_there()); fs::remove_all(data, ec);
        { Drive d; d.page.start(); CHECK(d.rests(60)); d.line("only another version"); CHECK(d.says(1).startsWith("Only another version")); }
        const struct { const char *name, *says; int code; const char* want; } gpu[] = {{"old", "card=AMD Radeon 780M Graphics (RADV PHOENIX)\\ndriver=Mesa 24.0.5\\nproblem=feature cooperativeMatrix\\n", 2, "Needs Mesa 26.3 or newer. You have 24.0."}, {"other", "card=NVIDIA GeForce RTX 5090\\ndriver=610\\nproblem=not-radv\\n", 2, "This graphics card can't run Everlit."}, {"rdna2", "card=AMD Radeon RX 6800 (RADV NAVI21)\\ndriver=Mesa 26.3.2\\nproblem=feature cooperativeMatrix\\n", 2, "This graphics card can't run Everlit."}, {"none", "problem=no-vulkan\\n", 2, "Vulkan doesn't work on this computer."}};
        for (const auto& g : gpu) { setenv("EVERLIT_PAYLOAD", fake(g.name, g.says, g.code).c_str(), 1); Drive d; d.page.start(); CHECK(d.rests(20)); d.line(g.name); CHECK(d.says(0) == g.want && d.state(1) == 0); }
        setenv("EVERLIT_PAYLOAD", payload.c_str(), 1); game(true); fs::create_directories(home_dir / ".local"); fs::create_directories(data); fs::permissions(data, fs::perms::owner_read | fs::perms::owner_exec); { Drive d; d.page.start(); CHECK(d.rests(60)); d.line("not writable"); CHECK(d.state(2) == 3 && d.says(2).startsWith("Couldn't write to ~")); } fs::permissions(data, fs::perms::owner_all);
        std::ofstream(data / "bad"); setenv("EVERLIT_PAYLOAD", payload.c_str(), 1);
    } else if (what == "nocard") {   // another system, in a container: everything but the card
        game(true); setenv("EVERLIT_PAYLOAD", fake("card", "card=AMD Radeon 780M Graphics (RADV PHOENIX)\\ndriver=Mesa 26.3.2\\n", 0).c_str(), 1); { Drive d; d.page.start(); CHECK(d.rests(170)); d.line("no card here"); CHECK(d.page.finished() && d.state(2) == 2); }
        CHECK(setup::weights_right() && amdnr::full_here() && fs::exists(setup::layer()) && fs::exists(setup::manifest()) && setup::kernels_right());
    } else if (what == "full") {
        game(true); Drive d; d.page.start(); CHECK(d.rests(60)); d.line("full disk"); CHECK(d.state(2) == 3 && d.says(2).startsWith("Needs 3.0 GB free"));
    } else if (what == "stopped") {
        game(true); { const pid_t p = fork(); if (!p) { execl(argv[0], argv[0], argv[1], argv[2], argv[3], "run", nullptr); _exit(1); }
          for (int i = 0; i < 600; ++i) { usleep(100000); if (fs::exists(setup::weights(), ec)) break; } usleep(8000000); kill(p, SIGKILL); waitpid(p, nullptr, 0); }
        CHECK(!setup::weights_there() && !setup::current()); { Drive d; d.page.start(); CHECK(d.rests(170)); d.line("after being killed"); CHECK(d.page.finished() && setup::current()); }
        for (const auto& f : fs::directory_iterator(setup::weights())) { if (f.path().extension() != ".bin") std::printf("left: %s\n", f.path().filename().c_str()); CHECK(f.path().extension() == ".bin"); }
    } else if (what == "run") { Drive d; d.page.start(); d.rests(300); }
    std::printf(bad ? "%s: %d wrong\n" : "%s: ok\n", what.c_str(), bad); return bad != 0;
}
