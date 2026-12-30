// known_games.hpp: where the depth and motion were found in games already played with game data on, so nobody has to wait for them to be learned
// again. Only a start: an image that is not there, or fails the probe's checks, is learned anew (probe.cpp). "none" is not listed, as nothing would check it.
#pragma once
#include <string>

namespace amdnr {
struct KnownGame { const char *game, *depth, *motion; };
inline constexpr KnownGame kKnownGames[] = {
    {"ACBlackFlag.exe", "D32FS8 0.669 u27 n1 near0", "RG16F 0.669 u1f n1 way0"},
    {"GoWEDay-Steam.exe", "R32F 0.670 u1f n1 near0", "RG16F 0.670 u1f n1 way0"},
    {"RDR.exe", "D32FS8 0.667 u27 n1 near1", "RG16F 0.667 u1f n1 way8"},
};
inline const KnownGame* known_game(const std::string& game) { for (const KnownGame& k : kKnownGames) if (game == k.game) return &k; return nullptr; }
}  // namespace amdnr
