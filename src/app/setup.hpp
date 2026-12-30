// Everlit from its AppImage: what is inside, where it goes in the home folder, whether it is there already, and how it leaves again. No window in here.
// The same places tools/install_layer.sh uses, so an install from source and one from the AppImage replace each other.
#pragma once
#include "gamefile.hpp"
#include <QCoreApplication>
#include <QSysInfo>
#include <sys/utsname.h>
#include <unistd.h>

namespace setup {
namespace fs = std::filesystem;
using amdnr::data_dir; using amdnr::env;
inline const char* const kDll = "2bc19bc09a7b89dd44f73e2ac0108fcc586e2154bdd0830f242f4f040e28789f";   // nvngx_dlssnr.dll 310.9.16
inline constexpr double kRoom = 3.0;   // GB, while the weights are made
inline std::string line_of(const fs::path& p) { std::ifstream f(p); std::string s; std::getline(f, s); return s; }

// What the AppImage carries; empty: this app was built from source and has nothing to install
inline fs::path payload() {
    const std::string e = env("EVERLIT_PAYLOAD"); std::error_code ec; const fs::path p = e.empty() ? fs::read_symlink("/proc/self/exe", ec).parent_path().parent_path() / "lib/everlit" : fs::path(e);
    return fs::exists(p / "VERSION", ec) ? p : fs::path();
}
inline fs::path home() { return env("HOME"); }
inline fs::path share() { const std::string x = env("XDG_DATA_HOME"); return x.empty() ? home() / ".local/share" : fs::path(x); }
inline fs::path layer() { return home() / ".local/lib/everlit/libVkLayer_everlit.so"; }
inline fs::path manifest() { return share() / "vulkan/implicit_layer.d/everlit.json"; }
inline fs::path weights() { return data_dir() / "weights/310.9.16"; }
inline fs::path own_app() { return data_dir() / "Everlit.AppImage"; }
inline std::string version() { return line_of(payload() / "VERSION"); }

struct Sum { std::string sum, name; };
inline std::vector<Sum> known() { std::vector<Sum> v; std::ifstream f(payload() / "kit/weights.sha256"); std::string s, n; while (f >> s >> n) v.push_back({s, n}); return v; }
inline bool weights_there() { const auto k = known(); std::error_code ec; for (const Sum& s : k) if (!fs::exists(weights() / s.name, ec)) return false; return !k.empty(); }
inline bool weights_right() { for (const Sum& s : known()) if (gamefile::sum(weights() / s.name) != s.sum) return false; return weights_there(); }   // reads 0.7 GB
inline bool kernels_right() { const fs::path k = "root/dlssnr-amd/kernels.id"; const std::string is = line_of(data_dir() / k); return !is.empty() && is == line_of(payload() / k); }
inline bool current() { std::error_code ec; return line_of(data_dir() / "version") == version() && fs::exists(layer(), ec) && fs::exists(manifest(), ec) && kernels_right() && weights_there(); }

// Programs that have the layer loaded right now, this user's
inline bool in_use() {
    std::error_code ec; const std::string self = std::to_string(getpid());
    for (fs::directory_iterator i("/proc", fs::directory_options::skip_permission_denied, ec), end; !ec && i != end; i.increment(ec)) {
        const std::string n = i->path().filename().string(); if (n.empty() || !isdigit(static_cast<unsigned char>(n[0])) || n == self) continue;
        std::ifstream f(i->path() / "maps"); std::string l; while (std::getline(f, l)) if (l.find("libVkLayer_everlit.so") != std::string::npos) return true;
    }
    return false;
}

// Every folder Steam keeps games in, then where the other launchers put theirs
inline std::vector<fs::path> game_folders() {
    std::vector<fs::path> v; std::error_code ec; const auto add = [&](const fs::path& p) { const fs::path c = fs::canonical(p, ec); if (!ec && fs::is_directory(c, ec) && std::find(v.begin(), v.end(), c) == v.end()) v.push_back(c); };
    for (const char* s : {".local/share/Steam", ".steam/steam", ".steam/root", ".var/app/com.valvesoftware.Steam/.local/share/Steam", ".var/app/com.valvesoftware.Steam/data/Steam", "snap/steam/common/.local/share/Steam"}) {
        add(home() / s / "steamapps/common"); std::ifstream f(home() / s / "steamapps/libraryfolders.vdf"); std::string l;
        while (std::getline(f, l)) { const size_t k = l.find("\"path\""); if (k == std::string::npos) continue; const size_t a = l.find('"', k + 6), b = l.rfind('"'); if (a != std::string::npos && b > a) add(fs::path(l.substr(a + 1, b - a - 1)) / "steamapps/common"); }
    }
    for (const char* s : {"Games", "Faugus", ".local/share/lutris", ".var/app/com.heroicgameslauncher.hgl"}) add(home() / s);
    return v;
}
struct Dll { fs::path right, other; };   // other: one of another version, when there is no right one
inline Dll find_dll() {
    Dll d; std::error_code ec;
    for (const fs::path& top : game_folders()) {
        int n = 0;
        for (fs::recursive_directory_iterator i(top, fs::directory_options::skip_permission_denied, ec), end; !ec && i != end && n < 400000; i.increment(ec), ++n) {
            if (i.depth() > 8) i.disable_recursion_pending();
            if (gamefile::lower(i->path().filename().string()) != "nvngx_dlssnr.dll") continue;
            if (gamefile::sum(i->path()) == kDll) { d.right = i->path(); return d; }
            d.other = i->path();
        }
    }
    return d;
}
inline bool steam_in_flatpak() { std::error_code ec; return fs::exists(home() / ".var/app/com.valvesoftware.Steam", ec) && !fs::exists(home() / ".local/share/Steam/steamapps", ec); }
inline double room() { std::error_code ec; fs::path p = data_dir(); while (!fs::exists(p, ec) && p.has_parent_path() && p != p.parent_path()) p = p.parent_path(); const auto s = fs::space(p, ec); return ec ? 1e9 : double(s.available) / 1e9; }

inline void put(const fs::path& from, const fs::path& to) {   // beside it, then over it: a running game keeps the one it has open
    fs::create_directories(to.parent_path()); const fs::path part = to.string() + ".new"; fs::remove(part); fs::copy_file(from, part); fs::rename(part, to);
}
// Shaders, layer, game data files, the app itself and its menu entry. "": done; else what went wrong
std::string scrub(std::string s);
inline std::string place() try {
    const fs::path in = payload(), d = data_dir(); std::error_code ec; fs::create_directories(d);
    if (in_use()) return "A game with Everlit is running. Close it and try again.";
    if (!kernels_right()) {
        const fs::path now = d / "root", next = d / "root.new", old = d / "root.old"; fs::remove_all(next); fs::remove_all(old);
        fs::copy(in / "root", next, fs::copy_options::recursive);
        for (const auto& f : fs::recursive_directory_iterator(next)) fs::permissions(f.path(), fs::perms::owner_write, fs::perm_options::add);   // the AppImage's files are read-only; the caches are written beside them
        fs::permissions(next, fs::perms::owner_write, fs::perm_options::add);
        if (fs::exists(now, ec)) {   // the caches stay: they make starts faster
            for (const auto& f : fs::recursive_directory_iterator(now)) if (const std::string n = f.path().filename().string(); n == "pipeline.cache" || f.path().parent_path().filename() == "pipeline-binaries")
                if (const fs::path to = next / f.path().lexically_relative(now); f.is_regular_file() && !fs::exists(to)) { fs::create_directories(to.parent_path()); fs::copy_file(f.path(), to); }
            fs::rename(now, old);
        }
        fs::rename(next, now); fs::remove_all(old);
    }
    for (const char* g : {"amd_fidelityfx.dll", "libxess.dll"}) put(in / "gamefile" / g, d / "gamefile" / g);
    put(in / "libVkLayer_everlit.so", layer());
    std::ifstream f(in / "everlit_layer.json"); std::string l, text; while (std::getline(f, l)) { if (l.find("\"library_path\"") != std::string::npos) l = "        \"library_path\": \"" + layer().string() + "\","; text += l + "\n"; }
    if (text.find(layer().string()) == std::string::npos || !amdnr::write_file(manifest(), text)) return "The layer's entry can't be written.";
    for (const fs::path& old : {share() / "vulkan/implicit_layer.d/amdnr.json", home() / ".local/lib/amdnr/libVkLayer_amdnr.so"}) fs::remove(old, ec);   // the project's first name: with both, every frame would be processed twice
    if (const std::string me = env("APPIMAGE"); !me.empty()) {
        if (!fs::equivalent(me, own_app(), ec)) { put(me, own_app()); fs::permissions(own_app(), fs::perms::owner_exec, fs::perm_options::add); }
        const fs::path bin = home() / ".local/bin/everlit"; fs::create_directories(bin.parent_path()); fs::remove(bin); fs::create_symlink(own_app(), bin);
        put(in / "everlit.svg", share() / "icons/hicolor/scalable/apps/everlit.svg");
        if (!amdnr::write_file(share() / "applications/everlit.desktop", "[Desktop Entry]\nType=Application\nName=Everlit\nComment=Neural lighting for games: on everywhere, and per game\nExec=\"" + own_app().string() + "\"\nIcon=everlit\nCategories=Game;Settings;\nStartupWMClass=everlit\n")) return "The menu entry can't be written.";
    }
    return amdnr::write_file(d / "version", version() + "\n") ? "" : "Your home folder can't be written to.";
} catch (const fs::filesystem_error& e) {
    return e.code() == std::errc::no_space_on_device ? "The disk is full." : "Couldn't write to " + scrub((e.path2().empty() ? e.path1() : e.path2()).string()) + ": " + e.code().message() + ".";   // of two paths the second is the one written to
}

// Takes everything out again, the games' own files back first. all: the settings and the weights too. "": done
inline std::string remove(bool all) try {
    if (in_use()) return "A game with Everlit is running. Close it and try again.";
    for (const auto& e : gamefile::all()) if (const std::string s = gamefile::remove(e.game); gamefile::of(gamefile::all(), e.game)) return e.game + ": " + s;
    const fs::path d = data_dir(); std::error_code ec;
    for (const fs::path& p : {manifest(), layer(), home() / ".local/bin/everlit", share() / "applications/everlit.desktop", share() / "icons/hicolor/scalable/apps/everlit.svg", own_app(), d / "version", d / "last-game.log"}) fs::remove(p);
    for (const char* p : {"root", "root.new", "root.old", "gamefile"}) fs::remove_all(d / p);
    if (all) { fs::remove_all(d / "weights"); fs::remove_all(amdnr::config_dir()); }
    fs::remove(layer().parent_path(), ec); if (fs::is_empty(d, ec) && !ec) fs::remove(d, ec);   // only when nothing else is in it
    return "";
} catch (const fs::filesystem_error& e) { return "Couldn't remove " + e.path1().string() + ": " + e.code().message() + "."; }

// What a stopped run left behind
inline void tidy() { std::error_code ec; if (fs::exists(weights(), ec)) for (const auto& f : fs::directory_iterator(weights(), ec)) if (f.path().filename().string().rfind(".making.", 0) == 0) fs::remove_all(f.path(), ec); }

inline std::string scrub(std::string s) {   // no user name, no paths under home
    const auto all = [&](const std::string& what, const std::string& with) { if (what.size() < 2) return; for (size_t i = 0; (i = s.find(what, i)) != std::string::npos; i += with.size()) s.replace(i, what.size(), with); };
    const std::string h = home().string(); all(h, "~"); all("/run/media/" + fs::path(h).filename().string(), "/run/media/user"); all("/home/" + fs::path(h).filename().string(), "~"); return s;
}
// gpu: what everlit-gpu check said
inline std::string report(const std::string& gpu, const std::string& screen, const std::string& error) {
    std::string t = "Everlit report\n\nEverlit: " + (payload().empty() ? std::string("built from source") : version()) + "\n" + gpu; utsname u{}; uname(&u);
    t += "system=" + QSysInfo::prettyProductName().toStdString() + ", Linux " + u.release + "\ndesktop=" + env("XDG_CURRENT_DESKTOP") + ", " + env("XDG_SESSION_TYPE") + "\nscreen=" + screen + "\n";
    const amdnr::Toml c = amdnr::read_toml(amdnr::config_dir() / "config.toml"); t += "\nFor every game\n"; for (const auto& [k, v] : c) t += k + " = " + v + "\n";
    std::error_code ec; fs::path last; for (const auto& f : fs::directory_iterator(amdnr::config_dir() / "games", ec)) if (f.path().extension() == ".toml" && (last.empty() || fs::last_write_time(f.path(), ec) > fs::last_write_time(last, ec))) last = f.path();
    if (!last.empty()) { t += "\nThe last game: " + last.stem().string() + "\n"; for (const auto& [k, v] : amdnr::read_toml(last)) if (k != "game_folder") t += k + " = " + v + "\n"; }
    if (std::ifstream f(data_dir() / "last-game.log"); f) { t += "\nIts log\n"; std::string l; for (int n = 0; n < 400 && std::getline(f, l); ++n) t += l + "\n"; }
    if (!error.empty()) t += "\nLast error\n" + error + "\n";
    return scrub(t);
}
}  // namespace setup
