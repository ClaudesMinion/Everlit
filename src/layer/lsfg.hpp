// Frame generation by lsfg-vk 2, the layer after ours, controlled from our menu.
// lsfg-vk re-reads its config file while the game runs, but only for a game the file listed at its start. So each game
// gets a file of ours, ~/.config/everlit/lsfg/<exe>.toml, named to lsfg-vk by LSFGVK_CONFIG before it looks: always one
// profile for this game, multiplier 1 = off. The user's own ~/.config/lsfg-vk/conf.toml is read, never written: a game
// not yet set here starts from its profile there.
#pragma once
#include <link.h>
#include <vector>
#include "profile.hpp"

namespace amdnr {
class Lsfg {
public:
    // Before lsfg-vk loads its config. Once per process.
    void start() {
        if (started_) return;
        started_ = true;
        if (!env("DISABLE_LSFGVK").empty()) { problem_ = "Frame generation is disabled by DISABLE_LSFGVK in the launch options."; return; }
        if (!env("LSFGVK_ENV").empty()) { problem_ = "Frame generation is set by LSFGVK_ENV in the launch options."; return; }
        if (loaded()) { problem_ = "This game loads lsfg-vk too early to set it here. Use lsfg-vk's own app for it."; return; }
        // a launcher's children inherit our LSFGVK_CONFIG: what the user had is kept beside it
        std::string theirs = env("LSFGVK_CONFIG");
        if (theirs.rfind((config_dir() / "lsfg").string(), 0) == 0) { const char* v = own_env("LSFGVK_CONFIG"); theirs = v ? v : ""; }
        else if (!theirs.empty()) setenv("EVERLIT_LSFGVK_CONFIG", theirs.c_str(), 1);
        import(theirs, game_name());
        if (dll_.empty()) find_dll();
        Settings s; load(s);
        if (dll_.empty()) problem_ = kNoDll;
        if (!write(s)) { problem_ = "Couldn't write lsfg-vk's settings."; return; }
        setenv("LSFGVK_CONFIG", file().c_str(), 1);
        active_ = true;
    }
    // From outside the game, for the desktop app: what it would start with, and why it could not run
    void look(const std::string& game) {
        import(env("LSFGVK_CONFIG"), game); if (dll_.empty()) find_dll();
        problem_ = !installed() ? kMissing : dll_.empty() ? kNoDll : "";
    }
    std::string look_problem() const { return problem_; }
    // The game's settings: its own once changed in the menu, else its lsfg-vk profile's
    void load(Settings& s, const std::string& game = game_name()) const {
        s.load(game);
        if (!s.fg_own && imported_) { s.fg = theirs_.fg; s.fg_multiplier = theirs_.fg_multiplier; s.fg_flow = theirs_.fg_flow; s.fg_performance = theirs_.fg_performance; }
    }
    // Why it cannot run, "" when it can. Without the DLL lsfg-vk fails the game's presents, so nothing may turn it on.
    std::string problem() const {
        if (!problem_.empty()) return problem_;
        return loaded() ? "" : kMissing;
    }
    bool write(const Settings& s) const {
        std::error_code ec;
        const bool on = s.fg && !dll_.empty() && fs::is_regular_file(dll_, ec);
        char n[96]; std::snprintf(n, sizeof n, "multiplier = %d\nflow_scale = %.2f\n", on ? s.multiplier() : 1, s.fg_flow);
        std::string t = "# lsfg-vk settings of this game, written by Everlit's menu\nversion = 2\n\n[global]\n" + global_ + (dll_.empty() ? "" : "dll = " + quote(dll_) + "\n") +
                        "\n[[profile]]\nname = \"Everlit\"\nactive_in = [ " + quote(game_name()) + " ]\n" + n + "performance_mode = " + (s.fg_performance ? "true" : "false") +
                        "\noverride_present_mode = " + (on && override_ ? "true" : "false") + "\n" + profile_;   // the override would hold the game to vsync even when off
        return write_file(file(), t);
    }
    bool paced() const { return override_; }   // turning it on or off also changes the present mode, which takes a new swapchain
    bool active() const { return active_; }
private:
    static constexpr const char* kMissing = "lsfg-vk isn't loaded in this game. Install lsfg-vk 2 to use frame generation.";
    static constexpr const char* kNoDll = "lsfg-vk.dll wasn't found. It belongs in Steam's Lossless Scaling folder.";
    static bool installed() {   // its manifest where the Vulkan loader looks for layers
        std::error_code ec;
        for (const fs::path& d : {fs::path("/usr/share"), fs::path("/usr/local/share"), fs::path("/etc"), fs::path(env("HOME")) / ".local/share"})
            if (fs::exists(d / "vulkan/implicit_layer.d/VkLayer_LSFGVK_frame_generation.json", ec)) return true;
        return false;
    }
    static fs::path file() { return config_dir() / "lsfg" / (game_name() + ".toml"); }
    static std::string quote(const std::string& s) { std::string o = "\""; for (char c : s) { if (c == '"' || c == '\\') o += '\\'; o += c; } return o + "\""; }
    static std::string trim(const std::string& s) { const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r"); return a == std::string::npos ? "" : s.substr(a, b - a + 1); }
    // the strings of a TOML value: "one", 'one' or [ "several" ]
    static std::vector<std::string> strings(const std::string& v) {
        std::vector<std::string> o;
        for (size_t i = 0; i < v.size(); ++i) {
            const char q = v[i]; if (q == '#') { i = v.find('\n', i); if (i == std::string::npos) break; continue; }
            if (q != '"' && q != '\'') continue;
            std::string s;
            for (++i; i < v.size() && v[i] != q; ++i) { if (q == '"' && v[i] == '\\' && i + 1 < v.size()) ++i; s += v[i]; }
            o.push_back(s);
        }
        return o;
    }
    static bool loaded() {
        return dl_iterate_phdr([](dl_phdr_info* i, size_t, void*) { return int(i->dlpi_name && std::string(i->dlpi_name).find("liblsfg-vk-layer") != std::string::npos); }, nullptr) != 0;
    }
    void import(const std::string& path, const std::string& game) {
        const std::string x = env("XDG_CONFIG_HOME");
        std::ifstream f;
        for (const fs::path& p : {fs::path(path), (x.empty() ? fs::path(env("HOME")) / ".config" : fs::path(x)) / "lsfg-vk/conf.toml", fs::path("/etc/lsfg-vk/conf.toml")})
            if (!p.empty()) { f.clear(); f.open(p); if (f) break; }
        std::vector<std::pair<std::string, Toml>> sections; std::string line;
        while (f && std::getline(f, line)) {
            line = trim(line);
            if (line.empty() || line[0] == '#') continue;
            if (line[0] == '[') { sections.push_back({line.substr(0, line.find_last_of(']') + 1), {}}); continue; }
            const size_t eq = line.find('='); if (eq == std::string::npos || sections.empty()) continue;
            const std::string k = trim(line.substr(0, eq)); std::string v = trim(line.substr(eq + 1));
            if (!v.empty() && v[0] == '[') while (v.find(']') == std::string::npos && std::getline(f, line)) v += "\n" + line;
            sections.back().second[k] = v;
        }
        for (auto& [name, t] : sections) {
            if (name == "[global]") for (auto& [k, v] : t) { if (k == "dll") { const auto s = strings(v); if (!s.empty()) dll_ = s[0]; } else global_ += k + " = " + v + "\n"; }
            if (name != "[[profile]]" || imported_) continue;
            bool mine = false;
            for (const std::string& e : strings(t["active_in"])) mine |= e.substr(e.find_last_of("/\\") + 1) == game;
            if (!mine) continue;
            imported_ = true; profile_.clear();
            const int m = std::atoi(t["multiplier"].c_str());
            theirs_.fg = m > 1; theirs_.fg_multiplier = m > 1 ? m : 2;
            theirs_.fg_flow = Settings::number(t, "flow_scale", 1.0f, 0.25f, 1.0f); theirs_.fg_performance = t["performance_mode"].rfind("true", 0) == 0;
            override_ = t["override_present_mode"].rfind("true", 0) == 0;
            for (auto& [k, v] : t)   // pacing, GPU and whatever else it has: as they are
                if (k != "name" && k != "active_in" && k != "multiplier" && k != "flow_scale" && k != "performance_mode" && k != "override_present_mode") profile_ += k + " = " + v + "\n";
        }
        std::error_code ec; if (!dll_.empty() && !fs::is_regular_file(dll_, ec)) dll_.clear();
    }
    void find_dll() {
        std::vector<std::string> roots;
        for (const char* steam : {".local/share/Steam", ".steam/steam"}) {
            const fs::path s = fs::path(env("HOME")) / steam; roots.push_back(s.string());
            std::ifstream f(s / "steamapps/libraryfolders.vdf"); std::string line;
            while (f && std::getline(f, line)) if (line.find("\"path\"") != std::string::npos) if (const auto v = strings(line); v.size() > 1) roots.push_back(v[1]);
        }
        std::error_code ec;
        for (const std::string& r : roots) { const fs::path p = fs::path(r) / "steamapps/common/Lossless Scaling/lsfg-vk.dll"; if (fs::is_regular_file(p, ec)) { dll_ = p.string(); return; } }
    }
    bool started_ = false, active_ = false, imported_ = false, override_ = true;
    std::string problem_, dll_, global_, profile_ = "pacing_mode = \"vsync\"\n";
    Settings theirs_;
};
inline Lsfg& lsfg() { static Lsfg l; return l; }
}  // namespace amdnr
