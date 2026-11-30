// draconix: how the pet dragon grows with its level. No game access: the tier, the length and the body's scale of a
// level, the hit box of a size, so they can be tested alone. The size steps up every 10 levels; the level is the pet creature's (the game's, from its
// item, never above its owner's) and the server side and the clients both read it, so they agree on the size without a message.
#pragma once
#include <cstdint>

#include "fight.hpp"

namespace dragon::pet {

constexpr int kTierLevels = 10;        // the size steps up every this many levels
constexpr int kMaxLevel = 100;         // the last level that grows it
constexpr float kGrowPerTier = 1.0f;   // blocks of length a tier: 3 at level 1, 8 at 50, 13 at 100
constexpr float kBoxWidth = 1.2f;      // the hit box's width and depth at the smallest size; it grows with the length

constexpr int kDetailLevel = 80;       // from this level the pet wears the boss's full-detail body in place of the half-detail pet body

// True from level 80: the same rig and size, the voxels twice as fine.
inline bool detailed(int level) { return level >= kDetailLevel; }

// 0 for levels 1 to 9, 10 for level 100 and above.
inline int tier_of(int level) {
    const int l = level < 1 ? 1 : (level > kMaxLevel ? kMaxLevel : level);
    return l / kTierLevels;
}

// Blocks, nose to tail.
inline float length_at(int level) { return kSmallLength + float(tier_of(level)) * kGrowPerTier; }

// The body's blocks a voxel: `base` (tuning.pet_scale, the 3 block body) times length / 3.
inline float scale_at(int level, float base) { return base * length_at(level) / kSmallLength; }

// Blocks added to every follow distance (stop, set off, gallop) so a grown dragon keeps room between its nose and its owner.
// It stops 3 blocks away at level 1, 5 at level 50 and 8 at level 100, in steps with its size between them.
constexpr float kFollowExtraMid = 2.0f, kFollowExtraMax = 5.0f;   // added at level 50 and at level 100, to the 3 blocks of kGoalShort
inline float follow_extra(int level) {
    const float mid = length_at(50), top = length_at(kMaxLevel), len = length_at(level);
    if (len <= mid) return (len - kSmallLength) / (mid - kSmallLength) * kFollowExtraMid;
    return kFollowExtraMid + (len - mid) / (top - mid) * (kFollowExtraMax - kFollowExtraMid);
}

// The hit box's width and depth: the smallest size's times the growth of the length.
inline float box_width_at(int level) { return kBoxWidth * length_at(level) / kSmallLength; }

}  // namespace dragon::pet
