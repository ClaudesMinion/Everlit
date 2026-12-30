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
    setenv("XDG_CONFIG_HOME", dir, 1); setenv("EVERLIT_DATA", (fs::path(dir) / "none").c_str(), 1);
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
    CHECK(pill("Per frame", "All")->isEnabled() && pill("Per frame", "1/2")->isEnabled() && pill("Per frame", "1/3")->isEnabled() && pill("Per frame", "1/4")->isEnabled());   // no motion data found in it: they can be chosen all the same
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
    {   // the Full network: greyed without its files; then chosen, its own sizes, and back
        CHECK(!pill("Network", "Full")->isEnabled() && pill("Network", "Efficient")->isChecked() && row("Network")->toolTip() == "Run setup again to add the Full network.");
        amdnr::edit_toml(Settings::game_file("RDR.exe"), "", {{"network", "\"full\""}}); open("RDR.exe"); CHECK(pill("Network", "Efficient")->isChecked() && pill("Quality", "Balanced")->toolTip() == "1344×832"); amdnr::edit_toml(Settings::game_file("RDR.exe"), "", {{"network", std::nullopt}});
        const fs::path data = fs::path(dir) / "full", net = data / "root/dlssnr-amd"; for (const char* n : {"CC_SILVER_AARDWOLD_OPTIMIZED", "CC_SILVER_AARDWOLD_OPTIMIZED-ultra"}) fs::create_directories(net / n);
        fs::create_directories(data / "weights/310.9.16"); for (const char* n : {"CC_SILVER_AARDWOLD_OPTIMIZED.bin", "CC_SILVER_AARDWOLD_OPTIMIZED_INT4.bin"}) std::ofstream(data / "weights/310.9.16" / n) << "x";
        setenv("EVERLIT_DATA", data.c_str(), 1); open("RDR.exe"); CHECK(pill("Network", "Full")->isEnabled() && pill("Network", "Efficient")->isChecked() && !read("RDR.exe").count("network"));
        pill("Quality", "Ultra")->click(); CHECK(read("RDR.exe")["quality"] == "ultra_performance");
        pill("Network", "Full")->click(); shot("full"); { auto t = read("RDR.exe"); CHECK(t["network"] == "full" && t["quality"] == "ultra_performance"); }
        CHECK(!pill("Quality", "Ultra")->isEnabled() && pill("Quality", "Ultra")->toolTip() == "Too small for the Full network." && pill("Quality", "Performance")->isChecked());   // what runs
        CHECK(pill("Quality", "Performance")->toolTip() == "992×624" && pill("Quality", "Balanced")->toolTip() == "1344×840" && pill("Quality", "Quality")->toolTip() == "1600×1000");
        open("RDR.exe"); CHECK(pill("Network", "Full")->isChecked()); pill("Network", "Efficient")->click(); CHECK(!read("RDR.exe").count("network"));   // absent again
        CHECK(pill("Quality", "Ultra")->isEnabled() && pill("Quality", "Ultra")->isChecked() && pill("Quality", "Balanced")->toolTip() == "1344×832");
        pill("Quality", "Native")->click(); setenv("EVERLIT_DATA", (fs::path(dir) / "none").c_str(), 1);
    }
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
#ifdef GAMEFILE_DIR
    if (const fs::path built = GAMEFILE_DIR; fs::exists(built / "fsr2.dll")) {   // the game data file: the folder is as before to the byte, whatever happens in between
        setenv("EVERLIT_DATA", (fs::path(dir) / "data").c_str(), 1); fs::create_directories(fs::path(dir) / "data/gamefile"); fs::copy_file(built / "amd_fidelityfx.dll", fs::path(dir) / "data/gamefile/amd_fidelityfx.dll");
        const fs::path root = fs::path(dir) / "steamapps/common/Test Game", folder = root / "Test/Binaries/Win64", dll = root / "Engine/Plugins/FSR/amd_fidelityfx_loader_dx12.dll"; fs::create_directories(folder); fs::create_directories(dll.parent_path());
        std::ofstream(folder / "Test Game.exe") << "x"; fs::copy_file(built / "fsr2.dll", dll); fs::last_write_time(dll, fs::file_time_type::clock::now() - std::chrono::hours(999));
        file("Test Game.exe", ("enabled = true\ngame_folder = \"" + folder.string() + "\"\n").c_str(), 0);
        const auto all = [&] { std::string s; std::vector<fs::path> v; for (const auto& i : fs::recursive_directory_iterator(root)) if (i.is_regular_file()) v.push_back(i.path()); std::sort(v.begin(), v.end()); for (const auto& p : v) s += p.string() + gamefile::sum(p) + std::to_string(fs::last_write_time(p).time_since_epoch().count()) + "\n"; return s; };
        const auto rows = [&](const char* name) { int n = 0; for (QWidget* x : w.findChildren<QWidget*>()) n += x->property("row") == name; return n; };
        const auto button = [&](const char* what) { for (auto* b : w.findChildren<QPushButton*>()) if (b->text() == what && !b->isHidden()) return b; std::printf("no button %s\n", what); ++bad; static QPushButton none; return &none; };
        const auto low = [&](const char* n) { settle(); auto* b = w.findChildren<QScrollArea*>()[0]; for (auto* x : w.findChildren<QScrollArea*>()) if (x->verticalScrollBar()->maximum() > b->verticalScrollBar()->maximum()) b = x; b->verticalScrollBar()->setValue(b->verticalScrollBar()->maximum()); shot(n); };
        const auto notes = [&] { std::string s; for (auto* l : w.findChildren<QLabel*>()) if (l->property("note").toBool()) s += l->text().toStdString(); return s; };
        const std::string before = all(); w.show_list(); settle(); CHECK(rows("In 1 game") == 0); open("RDR.exe"); CHECK(rows("Game data file") == 0);   // it has none
        for (int turn = 0; turn < 2; ++turn) {
            open("Test Game.exe"); CHECK(rows("Game data file") == 1); flip("Game data file"); settle(); CHECK(all() == before);   // asks first
            button("Cancel")->click(); CHECK(all() == before && !gamefile::placed("Test Game.exe")); flip("Game data file"); low("place"); button("Place file")->click(); settle();
            CHECK(gamefile::placed("Test Game.exe") && gamefile::sum(dll) == gamefile::sum(built / "amd_fidelityfx.dll") && gamefile::sum(gamefile::kept_as(dll)) == gamefile::sum(built / "fsr2.dll")); CHECK(read("Test Game.exe")["game_file"] == "true"); CHECK(all() != before);
            amdnr::edit_toml(Settings::game_file("Test Game.exe"), "", {{"game_file_state", "\"silent\""}}); open("Test Game.exe"); CHECK(notes() == "Turn on FSR or XeSS in the game."); low("placed");
            flip("Game data file"); settle(); CHECK(all() == before && !fs::exists(gamefile::record())); CHECK(!read("Test Game.exe").count("game_file") && !read("Test Game.exe").count("game_file_state") && notes().empty());
        }
        const auto on = [&] { open("Test Game.exe"); flip("Game data file"); button("Place file")->click(); settle(); CHECK(gamefile::placed("Test Game.exe")); };
        on(); fs::remove(dll); fs::copy_file(built / "fsr9.dll", dll); const std::string updated = gamefile::sum(dll); open("Test Game.exe"); CHECK(!row("Game data file")->findChild<QAbstractButton*>()->isChecked());   // the game was updated: shown as off, and can go on again
        { const std::string said = gamefile::remove("Test Game.exe"); CHECK(said.find("replaced") != std::string::npos && gamefile::sum(dll) == updated && !fs::exists(gamefile::kept_as(dll)) && gamefile::all().empty()); }
        on(); CHECK(gamefile::sum(gamefile::kept_as(dll)) == updated); w.show_list(); settle(); CHECK(rows("In 1 game") == 1); shot("remove_all"); button("Remove all")->click(); settle(); CHECK(gamefile::sum(dll) == updated && gamefile::all().empty() && rows("In 1 game") == 0);
        on(); fs::remove(gamefile::kept_as(dll)); CHECK(!gamefile::remove("Test Game.exe").empty() && gamefile::all().size() == 1);   // nothing to put back: said, and nothing touched
        fs::remove(dll); fs::copy_file(built / "fsr2.dll", dll); CHECK(gamefile::remove("Test Game.exe") != "?" && gamefile::all().empty());
        fs::permissions(dll.parent_path(), fs::perms::owner_read | fs::perms::owner_exec); { const std::string was = all(); CHECK(!gamefile::place("Test Game.exe", gamefile::look(folder)).empty() && all() == was && gamefile::all().empty()); } fs::permissions(dll.parent_path(), fs::perms::owner_all);
        fs::remove(dll); fs::copy_file(built / "original2.dll", dll);   // it gives more functions than ours stands in for
        { const std::string was = all(); CHECK(gamefile::place("Test Game.exe", gamefile::look(folder)).find("isn't known") != std::string::npos && all() == was); }
        fs::remove(dll); fs::copy_file(built / "libxess.dll", dll.parent_path() / "libxess.dll"); fs::copy_file(built / "libxess.dll", fs::path(dir) / "data/gamefile/libxess.dll");   // a game with XeSS alone
        { const std::string was = all(); const auto s = gamefile::look(folder); CHECK(s.file.filename() == "libxess.dll" && gamefile::place("Test Game.exe", s).empty() && gamefile::placed("Test Game.exe") && gamefile::remove("Test Game.exe").empty() && all() == was); } fs::remove(dll.parent_path() / "libxess.dll");
        { std::ofstream(dll) << "not a library"; const std::string was = all(); CHECK(!gamefile::place("Test Game.exe", gamefile::look(folder)).empty() && all() == was); }
        fs::remove(dll); fs::copy_file(built / "fsr2.dll", dll); fs::create_directories(root / "EasyAntiCheat"); std::ofstream(root / "EasyAntiCheat/EasyAntiCheat_EOS_Setup.exe") << "x";
        open("Test Game.exe"); CHECK(!row("Game data file")->findChild<QAbstractButton*>()->isEnabled() && row("Game data file")->toolTip().contains("anti-cheat")); low("guarded"); CHECK(!gamefile::place("Test Game.exe", gamefile::look(folder)).empty());
    }
#endif
    w.close(); fs::remove_all(dir);
    std::printf(bad ? "%d wrong\n" : "ok\n", bad); return bad != 0;
}
