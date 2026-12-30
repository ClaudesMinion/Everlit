// profile_test: which programs the layer runs in (wanted_here, its six steps in order), and that a change to a settings file
// leaves every line it does not know as it was.
#include "../src/layer/profile.hpp"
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
    s.quality = 4; s.style = 1; s.detail = 0.6f; s.skin = 0.35f; s.sharpen = 0.25f; s.grain = 0.35f; s.keep_lights = true; s.edge_guard = 0.5f; s.sky = 0.4f; s.distance = 0.75f; s.subject = 1.25f; s.game_motion = false; s.depth_image = "D32F 1.000"; s.limit = 75; s.spread = 3;
    s.fg = s.fg_own = true; s.fg_multiplier = 3; s.fg_v4 = false;
    CHECK(s.save_game("Keep.exe"));
    const std::string t = text(p); CHECK(t.find("# my notes\n") == 0); CHECK(t.find("some_day = \"what = this # is\"\n") != std::string::npos); CHECK(t.find("fg_target = 160\n") != std::string::npos);
    Settings r; r.load("Keep.exe"); CHECK(r.lines() == [&] { Settings w = s; w.fg_target = 160; w.fg_target_own = true; return w.lines(); }());
    CHECK(Settings{}.edge_guard == 0 && Settings{}.game_motion);   // Edge guard is off until asked for
    s.sharpen = 0; s.grain = 0; s.keep_lights = false; s.edge_guard = 0; s.sky = s.distance = s.subject = 1; s.game_motion = true; CHECK(s.save_game("Keep.exe"));   // back at their defaults: gone again
    for (const char* k : {"sharpen", "grain", "keep_lights", "edge_guard", "sky", "distance", "subject", "game_motion"}) CHECK(!read_toml(p).count(k));
    {   // a new game: Highlights and the HUD's text on, game data off. A file from before that says nothing of them: all three as they were, off
        Settings n; n.load("Brand New.exe"); CHECK(n.keep_lights && n.hud == 1 && !n.use_data);
        CHECK(n.save_game("Brand New.exe")); Settings again; again.load("Brand New.exe"); CHECK(again.keep_lights && again.hud == 1 && !again.use_data);
        CHECK(write_file(Settings::game_file("Before.exe"), "enabled = true\nnr = true\n")); Settings o; o.load("Before.exe"); CHECK(!o.keep_lights && o.hud == 0 && !o.use_data);
        CHECK(write_file(Settings::game_file("Bool.exe"), "nr = true\nprotect_hud = true\n")); o.load("Bool.exe"); CHECK(o.hud == 2);
        CHECK(write_file(Settings::game_file("Bool.exe"), "nr = true\nprotect_hud = false\n")); o.load("Bool.exe"); CHECK(o.hud == 0);
        n.hud = 2; n.keep_lights = false; n.use_data = true; CHECK(n.save_game("Brand New.exe")); again.load("Brand New.exe"); CHECK(again.hud == 2 && !again.keep_lights && again.use_data);
    }
    // The network is the desktop app's to set: the menu's save leaves the line as it is, there or not
    CHECK(!s.full && !read_toml(p).count("network"));
    file("Full.exe", "enabled = true\nnetwork = \"full\"   # for pictures\n"); { Settings a; a.load("Full.exe"); CHECK(a.full); a.quality = 1; a.full = false; CHECK(a.save_game("Full.exe")); CHECK(text(Settings::game_file("Full.exe")).find("network = \"full\"   # for pictures\n") != std::string::npos); }
    // The keys of every game beside the switch
    CHECK(s.save_keys()); CHECK(everywhere()); every(false); r.load("none"); CHECK(r.key_menu == s.key_menu && r.key_toggle == s.key_toggle);
    file("Auto.exe", "enabled = true\nframe_generation = true\nfg_multiplier = 3\nfg_auto = true\nfg_target = 160\n"); { Settings a; a.load("Auto.exe"); CHECK(a.fg_auto == kAutoFg && a.multiplier() == (kAutoFg ? a.fg_now : 3)); }   // shelved: at its fixed multiplier
    fs::remove_all(dir);
    std::printf(bad ? "%d wrong\n" : "ok\n", bad); return bad != 0;
}
