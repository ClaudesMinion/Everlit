// Settings on disk, TOML with plain `key = value` lines:
//   ~/.config/everlit/config.toml          hotkeys (evdev key names); everywhere: on in every game (the desktop app's switch)
//   ~/.config/everlit/games/<exe>.toml     enabled, nr, network, quality, strength, paper_white, limit, smoothing, auto_hdr, peak_nits; frame_generation, fg_* (fg_auto, fg_target: Auto FG) once set in the menu
#pragma once
#include "known_games.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <vector>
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

// Whether the Full network's files are all here
inline bool full_here() {
    std::error_code ec; const fs::path w = data_dir() / "weights/310.9.16", s = data_dir() / "root/dlssnr-amd";
    for (const fs::path& p : {w / "CC_SILVER_AARDWOLD_OPTIMIZED.bin", w / "CC_SILVER_AARDWOLD_OPTIMIZED_INT4.bin", s / "CC_SILVER_AARDWOLD_OPTIMIZED", s / "CC_SILVER_AARDWOLD_OPTIMIZED-ultra"}) if (!fs::exists(p, ec)) return false;
    return true;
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

// Where that .exe lies, for the desktop app; empty: a program of Linux, or not known
inline fs::path game_folder() {
    std::ifstream f("/proc/self/cmdline", std::ios::binary); std::string arg; const std::string name = game_name(); std::error_code ec;
    for (int i = 0; i < 4 && std::getline(f, arg, '\0'); ++i) {
        std::replace(arg.begin(), arg.end(), '\\', '/'); if (arg.size() < name.size() || arg.compare(arg.size() - name.size(), name.size(), name)) continue;
        fs::path p = arg;
        if (arg.size() > 2 && arg[1] == ':') p = fs::path(env("WINEPREFIX")) / "dosdevices" / std::string{char(std::tolower(static_cast<unsigned char>(arg[0]))), ':'} / fs::path(arg.substr(2)).relative_path();
        const fs::path whole = fs::canonical(p, ec); if (!ec && fs::is_regular_file(whole, ec)) return whole.parent_path();
    }
    return {};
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
// Keys to write, as they stand in the file; no value: the key goes. Every other line stays as it is, comments and unknown keys too.
using Changes = std::vector<std::pair<std::string, std::optional<std::string>>>;
inline bool edit_toml(const fs::path& p, const std::string& title, const Changes& changes) {
    std::string text, line; std::map<std::string, bool> done; std::map<std::string, std::string> to; std::ifstream f(p); const bool there = bool(f);
    for (const auto& [k, v] : changes) if (v) to[k] = *v; else done[k] = true;
    while (there && std::getline(f, line)) {
        const size_t eq = line.find('='), a = line.find_first_not_of(" \t\r");
        std::string k; if (eq != std::string::npos && a != std::string::npos && line[a] != '#') { k = line.substr(a, eq - a); k.erase(k.find_last_not_of(" \t") + 1); }
        const auto i = to.find(k);
        if (k.empty() || (i == to.end() && !done.count(k))) { text += line + "\n"; continue; }
        if (done[k]) continue;   // removed, or there twice
        done[k] = true;
        size_t e = line.find_first_not_of(" \t", eq + 1); if (e != std::string::npos && line[e] == '"') e = line.find('"', e + 1);
        const size_t note = e == std::string::npos ? e : line.find('#', e);
        text += k + " = " + i->second + (note == std::string::npos ? "" : "   " + line.substr(note)) + "\n";
    }
    if (!there) text = title + "\n";
    for (const auto& [k, v] : changes) if (v && !done[k]) { text += k + " = " + *v + "\n"; done[k] = true; }
    f.close();
    return write_file(p, text);
}

inline const char* const kHud[3] = {"false", "\"text\"", "true"};   // as they stand in the file
inline const char* const kStyle[3] = {"standard", "natural", "cinematic"};
inline constexpr float kStyleDetail[3] = {1.0f, 0.6f, 1.0f};   // the detail a style starts with: at 100 % Natural flickers a quarter more than Standard
inline const char* const kQuality[5] = {"native", "quality", "balanced", "performance", "ultra_performance"};   // as the menu shows them, left to right
inline int quality_of(const std::string& word, int other) {   // and by the names they had until 2026-12-25
    static const std::map<std::string, int> old = {{"high", 1}, {"fast", 3}, {"faster", 3}, {"fastest", 4}};
    for (int q = 0; q < 5; ++q) if (word == kQuality[q]) return q;
    const auto i = old.find(word); return i == old.end() ? other : i->second;
}

// Auto FG (2x to 4x chosen while playing) is shelved, owner 2026-12-25: a change of multiplier can take a 49 ms frame. true brings it back, in the menu and the app
inline constexpr bool kAutoFg = false;
struct Settings {
    // A new game starts with NR off: the player turns it on, and that is kept for the game
    bool enabled = true, on = false, steady = true, foveated = true;
    int hud = 1;   // Protect HUD, as kHud: a new game starts with its text kept, menus look wrong without; a file that doesn't say has it off
    bool use_data = false;   // look for the game's depth and motion (probe.hpp); read when the game starts. EVERLIT_GAME_DATA=1 or 0 goes first
    int spread = 2;   // the frames a run of the network is spread over: 1 to 4
    int quality = 3;
    bool full = false;   // network = "full": NVIDIA's larger one. Chosen in the desktop app alone and read when the game starts; lines() leaves it out, so the menu never writes it
    int passes = 1; bool pass2_performance = false; float pass2_strength = 0.8f; bool pass2_colours = true;   // the further passes
    float strength = 1.0f, paper_white = 203.0f;
    int style = 0; float light = 1.0f, detail = 1.0f, skin = 1.0f, colour = 1.0f;   // the Look page; detail: of all but skin
    float sharpen = 0, grain = 0; bool keep_lights = true;   // of what the network adds; over its change; bright lights keep the game's colour
    static constexpr float kMaxSharpen = 0.3f;   // above it fine texture shimmers over a quarter more in motion (docs/GATES.md)
    float edge_guard = 0; float sky = 1, distance = 1, subject = 1; bool game_motion = true;   // with game data on, once the game's depth and motion are found (probe.hpp)
    std::string depth_image, motion_image, game_data, game_data_note;   // game_data: the scores and the day; which they were, for the next start
    bool fg = false, fg_performance = true, fg_own = false;   // frame generation (lsfg.hpp); fg_own: set in our menu
    int fg_multiplier = 2; float fg_flow = 0.8f; bool fg_v4 = true;   // fg_v4: the LSFG 4.0 model, else 3.1; fg_performance is kept for 3.1, 4.0 has none
    bool fg_auto = false; int fg_target = 120;   // Auto FG: the multiplier is chosen to show this many frames per second
    bool fg_target_own = false;                  // chosen, not the default
    int fg_now = 2;                              // the one it has chosen; never saved
    int multiplier() const { return fg_auto ? fg_now : fg_multiplier; }
    int limit = 0;            // frames per second the game is held to; 0: off
    bool auto_hdr = false, desktop_light = true; float peak = 600;   // Auto HDR: an SDR game shown in HDR10, its brightest white in nits; desktop_light: as bright as the desktop's settings say
    bool smooth = false;      // Framerate smoothing: the limit is chosen from the frame time
    int key_menu = 110, key_toggle = 111;   // Insert, Delete
    int pad_open = 0;         // the menu by pad: held for half a second, 0: Select and Start, 1: Select alone

    static fs::path game_file(const std::string& game = game_name()) { return config_dir() / "games" / (game + ".toml"); }
    static float number(const Toml& t, const char* k, float d, float lo, float hi) {
        const auto i = t.find(k); if (i == t.end()) return d;
        char* e = nullptr; const float v = std::strtof(i->second.c_str(), &e);
        return e != i->second.c_str() && v >= lo && v <= hi ? v : d;
    }
    void load(const std::string& game = game_name()) {
        const Toml g = read_toml(game_file(game)), c = read_toml(config_dir() / "config.toml");
        const auto flag = [&](const char* k, bool d) { const auto i = g.find(k); return i == g.end() ? d : i->second == "true"; };
        enabled = flag("enabled", true); on = flag("nr", on); steady = flag("steady_light", true); spread = flag("two_frames", true) ? 2 : 1; spread = int(number(g, "spread", float(spread), 1, 4)); foveated = flag("foveated", foveated); if (const auto i = g.find("protect_hud"); !g.empty()) hud = i == g.end() ? 0 : i->second == "true" ? 2 : i->second == "text" ? 1 : 0;
        use_data = flag("read_game_data", false);
        if (const auto i = g.find("quality"); i != g.end()) quality = quality_of(i->second, quality);
        if (const auto i = g.find("network"); i != g.end()) full = i->second == "full";
        strength = number(g, "strength", 1.0f, 0.0f, 1.0f);
        if (const auto i = g.find("style"); i != g.end()) for (int q = 0; q < 3; ++q) if (i->second == kStyle[q]) style = q;
        light = number(g, "light", 1.0f, 0.0f, 2.0f); detail = number(g, "detail", kStyleDetail[style], 0.0f, 1.0f);
        skin = number(g, "skin_detail", detail, 0.0f, 1.0f);   // none, or the -1 of earlier versions: as the rest
        colour = number(g, "colour", 1.0f, 0.0f, 1.0f);
        sharpen = number(g, "sharpen", 0.0f, 0.0f, kMaxSharpen);
        grain = number(g, "grain", 0.0f, 0.0f, 1.0f); keep_lights = flag("keep_lights", g.empty());   // on in a new game; a file that doesn't say has it off
        edge_guard = number(g, "edge_guard", 0.0f, 0.0f, 1.0f); game_motion = flag("game_motion", true); sky = number(g, "sky", 1.0f, 0.0f, 1.0f); distance = number(g, "distance", 1.0f, 0.0f, 1.0f); subject = number(g, "subject", 1.0f, 1.0f, 1.5f);
        for (const auto& [k, v] : {std::pair{"depth_image", &depth_image}, {"motion_image", &motion_image}, {"game_data_found", &game_data}, {"game_data_note", &game_data_note}}) if (const auto i = g.find(k); i != g.end()) *v = i->second;
        if (depth_image.empty() && motion_image.empty() && game_data.empty()) if (const KnownGame* k = known_game(game)) { depth_image = k->depth; motion_image = k->motion; game_data = "came with Everlit"; }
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
            const auto m = g.find("fg_model"); fg_v4 = m == g.end() || m->second != "3.1";
            fg_auto = kAutoFg && flag("fg_auto", false); fg_target = int(number(g, "fg_target", 120, 30, 360)); fg_target_own = g.count("fg_target");
        }
        const auto key = [&](const char* k, int& code) { const auto i = c.find(k); if (i != c.end()) if (const int v = key_code(i->second)) code = v; };
        key("menu", key_menu); key("toggle", key_toggle);
        if (const auto i = c.find("pad_menu"); i != c.end()) pad_open = i->second == "select" ? 1 : 0;
    }
    // Everything the menu shows, as it is written
    Changes lines() const {
        const auto b = [](bool v) { return std::string(v ? "true" : "false"); };
        const auto n = [](const char* f, double v) { char t[32]; std::snprintf(t, sizeof t, f, v); return std::string(t); };
        const auto q = [](const std::string& v) { return "\"" + v + "\""; };
        using Maybe = std::optional<std::string>; const Maybe none;
        Changes c = {{"enabled", b(enabled)}, {"nr", b(on)}, {"quality", q(kQuality[quality])}, {"steady_light", b(steady)}, {"spread", std::to_string(spread)}, {"foveated", b(foveated)}, {"protect_hud", kHud[hud]},
            {"style", q(kStyle[style])}, {"light", n("%.2f", light)}, {"detail", n("%.2f", detail)}, {"skin_detail", n("%.2f", skin)}, {"colour", n("%.2f", colour)}, {"strength", n("%.2f", strength)}, {"paper_white", n("%.0f", paper_white)},
            {"passes", std::to_string(passes)}, {"multi_pass_performance", b(pass2_performance)}, {"multi_pass_strength", n("%.2f", pass2_strength)}, {"multi_pass_keep_colours", b(pass2_colours)},
            {"limit", std::to_string(limit)}, {"smoothing", b(smooth)}, {"auto_hdr", b(auto_hdr)}, {"hdr_brightness_from_desktop", b(desktop_light)}, {"peak_nits", n("%.0f", peak)},
            // only what was set or found
            {"sharpen", sharpen > 0 ? Maybe(n("%.2f", sharpen)) : none}, {"grain", grain > 0 ? Maybe(n("%.2f", grain)) : none}, {"keep_lights", keep_lights ? Maybe("true") : none}, {"edge_guard", edge_guard > 0 ? Maybe(n("%.2f", edge_guard)) : none}, {"read_game_data", use_data ? Maybe("true") : none}, {"game_motion", game_motion ? none : Maybe("false")}, {"sky", sky < 1 ? Maybe(n("%.2f", sky)) : none}, {"distance", distance < 1 ? Maybe(n("%.2f", distance)) : none}, {"subject", subject > 1 ? Maybe(n("%.2f", subject)) : none},
            {"depth_image", depth_image.empty() ? none : Maybe(q(depth_image))}, {"motion_image", motion_image.empty() ? none : Maybe(q(motion_image))}, {"game_data_found", game_data.empty() ? none : Maybe(q(game_data))}, {"game_data_note", game_data_note.empty() ? none : Maybe(q(game_data_note))}, {"two_frames", none}};   // an older version's word for spread
        if (fg_own) {
            for (auto& x : Changes{{"frame_generation", b(fg)}, {"fg_multiplier", std::to_string(fg_multiplier)}, {"fg_flow_scale", n("%.2f", fg_flow)}, {"fg_model", q(fg_v4 ? "4.0" : "3.1")}, {"fg_performance", b(fg_performance)}, {"fg_auto", b(fg_auto)}}) c.push_back(x);
            if (fg_target_own) c.push_back({"fg_target", std::to_string(fg_target)});
        }
        return c;
    }
    bool save_game(const std::string& game = game_name()) const { return edit_toml(game_file(game), "# Everlit, settings of this game (written by its menu)", lines()); }
    bool save_keys() const {
        return edit_toml(config_dir() / "config.toml", "# Everlit, for every game", {{"menu", "\"" + key_name(key_menu) + "\""}, {"toggle", "\"" + key_name(key_toggle) + "\""}, {"pad_menu", pad_open ? std::optional<std::string>("\"select\"") : std::nullopt}});
    }
};

inline bool everywhere() { const Toml c = read_toml(config_dir() / "config.toml"); const auto i = c.find("everywhere"); return i != c.end() && i->second == "true"; }
// Started by Steam, or running under Wine or Proton. Browsers, players and other programs that use Vulkan are neither
inline bool a_game() { for (const char* v : {"SteamAppId", "SteamGameId", "WINEPREFIX", "STEAM_COMPAT_DATA_PATH"}) if (!env(v).empty()) return true; return false; }
// Whether this process is one to run in. Everything else never sees the layer (vkNegotiate... declines).
inline bool wanted_here(const std::string& g = game_name()) {
    if (!env("EVERLIT_DISABLE").empty() || !env("AMDNR_DISABLE").empty()) return false;   // the manifest knows EVERLIT_DISABLE only
    // fossilize_replay: Steam building a game's shaders before it starts
    for (const char* no : {"kwin_wayland", "kwin_x11", "plasmashell", "Xwayland", "gamescope", "gamescope-wl", "steam", "steamwebhelper", "explorer.exe", "fossilize_replay", "everlit"})
        if (g == no) return false;
    if (g.rfind("python", 0) == 0) return false;   // launchers (Faugus, Lutris): their games inherit EVERLIT=1
    const char* v = own_env(""); const std::string e = v ? v : "";
    if (e == "0") return false;
    if (e == "1") return true;
    const Toml t = read_toml(Settings::game_file(g));
    if (const auto i = t.find("enabled"); i != t.end()) return i->second == "true";
    return everywhere() && a_game();
}
}  // namespace amdnr
