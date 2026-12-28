// The game data file in a game's folder: finds what it can stand in for, puts it there with the game's own kept beside it, and takes it away
// again. What was placed is written down with its checksums in ~/.local/share/everlit/installed.toml, before the folder is touched.
#pragma once
#include <QCryptographicHash>
#include <QFile>
#include <algorithm>
#include <array>
#include <ctime>
#include "../layer/profile.hpp"

namespace gamefile {
namespace fs = std::filesystem;
inline std::string lower(std::string s) { for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; }
inline std::string sum(const fs::path& p) { QFile f(QString::fromStdString(p.string())); QCryptographicHash h(QCryptographicHash::Sha256); return f.open(QIODevice::ReadOnly) && h.addData(&f) ? h.result().toHex().toStdString() : std::string(); }

struct Kind { const char* name; const char* ours; };
inline constexpr std::array<Kind, 3> kKinds = {{{"amd_fidelityfx_loader_dx12.dll", "amd_fidelityfx.dll"}, {"amd_fidelityfx_dx12.dll", "amd_fidelityfx.dll"}, {"libxess.dll", "libxess.dll"}}};   // the first that is there
inline fs::path source(const Kind& k) { return amdnr::data_dir() / "gamefile" / k.ours; }
inline fs::path kept_as(const fs::path& p) { return p.parent_path() / (p.stem().string() + ".everlit-original.dll"); }

// The names a 64-bit Windows library gives out; empty: not one, or none
inline std::vector<std::string> exports(const fs::path& p) {
    std::ifstream f(p, std::ios::binary); std::vector<char> b(std::istreambuf_iterator<char>(f), {}); std::vector<std::string> out;
    const auto at = [&](size_t o, size_t n) -> uint32_t { uint32_t v = 0; if (o + n > b.size()) return 0; std::memcpy(&v, b.data() + o, n); return v; };
    const size_t pe = at(0x3c, 4); if (at(0, 2) != 0x5a4d || !pe || at(pe, 4) != 0x4550 || at(pe + 4, 2) != 0x8664) return out;
    const uint32_t sections = at(pe + 6, 2), table = uint32_t(pe) + 24 + at(pe + 20, 2);
    const auto file = [&](uint32_t rva) -> size_t { for (uint32_t i = 0; i < sections; ++i) { const size_t s = table + 40 * size_t(i); const uint32_t va = at(s + 12, 4), size = std::max(at(s + 8, 4), at(s + 16, 4)); if (rva >= va && rva < va + size) return size_t(rva) - va + at(s + 20, 4); } return b.size(); };
    const uint32_t rva = at(pe + 24 + 112, 4); if (!rva) return out;
    const size_t e = file(rva), names = file(at(e + 32, 4)); const uint32_t n = std::min(at(e + 24, 4), 4096u);
    for (uint32_t i = 0; i < n; ++i) { const size_t s = file(at(names + 4 * size_t(i), 4)); if (s < b.size()) out.emplace_back(b.data() + s, strnlen(b.data() + s, b.size() - s)); }
    std::sort(out.begin(), out.end()); return out;
}

// The game's whole folder, from its program's: a Steam game's own, and an Unreal game's above <project>/Binaries/Win64
inline fs::path whole(const fs::path& folder) {
    for (fs::path p = folder; p.has_relative_path(); p = p.parent_path()) if (lower(p.parent_path().filename().string()) == "common" && lower(p.parent_path().parent_path().filename().string()) == "steamapps") return p;
    if (lower(folder.parent_path().filename().string()) == "binaries") return folder.parent_path().parent_path().parent_path();
    return folder;
}
struct Seen { fs::path file; Kind kind{}; bool guarded = false; };
inline Seen look(const fs::path& folder) {
    Seen s; std::error_code ec; if (folder.empty() || !fs::is_directory(folder, ec)) return s;
    int n = 0; std::vector<fs::path> found;
    for (fs::recursive_directory_iterator i(whole(folder), fs::directory_options::skip_permission_denied, ec), end; !ec && i != end && n < 60000; i.increment(ec), ++n) {
        if (i.depth() > 9) i.disable_recursion_pending();
        const std::string f = lower(i->path().filename().string());
        for (const char* g : {"easyanticheat", "easy anti", "battleye", "beclient", "beservice", "eaanticheat", "anticheat", "start_protected_game", "gameguard", "xigncode", "equ8", "punkbuster", "vanguard"}) s.guarded |= f.find(g) != std::string::npos;
        for (const Kind& k : kKinds) if (f == k.name) found.push_back(i->path());
    }
    for (const Kind& k : kKinds) for (const bool beside : {true, false}) for (const fs::path& p : found) if (s.file.empty() && lower(p.filename().string()) == k.name && (p.parent_path() == folder) == beside) { s.file = p; s.kind = k; }
    return s;
}

struct Entry { std::string game, path, original, ours, day; };
inline fs::path record() { return amdnr::data_dir() / "installed.toml"; }
inline std::vector<Entry> all() {
    std::vector<Entry> v; std::ifstream f(record()); std::string line;
    while (std::getline(f, line)) {
        if (line == "[[file]]") { v.emplace_back(); continue; }
        const size_t eq = line.find(" = \""); if (v.empty() || eq == std::string::npos || line.back() != '"') continue;
        const std::string k = line.substr(0, eq), t = line.substr(eq + 4, line.size() - eq - 5); Entry& e = v.back();
        (k == "game" ? e.game : k == "path" ? e.path : k == "original" ? e.original : k == "ours" ? e.ours : e.day) = t;
    }
    std::erase_if(v, [](const Entry& e) { return e.game.empty() || e.path.empty(); }); return v;
}
inline bool write(const std::vector<Entry>& v) {
    std::error_code ec; if (v.empty()) { fs::remove(record(), ec); return !ec; }
    std::string t = "# Files Everlit has placed in games' folders. The game's own is beside each, as <name>.everlit-original.dll\n";
    for (const Entry& e : v) t += "\n[[file]]\ngame = \"" + e.game + "\"\npath = \"" + e.path + "\"\noriginal = \"" + e.original + "\"\nours = \"" + e.ours + "\"\nday = \"" + e.day + "\"\n";
    return amdnr::write_file(record(), t);
}
inline const Entry* of(const std::vector<Entry>& v, const std::string& game) { for (const Entry& e : v) if (e.game == game) return &e; return nullptr; }
inline bool placed(const std::string& game) { const auto v = all(); const Entry* e = of(v, game); return e && sum(e->path) == e->ours; }

// Both give what to tell the player, "" for nothing to say
inline std::string remove(const std::string& game) {
    auto v = all(); const Entry* const f = of(v, game); if (!f) return "";
    const Entry e = *f; const fs::path p = e.path, kept = kept_as(p); std::error_code ec; std::string say;
    const std::string now = sum(p), old = sum(kept);
    if (now == e.ours) {
        if (old != e.original) return "The game's own file is missing or changed. Let the launcher check the game's files, then switch this off.";
        fs::rename(kept, p, ec); if (ec) return "The game's folder can't be written to.";
    } else {   // the game has its own back, by an update or a check of its files
        if (old == e.original) { fs::remove(kept, ec); if (ec) return "The game's folder can't be written to."; }
        if (now != e.original) say = "The game has replaced the file since. It stays as it is.";
    }
    std::erase_if(v, [&](const Entry& x) { return x.game == game; });
    return write(v) ? say : "The record can't be written.";
}
inline std::string place(const std::string& game, const Seen& s) {
    const fs::path from = source(s.kind), kept = kept_as(s.file), part = s.file.string() + ".everlit-new"; std::error_code ec;
    if (s.guarded) return "Not available: this game uses anti-cheat.";
    if (s.file.string().find_first_of("\"\n") != std::string::npos) return "This folder's name can't be written down.";
    if (const std::string left = remove(game); !of(all(), game)) {} else return left;   // from before the game replaced it
    for (const Entry& e : all()) if (e.path == s.file.string()) return "Another program of this game has it already.";
    if (fs::exists(kept, ec)) return "There is a kept file already, of an earlier time: " + kept.filename().string();
    const auto theirs = exports(s.file), mine = exports(from);
    if (theirs.empty() || !std::includes(mine.begin(), mine.end(), theirs.begin(), theirs.end())) return "This game's file is of a version that isn't known.";
    Entry e{game, s.file.string(), sum(s.file), sum(from), ""}; if (e.original.empty() || e.ours.empty()) return "The file can't be read.";
    const std::time_t t = std::time(nullptr); std::tm tm{}; localtime_r(&t, &tm); char day[16]; std::strftime(day, sizeof day, "%Y-%m-%d", &tm); e.day = day;
    fs::copy_file(from, part, fs::copy_options::overwrite_existing, ec); if (ec || sum(part) != e.ours) { fs::remove(part, ec); return "The game's folder can't be written to."; }
    auto v = all(); v.push_back(e); if (!write(v)) { fs::remove(part, ec); return "The record can't be written."; }
    fs::rename(s.file, kept, ec); if (!ec) { fs::rename(part, s.file, ec); if (ec) { std::error_code back; fs::rename(kept, s.file, back); } }
    if (ec) { fs::remove(part, ec); v.pop_back(); write(v); return "The game's folder can't be written to."; }
    return "";
}
}  // namespace gamefile
