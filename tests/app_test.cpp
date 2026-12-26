// app_test [picture folder]: the desktop app's window without a screen: clicks its controls and reads what they wrote.
#define EVERLIT_APP_TEST
#include "../src/app/main.cpp"
#include <cstdio>
#include <sstream>

static int bad = 0;
#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); ++bad; } } while (0)
static std::string text(const fs::path& p) { std::ifstream f(p); std::stringstream s; s << f.rdbuf(); return s.str(); }
static void settle() { for (int i = 0; i < 6; ++i) { QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); QCoreApplication::processEvents(); } }

int main(int argc, char** argv) {
    char dir[] = "/tmp/everlit-app-XXXXXX"; if (!mkdtemp(dir)) return 1;
    setenv("XDG_CONFIG_HOME", dir, 1);
    const fs::path games = fs::path(dir) / "everlit/games"; fs::create_directories(games);
    const auto file = [&](const char* g, const char* t, int age) { const fs::path p = games / (std::string(g) + ".toml"); std::ofstream(p) << t; fs::last_write_time(p, fs::file_time_type::clock::now() - std::chrono::hours(age)); };
    file("Old Game.exe", "enabled = true\nnr = false\n", 50);
    file("RDR.exe", "# mine\nenabled = true\nquality = \"faster\"\nfuture = 7\n", 1);
    file("a-game-with-a-very-long-name-that-never-ends-win64-shipping-final-build.exe", "enabled = false\n", 9);
    QApplication app(argc, argv); dress(app);
    Desk d; d.refresh = 165; d.w = 2560; d.h = 1600; d.light = {1000, 200};
    Window w(d); w.show(); settle();
    const std::string to = argc > 1 ? argv[1] : ""; const auto shot = [&](const char* n) { settle(); if (!to.empty()) w.grab().save(QString::fromStdString(to + "/" + n + ".png")); };
    const auto row = [&](const char* name, int nth = 0) -> QWidget* { for (QWidget* x : w.findChildren<QWidget*>()) if (x->property("row") == name && nth-- == 0) return x; std::printf("no row %s\n", name); ++bad; return nullptr; };
    const auto pill = [&](const char* r, const char* name) { for (auto* b : row(r)->findChildren<QPushButton*>()) if (b->text() == name) return b; std::printf("no pill %s\n", name); ++bad; return row(r)->findChild<QPushButton*>(); };
    const auto flip = [&](const char* r, int nth = 0) { row(r, nth)->findChild<QAbstractButton*>()->click(); };
    const auto read = [&](const char* g) { w.flush(); return amdnr::read_toml(Settings::game_file(g)); };
    const auto open = [&](const char* g) { for (auto* b : w.findChildren<QPushButton*>("game")) if (b->property("game") == g) { b->click(); settle(); return; } std::printf("no game %s\n", g); ++bad; };
    const auto back = [&] { w.findChild<QPushButton*>("back")->click(); settle(); };

    shot("list");
    auto list = w.findChildren<QPushButton*>("game"); CHECK(list.size() == 3 && list[0]->text() == "RDR" && list[2]->text() == "Old Game");
    CHECK(!amdnr::everywhere()); w.findChild<QAbstractButton*>("everywhere")->click(); CHECK(amdnr::everywhere());

    open("RDR.exe"); shot("game");
    CHECK(row("Custom")->isHidden() && row("Target")->isHidden() && row("Automatic")->isHidden());
    CHECK(pill("Per frame", "All")->isEnabled() && pill("Per frame", "1/2")->isEnabled() && !pill("Per frame", "1/3")->isEnabled() && !pill("Per frame", "1/4")->isEnabled());   // no motion data found in it
    CHECK(pill("Quality", "Performance")->isChecked()); CHECK(pill("Quality", "Performance")->toolTip() == "896×560"); CHECK(!row("Foveated")->isEnabled());
    const auto when = fs::last_write_time(Settings::game_file("RDR.exe"));
    pill("Quality", "Native")->click(); CHECK(row("Foveated")->isEnabled());
    CHECK(read("RDR.exe")["quality"] == "native"); CHECK(text(Settings::game_file("RDR.exe")) == "# mine\nenabled = true\nquality = \"native\"\nfuture = 7\n");   // that and nothing else
    CHECK(fs::last_write_time(Settings::game_file("RDR.exe")) == when);
    // written by the game in the meantime: kept
    amdnr::edit_toml(Settings::game_file("RDR.exe"), "", {{"light", "1.50"}}); flip("Neural rendering"); { auto t = read("RDR.exe"); CHECK(t["light"] == "1.50" && t["nr"] == "true" && t["future"] == "7"); }
    pill("Style", "Natural")->click(); { auto t = read("RDR.exe"); CHECK(t["style"] == "natural" && t["detail"] == "0.60" && t["skin_detail"] == "0.60"); }
    CHECK(!row("Keep colours")->isEnabled()); pill("Passes", "2")->click(); CHECK(row("Keep colours")->isEnabled());
    pill("Frame limit", "Custom")->click(); CHECK(!row("Custom")->isHidden()); CHECK(read("RDR.exe")["limit"] == "60");
    row("Custom")->findChild<QSlider*>()->setValue(75); CHECK(read("RDR.exe")["limit"] == "75");
    flip("Framerate smoothing"); CHECK(!row("Frame limit")->isEnabled() && row("Custom")->isHidden()); { auto t = read("RDR.exe"); CHECK(t["limit"] == "0" && t["smoothing"] == "true"); } flip("Framerate smoothing");
    { auto* s = row("Light")->findChild<QSlider*>(); s->setValue(123); CHECK(s->value() == 125); CHECK(read("RDR.exe")["light"] == "1.25"); }
    amdnr::Lsfg f; f.look("RDR.exe");
    if (f.look_problem().empty()) {
        CHECK(!read("RDR.exe").count("frame_generation"));
        pill("Multiplier", "3x")->click(); flip("Frame generation"); { auto t = read("RDR.exe"); CHECK(t["frame_generation"] == "true" && t["fg_multiplier"] == "3" && t["fg_auto"] == "false" && t.count("fg_flow_scale") && t.count("fg_performance") && !t.count("fg_target")); }
        const auto rows = [&](const char* name) { int n = 0; for (QWidget* x : w.findChildren<QWidget*>()) n += x->property("row") == name; return n; };
        CHECK(rows("Model") == (f.models() ? 1 : 0));   // only lsfg-vk 2.1.0 has two models
        if (f.models() && f.v4_files()) {
            auto* fast = row("Performance", 1)->findChild<QAbstractButton*>();   // the first is Multi-Pass's
            CHECK(pill("Model", "4.0")->isChecked() && !fast->isEnabled() && !fast->isChecked() && read("RDR.exe")["fg_performance"] == "true");
            pill("Model", "3.1")->click(); CHECK(fast->isEnabled() && fast->isChecked() && read("RDR.exe")["fg_model"] == "3.1");   // as it was
            pill("Model", "4.0")->click(); CHECK(!fast->isEnabled() && read("RDR.exe")["fg_model"] == "4.0" && read("RDR.exe")["fg_performance"] == "true");
        }
        if (!amdnr::kAutoFg) CHECK(row("Multiplier")->findChildren<QPushButton*>().size() == 3 && row("Target")->isHidden()); else {
        pill("Multiplier", "Auto")->click(); { auto t = read("RDR.exe"); CHECK(t["fg_auto"] == "true" && t["fg_target"] == "160"); } CHECK(!row("Target")->isHidden() && row("Target")->findChild<QSlider*>()->maximum() == 165 && !row("Frame limit")->isEnabled()); }
    } else { std::printf("frame generation not tested: %s\n", f.look_problem().c_str()); CHECK(row("Frame generation")->toolTip().contains(QString::fromStdString(f.look_problem()).left(12))); CHECK(!row("Flow scale")->findChild<QSlider*>()->isEnabled()); }
    flip("Auto HDR"); CHECK(!row("Automatic")->isHidden() && !row("Peak")->isEnabled() && !row("Paper white")->isEnabled()); CHECK(row("Peak")->findChild<QSlider*>()->value() == 1015);
    flip("Automatic"); CHECK(row("Peak")->isEnabled()); shot("game_on");
    if (auto* v = w.findChild<QScrollArea*>()) { v->verticalScrollBar()->setValue(v->verticalScrollBar()->maximum()); shot("game_foot"); }
    back(); CHECK(w.findChildren<QPushButton*>("game")[0]->text() == "RDR");

    // a game switched off in the list; another added by name; one removed
    for (auto* b : w.findChildren<QAbstractButton*>()) if (b->property("game") == "RDR.exe" && b->isCheckable()) b->click(); CHECK(read("RDR.exe")["enabled"] == "false");
    { auto* e = w.findChild<QLineEdit*>(); e->setText("../evil"); QMetaObject::invokeMethod(e, "returnPressed"); settle(); CHECK(w.findChildren<QPushButton*>("game").size() == 3); w.findChild<QLineEdit*>()->setText("vkcube"); QMetaObject::invokeMethod(w.findChild<QLineEdit*>(), "returnPressed"); settle(); }
    CHECK(w.findChildren<QPushButton*>("game").size() == 4); { auto t = read("vkcube"); CHECK(t["enabled"] == "true" && t["nr"] == "false"); }
    open("Old Game.exe"); CHECK(pill("Quality", "Performance")->isChecked() && pill("Style", "Standard")->isChecked() && pill("Passes", "1")->isChecked());   // nothing of the game before
    for (auto* b : w.findChildren<QPushButton*>("pill")) if (b->fontMetrics().horizontalAdvance(b->text()) > b->width() - 4) { std::printf("clipped: %s\n", b->text().toUtf8().constData()); ++bad; }
    for (auto* b : w.findChildren<QPushButton*>()) if (b->text() == "Remove" && b->objectName() == "muted") b->click(); CHECK(fs::exists(Settings::game_file("Old Game.exe"))); shot("remove");
    for (auto* b : w.findChildren<QPushButton*>()) if (b->property("sure").toBool()) { b->click(); break; } settle(); CHECK(!fs::exists(Settings::game_file("Old Game.exe"))); CHECK(w.findChildren<QPushButton*>("game").size() == 3);
    // a hotkey: F10 is 76 in X11's codes; taking the other's key swaps the two
    const auto press = [&](int code) { QKeyEvent e(QEvent::KeyPress, 0, Qt::NoModifier, quint32(code + 8), 0, 0); QCoreApplication::sendEvent(&w, &e); };
    flip("Open menu"); press(KEY_F10); Settings s; s.load("none"); CHECK(s.key_menu == KEY_F10 && s.key_toggle == KEY_DELETE);
    flip("On or off"); press(KEY_F10); s.load("none"); CHECK(s.key_menu == KEY_DELETE && s.key_toggle == KEY_F10);
    flip("On or off"); press(KEY_ESC); s.load("none"); CHECK(s.key_toggle == KEY_F10); CHECK(amdnr::everywhere());
    w.close(); fs::remove_all(dir);
    std::printf(bad ? "%d wrong\n" : "ok\n", bad); return bad != 0;
}
