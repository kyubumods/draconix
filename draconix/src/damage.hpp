// draconix: the dragon's own damage stat, by its level. Its attacks are multiples of it (attacks.hpp, slam_circle.hpp), not shares
// of its health, which a world difficulty can already raise before it raises the damage dealt. No game access.
//
//
// The anchors are set against armor that blocks more at higher levels, so the stat grows faster than health does.
#pragma once
#include <cmath>

namespace dragon::damage {

struct Anchor {
    int level;    // Ascent's 1 to 100
    float stat;
};
constexpr Anchor kStat[] = {{1, 42.0f}, {10, 58.0f}, {30, 104.0f}, {50, 192.0f}, {70, 383.0f}, {100, 1210.0f}};

// A creature's level on the 1 to 100 scale: Ascent's own, or the vanilla level's power, 100 f + 1 with f = (L - 1) / (L + 19).
inline float level_of_100(int level, bool ascent) {
    if (level < 1) level = 1;
    const float n = ascent ? float(level) : 1.0f + 100.0f * float(level - 1) / float(level + 19);
    return n > 100.0f ? 100.0f : n;
}

// The damage stat at a level: between two anchors it grows by the same factor each level.
inline float stat(int level, bool ascent) {
    const float n = level_of_100(level, ascent);
    const int last = int(sizeof kStat / sizeof kStat[0]) - 1;
    for (int i = 0; i < last; ++i) {
        const Anchor &a = kStat[i], &b = kStat[i + 1];
        if (n <= float(b.level)) {
            const float t = (n - float(a.level)) / float(b.level - a.level);
            return a.stat * std::pow(b.stat / a.stat, t);
        }
    }
    return kStat[last].stat;
}

}  // namespace dragon::damage
