// Frame generation by lsfg-vk 2, the layer after ours, controlled from our menu.
// lsfg-vk re-reads its config file while the game runs, but only for a game the file listed at its start. So each game
// gets a file of ours, ~/.config/everlit/lsfg/<exe>.toml, named to lsfg-vk by LSFGVK_CONFIG before it looks: always one
// profile for this game, multiplier 1 = off. The user's own ~/.config/lsfg-vk/conf.toml is read, never written: a game
// not yet set here starts from its profile there.
// From 2.1.0 on it also gets the model and what the frames' values mean (models()): older versions refuse a file with keys they don't
// know. Asked for LSFG 4.0 without its files lsfg-vk fails instead of taking 3.1, so 4.0 is asked for only when the DLL has them.
#pragma once
#include <link.h>
#include <algorithm>
#include <cstring>
#include <iterator>
#include <vector>
#include <vulkan/vulkan.h>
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
        models_ = installed_models(); v4_ = has_v4(dll_);
        Settings s; load(s);
        if (dll_.empty()) problem_ = kNoDll;
        if (!write(s)) { problem_ = "Couldn't write lsfg-vk's settings."; return; }
        setenv("LSFGVK_CONFIG", file().c_str(), 1);
        active_ = true;
    }
    // From outside the game, for the desktop app: what it would start with, and why it could not run
    void look(const std::string& game) {
        import(env("LSFGVK_CONFIG"), game); if (dll_.empty()) find_dll();
        models_ = installed_models(); v4_ = has_v4(dll_);
        problem_ = !installed() ? kMissing : dll_.empty() ? kNoDll : "";
    }
    std::string look_problem() const { return problem_; }
    // The game's settings: its own once changed in the menu, else its lsfg-vk profile's
    void load(Settings& s, const std::string& game = game_name()) const {
        s.load(game);
        if (!s.fg_own && imported_) { s.fg = theirs_.fg; s.fg_multiplier = theirs_.fg_multiplier; s.fg_flow = theirs_.fg_flow; s.fg_performance = theirs_.fg_performance; s.fg_v4 = theirs_.fg_v4; }
    }
    bool models() const { return models_; }   // lsfg-vk 2.1.0 or later: it has two models and takes HDR
    bool v4_files() const { return v4_; }
    bool v4(const Settings& s) const { return models_ && v4_ && s.fg_v4; }   // the model it runs
    static constexpr const char* kNoV4 = "Running LSFG 3.1: the 4.0 files are missing. In Steam, choose the lsfg-vk beta of Lossless Scaling.";
    static constexpr const char* kOld = "This lsfg-vk is too old for LSFG 4.0 and HDR. Get 2.1.0: lsfg-vk-bin in the AUR, or lsfg-vk.dev.";
    // What the frames it gets are encoded in: ours, so HDR10 where Auto HDR makes that. True: it has to be told (write())
    bool signal(VkColorSpaceKHR s) {
        bool now = false;
        if (!asked_ && active_) if (const std::string l = loaded_path(); !l.empty()) { asked_ = true; const bool m = has(l, "lsfg-4.0"); now = m != models_; models_ = m; }   // the one that is really here
        now |= models_ && s != signal_; signal_ = s; return now && active_;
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
                        "\n[[profile]]\nname = \"Everlit\"\nactive_in = [ " + quote(game_name()) + " ]\n" + n + (models_ ? colours() + "model = \"" + (v4(s) ? "lsfg-4.0" : "lsfg-3.1") + "\"\n" : "") + "performance_mode = " + (s.fg_performance && !v4(s) ? "true" : "false") +
                        "\noverride_present_mode = " + (on && override_ ? "true" : "false") + "\n" + profile_;   // the override would hold the game to vsync even when off
        return write_file(file(), t);
    }
    bool paced() const { return override_; }   // turning it on or off also changes the present mode, which takes a new swapchain
    bool active() const { return active_; }
private:
    static constexpr const char* kMissing = "lsfg-vk isn't loaded in this game. Frame generation needs lsfg-vk 2.1.0: lsfg-vk-bin in the AUR, or lsfg-vk.dev.";
    static constexpr const char* kNoDll = "lsfg-vk.dll wasn't found. It belongs in Steam's Lossless Scaling folder.";
    std::string colours() const {
        const char* t[2] = {"srgb", "srgb"};
        if (signal_ == VK_COLOR_SPACE_HDR10_ST2084_EXT) t[0] = "hdr10", t[1] = "pq";
        if (signal_ == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT) t[0] = "scrgb", t[1] = "linear";
        return std::string("color_space = \"") + t[0] + "\"\ntransfer_function = \"" + t[1] + "\"\n";
    }
    static std::string content(const fs::path& p) { std::ifstream f(p, std::ios::binary); return std::string(std::istreambuf_iterator<char>(f), {}); }
    static bool has(const fs::path& p, const char* what) { return content(p).find(what) != std::string::npos; }
    // Whether every lsfg-vk the Vulkan loader could take knows the models. A Steam container shows the system's under /run/host
    static bool installed_models() {
        std::error_code ec; bool any = false, all = true;
        for (const fs::path& d : {fs::path("/usr/share"), fs::path("/run/host/usr/share"), fs::path("/usr/local/share"), fs::path("/etc"), fs::path(env("HOME")) / ".local/share"}) {
            const fs::path m = d / "vulkan/implicit_layer.d/VkLayer_LSFGVK_frame_generation.json"; if (!fs::exists(m, ec)) continue;
            const std::string t = content(m); const size_t k = t.find("\"library_path\""), c = k == std::string::npos ? k : t.find(':', k); if (c == std::string::npos) continue;
            const auto v = strings(t.substr(c, t.find('\n', c) - c)); if (v.empty()) continue;
            fs::path lib;
            if (v[0].find('/') != std::string::npos) lib = m.parent_path() / v[0];   // an absolute one stays itself
            else for (const char* l : {"lib", "lib64", "lib/x86_64-linux-gnu"}) if (fs::exists(d.parent_path() / l / v[0], ec)) { lib = d.parent_path() / l / v[0]; break; }
            if (lib.empty()) continue;
            any = true; all = all && has(lib, "lsfg-4.0");
        }
        return any && all;
    }
    static std::string loaded_path() {
        std::string o;
        dl_iterate_phdr([](dl_phdr_info* i, size_t, void* p) { if (!i->dlpi_name || !std::strstr(i->dlpi_name, "liblsfg-vk-layer")) return 0; *static_cast<std::string*>(p) = i->dlpi_name; return 1; }, &o);
        return o;
    }
    // The DLL's shaders are resources by number; 4.0's are 101 to 163
    static bool has_v4(const std::string& dll) {
        if (dll.empty()) return false;
        const std::string b = content(dll);
        const auto n = [&](size_t at, size_t bytes) { uint32_t v = 0; if (at + bytes <= b.size()) std::memcpy(&v, b.data() + at, bytes); return v; };
        const size_t pe = n(60, 4), opt = pe + 24, table = opt + n(pe + 20, 2); const uint32_t at = n(opt + (n(opt, 2) == 0x20b ? 128 : 112), 4);
        size_t base = 0;
        for (uint32_t i = 0; i < std::min(n(pe + 6, 2), 96u); ++i) { const size_t s = table + 40 * i; if (const uint32_t va = n(s + 12, 4); at && at >= va && at - va < std::max(n(s + 8, 4), n(s + 16, 4))) base = size_t(n(s + 20, 4)) + at - va; }
        if (!base) return false;
        const auto each = [&](size_t dir, const auto& f) { const uint32_t c = std::min(n(base + dir + 12, 2) + n(base + dir + 14, 2), 4096u); for (uint32_t i = 0; i < c; ++i) f(n(base + dir + 16 + 8 * i, 4), n(base + dir + 20 + 8 * i, 4) & 0x7fffffffu); };
        bool found[64] = {};
        each(0, [&](uint32_t type, uint32_t dir) { if (type == 10) each(dir, [&](uint32_t id, uint32_t) { if (id >= 101 && id <= 163) found[id - 101] = true; }); });
        return std::all_of(found, found + 63, [](bool x) { return x; });
    }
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
            theirs_.fg_flow = Settings::number(t, "flow_scale", 1.0f, 0.25f, 1.0f); theirs_.fg_performance = t["performance_mode"].rfind("true", 0) == 0; theirs_.fg_v4 = t["model"].find("3.1") == std::string::npos;
            override_ = t["override_present_mode"].rfind("true", 0) == 0;
            for (auto& [k, v] : t)   // pacing, GPU and whatever else it has: as they are
                if (k != "name" && k != "active_in" && k != "multiplier" && k != "flow_scale" && k != "performance_mode" && k != "override_present_mode" && k != "model" && k != "color_space" && k != "transfer_function") profile_ += k + " = " + v + "\n";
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
    bool started_ = false, active_ = false, imported_ = false, override_ = true, models_ = false, v4_ = false, asked_ = false;
    VkColorSpaceKHR signal_ = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    std::string problem_, dll_, global_, profile_ = "pacing_mode = \"vsync\"\n";
    Settings theirs_;
};
inline Lsfg& lsfg() { static Lsfg l; return l; }
}  // namespace amdnr
