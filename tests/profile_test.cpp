// profile_test: which programs the layer runs in (wanted_here, its six steps in order), and that a change to a settings file
// leaves every line it does not know as it was.
#include "../src/layer/profile.hpp"
#include "../src/layer/share.hpp"
#include <cstdio>
#include <sstream>
using namespace amdnr;

static int bad = 0;
#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); ++bad; } } while (0)
static std::string text(const fs::path& p) { std::ifstream f(p); std::stringstream s; s << f.rdbuf(); return s.str(); }

int main() {
    char dir[] = "/tmp/everlit-profile-XXXXXX"; if (!mkdtemp(dir)) return 1;
    setenv("XDG_CONFIG_HOME", dir, 1); fs::create_directories(fs::path(dir) / "everlit/games");
    const char* const all[] = {"EVERLIT", "AMDNR", "EVERLIT_DISABLE", "AMDNR_DISABLE", "SteamAppId", "SteamGameId", "WINEPREFIX", "STEAM_COMPAT_DATA_PATH"};
    const auto clear = [&] { for (const char* v : all) unsetenv(v); };
    const auto set = [](const char* v, const char* to = "1") { setenv(v, to, 1); };
    const auto every = [](bool on) { CHECK(edit_toml(config_dir() / "config.toml", "# x", {{"everywhere", on ? "true" : "false"}})); };
    const auto file = [](const char* g, const char* t) { CHECK(write_file(Settings::game_file(g), t)); };
    clear();
    // 6: nothing says yes
    CHECK(!everywhere()); CHECK(!wanted_here("Game.exe"));
    set("SteamAppId"); CHECK(!wanted_here("Game.exe")); clear();
    // 5: everywhere, and a game
    every(true); CHECK(everywhere());
    for (const char* v : {"SteamAppId", "SteamGameId", "WINEPREFIX", "STEAM_COMPAT_DATA_PATH"}) { set(v, "x"); CHECK(wanted_here("Game.exe")); clear(); set(v, ""); CHECK(!wanted_here("Game.exe")); clear(); }
    for (const char* g : {"firefox", "mpv", "vlc", "everlit"}) CHECK(!wanted_here(g));
    every(false); set("SteamAppId"); CHECK(!wanted_here("Game.exe")); every(true);
    // 4: the game's own file, over everywhere and without it
    file("Game.exe", "enabled = false\n"); CHECK(!wanted_here("Game.exe"));
    file("Game.exe", "enabled = true\n"); clear(); CHECK(wanted_here("Game.exe")); every(false); CHECK(wanted_here("Game.exe"));
    file("Other.exe", "nr = true\n"); CHECK(!wanted_here("Other.exe")); every(true); set("WINEPREFIX", "/x"); CHECK(wanted_here("Other.exe"));   // a file that doesn't say
    // 3: the launch options over the file
    set("EVERLIT", "0"); CHECK(!wanted_here("Game.exe")); file("Game.exe", "enabled = false\n"); set("EVERLIT", "1"); CHECK(wanted_here("Game.exe"));
    unsetenv("EVERLIT"); set("AMDNR", "1"); CHECK(wanted_here("Game.exe")); set("AMDNR", "0"); file("Game.exe", "enabled = true\n"); CHECK(!wanted_here("Game.exe"));
    set("EVERLIT", "1"); CHECK(wanted_here("Game.exe"));   // the new name before the old
    // 2: never in these, whatever is set
    for (const char* g : {"kwin_wayland", "steam", "steamwebhelper", "explorer.exe", "python3.14", "fossilize_replay"}) { file(g, "enabled = true\n"); CHECK(!wanted_here(g)); }
    // 1: off
    for (const char* v : {"EVERLIT_DISABLE", "AMDNR_DISABLE"}) { set(v); CHECK(!wanted_here("Game.exe")); unsetenv(v); }
    clear();

    // Read, change, write
    const fs::path p = Settings::game_file("Keep.exe");
    file("Keep.exe", "# my notes\nenabled = true\n\nquality = \"faster\"   # was high\n  fg_target = 160\nsome_day = \"what = this # is\"\nlimit = 60\nlimit = 90\n");
    CHECK(edit_toml(p, "# new", {{"quality", "\"native\""}, {"limit", std::nullopt}, {"nr", "true"}, {"not_there", std::nullopt}}));
    CHECK(text(p) == "# my notes\nenabled = true\n\nquality = \"native\"   # was high\n  fg_target = 160\nsome_day = \"what = this # is\"\nnr = true\n");
    CHECK(!fs::exists(p.string() + ".tmp"));
    // The menu's own save: unknown lines stay, and everything comes back as it was set
    Settings s; s.load("Keep.exe"); CHECK(s.quality == 0 && s.on && !s.fg_own);
    s.quality = 4; s.style = 1; s.detail = 0.6f; s.skin = 0.35f; s.sharpen = 0.4f; s.edge_guard = 0.5f; s.game_motion = false; s.depth_image = "D32F 1.000"; s.limit = 75; s.spread = 3;
    s.fg = s.fg_own = true; s.fg_multiplier = 3; s.fg_v4 = false;
    CHECK(s.save_game("Keep.exe"));
    const std::string t = text(p); CHECK(t.find("# my notes\n") == 0); CHECK(t.find("some_day = \"what = this # is\"\n") != std::string::npos); CHECK(t.find("fg_target = 160\n") != std::string::npos);
    Settings r; r.load("Keep.exe"); CHECK(r.lines() == [&] { Settings w = s; w.fg_target = 160; w.fg_target_own = true; return w.lines(); }());
    s.sharpen = 0; s.edge_guard = 1; s.game_motion = true; CHECK(s.save_game("Keep.exe"));   // back at their defaults: gone again
    for (const char* k : {"sharpen", "edge_guard", "game_motion"}) CHECK(!read_toml(p).count(k));
    // The keys of every game beside the switch
    CHECK(s.save_keys()); CHECK(everywhere()); every(false); r.load("none"); CHECK(r.key_menu == s.key_menu && r.key_toggle == s.key_toggle);
    // 1/3 and 1/4 per frame: with the game's motion, from a frame rate each; no stutter or short dip closes them
    ShareGate g; const float l3 = float(kShareFps[3]), l4 = float(kShareFps[4]);
    const auto play = [&](float fps, float seconds, bool motion = true) { for (float t = 0; t < seconds; t += 1 / fps) g.step(1 / fps, motion); };
    play(200, 20, false); CHECK(!g.may(3) && !g.may(4) && g.may(2) && g.use(4) == 2 && g.use(1) == 1 && g.why() == "1/3 and 1/4 need the game's motion data.");
    play(l4 * 1.2f, 6); CHECK(g.may(3) && g.may(4) && g.use(4) == 4 && g.why().empty());
    for (int i = 0; i < 40; ++i) { play(l4 * 1.2f, 2); g.step(0.4f, true); } CHECK(g.may(4));   // a hitch every two seconds
    play(l4 * 0.6f, 5); CHECK(g.may(4)); play(l4 * 1.2f, 6); CHECK(g.may(4));   // five slow seconds
    g.step(20, true); CHECK(g.may(4));   // a loading screen
    play(l4 * 0.93f, 60); CHECK(g.may(4));   // inside the margin: stays
    play(l4 * 0.85f, 12); CHECK(!g.may(4) && g.may(3) && g.use(4) == 3 && g.why() == "1/4 needs " + std::to_string(kShareFps[4]) + " fps.");
    play(l4 * 0.95f, 60); CHECK(!g.may(4));   // and from below as well
    play(l3 * 0.85f, 12); CHECK(g.use(4) == 2); play(l4 * 1.2f, 6); CHECK(g.use(4) == 4 && g.use(3) == 3);
    g.step(0.01f, false); CHECK(g.use(4) == 2); g.step(0.01f, true); CHECK(g.use(4) == 4);   // the motion lost: at once; and back
    fs::remove_all(dir);
    std::printf(bad ? "%d wrong\n" : "ok\n", bad); return bad != 0;
}
