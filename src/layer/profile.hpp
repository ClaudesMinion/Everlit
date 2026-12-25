// Settings on disk, TOML with plain `key = value` lines:
//   ~/.config/everlit/config.toml          hotkeys (evdev key names)
//   ~/.config/everlit/games/<exe>.toml     enabled, nr, quality, strength, paper_white, limit, smoothing, auto_hdr, peak_nits; frame_generation, fg_* (fg_auto, fg_target: Auto FG) once set in the menu
#pragma once
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include "../env.hpp"
#include "input.hpp"

namespace amdnr {
namespace fs = std::filesystem;

inline std::string env(const char* n) { const char* v = std::getenv(n); return v ? v : ""; }
// Our folder in there; the one of the project's first name while the installer hasn't moved it
inline fs::path named(const fs::path& in) {
    std::error_code ec;
    return !fs::exists(in / "everlit", ec) && fs::exists(in / "amdnr", ec) ? in / "amdnr" : in / "everlit";
}
inline fs::path config_dir() {
    const std::string x = env("XDG_CONFIG_HOME");
    return named(x.empty() ? fs::path(env("HOME")) / ".config" : fs::path(x));
}
inline fs::path data_dir() {
    const char* x = own_env("DATA");
    return x && *x ? fs::path(x) : named(fs::path(env("HOME")) / ".local/share");
}

// The game: under Wine the .exe of the command line, else the program itself.
inline std::string game_name() {
    static const std::string name = [] {
        std::ifstream f("/proc/self/cmdline", std::ios::binary);
        std::string arg, exe;
        for (int i = 0; i < 4 && std::getline(f, arg, '\0'); ++i) {
            const size_t cut = arg.find_last_of("/\\");
            const std::string base = cut == std::string::npos ? arg : arg.substr(cut + 1);
            if (base.size() > 4 && strcasecmp(base.c_str() + base.size() - 4, ".exe") == 0) { exe = base; break; }
        }
        std::error_code ec;
        if (exe.empty()) exe = fs::read_symlink("/proc/self/exe", ec).filename().string();
        return exe;
    }();
    return name;
}

using Toml = std::map<std::string, std::string>;
inline Toml read_toml(const fs::path& p) {
    Toml t; std::ifstream f(p); std::string line;
    const auto trim = [](std::string s) {
        const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    while (std::getline(f, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos || trim(line)[0] == '#') continue;
        std::string v = trim(line.substr(eq + 1));
        if (!v.empty() && v[0] == '"') { const size_t e = v.find('"', 1); v = v.substr(1, e == std::string::npos ? e : e - 1); }
        else v = trim(v.substr(0, v.find('#')));
        t[trim(line.substr(0, eq))] = v;
    }
    return t;
}
inline bool write_file(const fs::path& p, const std::string& text) {
    std::error_code ec; fs::create_directories(p.parent_path(), ec);
    const fs::path tmp = p.string() + ".tmp";
    { std::ofstream f(tmp); f << text; if (!f.flush()) return false; }
    fs::rename(tmp, p, ec);
    return !ec;
}

inline const char* const kStyle[3] = {"standard", "natural", "cinematic"};
inline constexpr float kStyleDetail[3] = {1.0f, 0.6f, 1.0f};   // the detail a style starts with: at 100 % Natural flickers a quarter more than Standard
inline const char* const kQuality[5] = {"native", "quality", "balanced", "performance", "ultra_performance"};   // as the menu shows them, left to right
inline int quality_of(const std::string& word, int other) {   // and by the names they had until 2026-12-25
    static const std::map<std::string, int> old = {{"high", 1}, {"fast", 3}, {"faster", 3}, {"fastest", 4}};
    for (int q = 0; q < 5; ++q) if (word == kQuality[q]) return q;
    const auto i = old.find(word); return i == old.end() ? other : i->second;
}

struct Settings {
    // A new game starts with NR off: the player turns it on, and that is kept for the game
    bool enabled = true, on = false, steady = true, foveated = true, hud = false;
    int spread = 2;   // the frames a run of the network is spread over: 1, 2 or 3
    int quality = 3;
    int passes = 1; bool pass2_performance = false; float pass2_strength = 0.8f; bool pass2_colours = true;   // the further passes
    float strength = 1.0f, paper_white = 203.0f;
    int style = 0; float light = 1.0f, detail = 1.0f, skin = 1.0f, colour = 1.0f;   // the Look page; detail: of all but skin
    float sharpen = 0; bool sharpen_detail = false;   // a trial: the finished picture, or only what the network adds
    bool fg = false, fg_performance = true, fg_own = false;   // frame generation (lsfg.hpp); fg_own: set in our menu
    int fg_multiplier = 2; float fg_flow = 0.8f;
    bool fg_auto = false; int fg_target = 120;   // Auto FG: the multiplier is chosen to show this many frames per second
    bool fg_target_own = false;                  // chosen, not the default
    int fg_now = 2;                              // the one it has chosen; never saved
    int multiplier() const { return fg_auto ? fg_now : fg_multiplier; }
    int limit = 0;            // frames per second the game is held to; 0: off
    bool auto_hdr = false, desktop_light = true; float peak = 600;   // Auto HDR: an SDR game shown in HDR10, its brightest white in nits; desktop_light: as bright as the desktop's settings say
    bool smooth = false;      // Framerate smoothing: the limit is chosen from the frame time
    int key_menu = 110, key_toggle = 111;   // Insert, Delete

    static fs::path game_file() { return config_dir() / "games" / (game_name() + ".toml"); }
    static float number(const Toml& t, const char* k, float d, float lo, float hi) {
        const auto i = t.find(k); if (i == t.end()) return d;
        char* e = nullptr; const float v = std::strtof(i->second.c_str(), &e);
        return e != i->second.c_str() && v >= lo && v <= hi ? v : d;
    }
    void load() {
        const Toml g = read_toml(game_file()), c = read_toml(config_dir() / "config.toml");
        const auto flag = [&](const char* k, bool d) { const auto i = g.find(k); return i == g.end() ? d : i->second == "true"; };
        enabled = flag("enabled", true); on = flag("nr", on); steady = flag("steady_light", true); spread = flag("two_frames", true) ? 2 : 1; spread = int(number(g, "spread", float(spread), 1, 3)); foveated = flag("foveated", foveated); hud = flag("protect_hud", false);
        if (const auto i = g.find("quality"); i != g.end()) quality = quality_of(i->second, quality);
        strength = number(g, "strength", 1.0f, 0.0f, 1.0f);
        if (const auto i = g.find("style"); i != g.end()) for (int q = 0; q < 3; ++q) if (i->second == kStyle[q]) style = q;
        light = number(g, "light", 1.0f, 0.0f, 2.0f); detail = number(g, "detail", kStyleDetail[style], 0.0f, 1.0f);
        skin = number(g, "skin_detail", detail, 0.0f, 1.0f);   // none, or the -1 of earlier versions: as the rest
        colour = number(g, "colour", 1.0f, 0.0f, 1.0f);
        sharpen = number(g, "sharpen", 0.0f, 0.0f, 1.0f); sharpen_detail = flag("sharpen_detail", false);
        passes = int(number(g, "passes", 1, 1, 3)); pass2_performance = flag("multi_pass_performance", false);
        pass2_strength = number(g, "multi_pass_strength", pass2_strength, 0.0f, 1.0f); pass2_colours = flag("multi_pass_keep_colours", true);
        paper_white = number(g, "paper_white", 203.0f, 80.0f, 500.0f);
        limit = int(number(g, "limit", 0, 0, 240)); if (limit < 20) limit = 0;
        smooth = flag("smoothing", false); if (smooth) limit = 0;   // one or the other
        auto_hdr = flag("auto_hdr", false); desktop_light = flag("hdr_brightness_from_desktop", true); peak = number(g, "peak_nits", 600, 300, 2000);
        if (const char* e = own_env("AUTO_HDR"); e && *e == '1') auto_hdr = true;   // for tests
        if ((fg_own = g.count("frame_generation"))) {
            fg = flag("frame_generation", false); fg_performance = flag("fg_performance", true);
            fg_multiplier = int(number(g, "fg_multiplier", 2, 2, 20)); fg_flow = number(g, "fg_flow_scale", 0.8f, 0.25f, 1.0f);
            fg_auto = flag("fg_auto", false); fg_target = int(number(g, "fg_target", 120, 30, 360)); fg_target_own = g.count("fg_target");
        }
        const auto key = [&](const char* k, int& code) { const auto i = c.find(k); if (i != c.end()) if (const int v = key_code(i->second)) code = v; };
        key("menu", key_menu); key("toggle", key_toggle);
    }
    bool save_game() const {
        char n[720]; std::snprintf(n, sizeof n, "style = \"%s\"\nlight = %.2f\ndetail = %.2f\nskin_detail = %.2f\ncolour = %.2f\nstrength = %.2f\npaper_white = %.0f\npasses = %d\nmulti_pass_performance = %s\nmulti_pass_strength = %.2f\nmulti_pass_keep_colours = %s\nlimit = %d\nsmoothing = %s\nauto_hdr = %s\nhdr_brightness_from_desktop = %s\npeak_nits = %.0f\n", kStyle[style], light, detail, skin, colour, strength, paper_white, passes, pass2_performance ? "true" : "false", pass2_strength, pass2_colours ? "true" : "false", limit, smooth ? "true" : "false", auto_hdr ? "true" : "false", desktop_light ? "true" : "false", peak);
        char l[192] = "";
        if (fg_own) std::snprintf(l, sizeof l, "frame_generation = %s\nfg_multiplier = %d\nfg_flow_scale = %.2f\nfg_performance = %s\nfg_auto = %s\n", fg ? "true" : "false", fg_multiplier, fg_flow, fg_performance ? "true" : "false", fg_auto ? "true" : "false");
        char h[64] = ""; if (sharpen > 0) std::snprintf(h, sizeof h, "sharpen = %.2f\nsharpen_detail = %s\n", sharpen, sharpen_detail ? "true" : "false");
        if (fg_own && fg_target_own) std::snprintf(l + std::strlen(l), sizeof l - std::strlen(l), "fg_target = %d\n", fg_target);
        return write_file(game_file(), "# Everlit, settings of this game (written by its menu)\nenabled = " + std::string(enabled ? "true" : "false") +
                                           "\nnr = " + (on ? "true" : "false") + "\nquality = \"" + kQuality[quality] + "\"\nsteady_light = " + (steady ? "true" : "false") + "\nspread = " + std::to_string(spread) + "\nfoveated = " + (foveated ? "true" : "false") + "\nprotect_hud = " + (hud ? "true" : "false") + "\n" + n + h + l);
    }
    bool save_keys() const {
        return write_file(config_dir() / "config.toml", "# Everlit, hotkeys of every game\nmenu = \"" + key_name(key_menu) +
                                                             "\"\ntoggle = \"" + key_name(key_toggle) + "\"\n");
    }
};

// Whether this process is one to run in. Everything else never sees the layer (vkNegotiate... declines).
inline bool wanted_here() {
    if (!env("AMDNR_DISABLE").empty()) return false;   // the manifest knows EVERLIT_DISABLE only
    const char* v = own_env(""); const std::string e = v ? v : "", g = game_name();
    for (const char* no : {"kwin_wayland", "kwin_x11", "plasmashell", "Xwayland", "gamescope", "gamescope-wl", "steam", "steamwebhelper", "explorer.exe"})
        if (g == no) return false;
    if (g.rfind("python", 0) == 0) return false;   // launchers (Faugus, Lutris): their games inherit EVERLIT=1
    if (e == "0") return false;
    if (e == "1") return true;
    const Toml t = read_toml(Settings::game_file());
    const auto i = t.find("enabled");
    return i != t.end() && i->second == "true";
}
}  // namespace amdnr
