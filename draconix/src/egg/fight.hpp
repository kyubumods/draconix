// draconix: how the pet dragon fights. No game access: which attack to start against the target the game's
// combat AI names (creature_combat_target), where to walk when none fits, the moments of the clips (the bite's snap, a tick of the fire) and the
// damage shares, so they can be tested alone. The boss's own brain (brain.hpp) is not reused: it is built around players and a leap; the pet needs
// only bite and flame. The reaches are the boss's times the body's ratio (attacks.hpp at_scale).
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

#include "../move.hpp"
#include "pet.hpp"

namespace dragon::pet {

struct FightParams {
    float range = 200.0f;        // a target further than this from the pet is not fought (the game's own sight limit, cube::World::inRange 200; a vanilla pet runs to whatever its owner hit, however far)
    float bite_cd_s = 1.2f;
    float flame_cd_s = 6.0f;
    int flame_level = 30;        // the flame from this level
    float bite_reach = 1.13f;    // blocks from the body's centre to the jaws at the snap (the boss's 9 x the ratio; main.cpp measures it on the rig)
    float bite_slack = 0.75f;    // it bites a target this much further than the reach; main.cpp sets it from the bite's hit radius (bite_slack_at)
    float bite_rate = 1.0f;      // how fast the bite's clip and its cooldown run; main.cpp sets it from the body's size (bite_rate_at)
    float bite_angle = 55.0f;    // the boss's: it bites a target this near straight ahead
    float flame_min = 0.6f;      // the flame's band, blocks from the body's centre (main.cpp scales the boss's)
    float flame_max = 2.4f;
    float flame_angle = 45.0f;   // the boss's
    float bite_turn = 180.0f;    // degrees a second it turns to its target up to the snap (a small dragon turns quicker than the boss's 80)
    float flame_turn = 60.0f;    // ... and while the fire is on (the boss's 30)
    float approach_stop = 0.6f;  // its walking goal is this far inside the distance a bite starts at, on the line to the target (the mover stops within 0.5 of the goal)
    float give_up_s = 20.0f;     // this long walking at a target it cannot reach and it goes back to its owner (the game's pursuit limit, CombatBehavior 20 s) ...
    float pause_s = 3.0f;        // ... for this long (the game's target delay after giving up, 3 s)
    float attack_speed = 7.0f;   // an attack starts at a walk (6 blocks a second) and not at a gallop: it stops dead at the start, and a gallop still brakes toward its goal
};

struct Cooldowns {
    float bite = 0.0f, flame = 0.0f;
    void tick(float dt) {
        bite = bite > dt ? bite - dt : 0.0f;
        flame = flame > dt ? flame - dt : 0.0f;
    }
};

enum class Do : uint8_t {
    Follow,     // no target, or too far: the follow rule (pet.hpp)
    Approach,   // walk to (gx, gy)
    Face,       // in reach with the bite cooling or off the line: turn to it and stand
    Bite,
    Flame,
};

struct Choice {
    Do what = Do::Follow;
    float gx = 0, gy = 0;   // Approach: the goal, Face: the point to turn to
};

// The pick: the pet at (px, py) facing `yaw` (degrees, the creature's: it faces (-sin, cos)) and its target at (tx, ty), all blocks in one frame. A level-30
// pet with the fire ready breathes it at a target inside the flame's band, in front of it, even in the bite's reach; otherwise a target in the bite's reach
// is bitten (turned to first when it is off the line); anything else is walked to. `speed` is the pet's speed now: an attack starts only once it has slowed from a gallop to a walk.
inline Choice choose(const FightParams& p, const Cooldowns& cd, int level, float px, float py, float yaw, float speed, float tx, float ty) {
    Choice c;
    const float dx = tx - px, dy = ty - py, d = std::sqrt(dx * dx + dy * dy);
    if (d > p.range) return c;
    const float off = std::fabs(wrap180(yaw_to(dx, dy) - yaw));   // degrees off straight ahead
    const bool slow = std::fabs(speed) <= p.attack_speed;
    c.gx = tx;
    c.gy = ty;
    if (level >= p.flame_level && cd.flame <= 0.0f && d >= p.flame_min && d <= p.flame_max && off <= p.flame_angle && slow) {   // up close too: the fire comes before the bite
        c.what = Do::Flame;
        return c;
    }
    if (d <= p.bite_reach + p.bite_slack) {   // inside the reach: bite, or face it and stand
        c.what = cd.bite <= 0.0f && off <= p.bite_angle && slow ? Do::Bite : Do::Face;
        return c;
    }
    c.what = Do::Approach;   // the goal: just inside the distance a bite starts at, on the line to the target
    const float k = d > 1.0e-3f ? (d - (p.bite_reach + p.bite_slack - p.approach_stop)) / d : 0.0f;
    c.gx = px + dx * k;
    c.gy = py + dy * k;
    return c;
}

// The moments of the clips' times (the times of the baked clips' markers: the boss's brain::Params).
struct Clips {
    float bite_ms = 1700.0f, bite_hit_ms = 700.0f;
    float flame_ms = 6200.0f, flame_on_ms = 1550.0f, flame_off_ms = 4750.0f, flame_tick_s = 0.25f;
};

enum class Kind : uint8_t { None, Bite, Flame };

struct Attack {
    Kind kind = Kind::None;
    float ms = 0.0f;          // the clip's time
    float tick_left = 0.0f;   // flame: seconds to the next tick
    bool hit = false;         // bite: the snap has come
};

struct Moment {
    bool bite_hit = false;     // the jaws snap now: one hit on what they touch
    bool flame_tick = false;   // a tick of the fire: a hit on what the cone touches
    bool flame_on = false;     // the fire is out
    bool turning = false;      // it still turns to its target (before the snap, while the fire is on or coming)
    bool done = false;         // the clip ended
};

inline void start(Attack& a, Kind k) {
    a = Attack{};
    a.kind = k;
}

// One tick of `dt` seconds of the attack's clip. A bite runs at `bite_rate`; the flame at its own rate.
inline Moment advance(Attack& a, float dt, const Clips& c, float bite_rate = 1.0f) {
    Moment o;
    if (a.kind == Kind::None) return o;
    const float before = a.ms;
    a.ms += dt * 1000.0f * (a.kind == Kind::Bite ? bite_rate : 1.0f);
    if (a.kind == Kind::Bite) {
        if (!a.hit && before < c.bite_hit_ms && a.ms >= c.bite_hit_ms) {
            a.hit = true;
            o.bite_hit = true;
        }
        o.turning = !a.hit;
        o.done = a.ms >= c.bite_ms;
    } else {
        o.flame_on = a.ms >= c.flame_on_ms && a.ms < c.flame_off_ms;
        if (o.flame_on) {
            a.tick_left -= dt;
            if (a.tick_left <= 0.0f) {
                a.tick_left += c.flame_tick_s;
                o.flame_tick = true;
            }
        }
        o.turning = a.ms < c.flame_off_ms;
        o.done = a.ms >= c.flame_ms;
    }
    if (o.done) a.kind = Kind::None;
    return o;
}

// The cooldown an attack starts when its clip ends: the bite's and the flame's. It runs from the end, as the boss's does: the flame's clip (6.2 s) is longer
// than its cooldown (6 s), so from the start the fire would never rest.
inline void cool(Cooldowns& cd, Kind k, const FightParams& p) {
    if (k == Kind::Bite) cd.bite = p.bite_cd_s / p.bite_rate;
    else if (k == Kind::Flame) cd.flame = p.flame_cd_s;
}

// Turns `yaw` toward `want` by at most `rate` degrees a second.
inline float turn_to(float yaw, float want, float rate, float dt) {
    const float d = wrap180(want - yaw), m = rate * dt;
    return wrap180(yaw + (d > m ? m : (d < -m ? -m : d)));
}

// A small dragon would have to get very close to bite, and miss: scaled down with the body, the bite's volume reaches less than the
// distance a bite starts at. The target does not shrink with the pet, so its half width stays whole, and the smaller the dragon the more
// it reaches and the quicker it bites. Lengths: 3 blocks at level 1, 13 at level 100.
constexpr float kSmallLength = 3.0f, kFullLength = 13.0f, kVoxelsLong = 190.0f;
constexpr float kTargetHalf = 0.6f;       // a target's half width, blocks (attacks.hpp's, unscaled)
constexpr float kBiteExtra = 2.0f;        // blocks added to the bite's radius at the smallest size, none at the largest
constexpr float kBiteRateSmall = 2.0f;    // the bite's clip and cooldown run this much faster at the smallest size, at rate 1 at the largest
constexpr float kBiteMargin = 1.0f;       // a bite starts this far inside its hit radius: the target moves during the wind-up (with less, a moving target leaves the sphere)

// 1 for a dragon of the smallest size, 0 for the largest.
inline float smallness(float scale) {
    const float t = (kFullLength - scale * kVoxelsLong) / (kFullLength - kSmallLength);
    return t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
}
inline float bite_rate_at(float scale) { return 1.0f + (kBiteRateSmall - 1.0f) * smallness(scale); }
// The radius of the bite's sphere at the jaw: `jaw_radius` is the boss's at this scale (attacks.hpp).
inline float bite_hit_radius(float jaw_radius, float scale) { return jaw_radius + kTargetHalf + kBiteExtra * smallness(scale); }
inline float bite_slack_at(float hit_radius) { return hit_radius > kBiteMargin ? hit_radius - kBiteMargin : 0.0f; }
// The bite touches a target when its sphere at the jaw meets the target's hitbox, not only its centre (a big target's centre can sit blocks above the jaw while the
// jaw is in its body). `centre` is the box's centre and `box` its full size, both blocks from the same origin as `jaw`; the box is axis-aligned,
// the horizontal sides taken as the larger of the two so a turning target cannot slip out. `radius` is the sphere without the target's width (the box has it).
inline float bite_box_distance(const float jaw[3], const float centre[3], const float box[3]) {
    const float side = box[0] > box[1] ? box[0] : box[1];
    const float half[3] = {side * 0.5f, side * 0.5f, box[2] * 0.5f};
    float sq = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const float d = std::fabs(jaw[i] - centre[i]) - half[i];
        if (d > 0.0f) sq += d * d;
    }
    return std::sqrt(sq);
}
inline bool bite_touches(const float jaw[3], float radius, const float centre[3], const float box[3]) { return bite_box_distance(jaw, centre, box) <= radius; }

// The damage of a hit is the pet's own damage stat (creature_damage) times the attack's share.
constexpr float kDamageMultiplier = 2.0f;
constexpr float kBiteShare = 1.0f;
constexpr float kFlameTickShare = 0.25f;  // a tick of the boss's cadence (0.25 s) is a quarter, so a second of fire is one bite
constexpr int kBiteStunMs = 0;            // the pet's bite never stuns; the loader sets a hit's stun to exactly this, so the game's own roll never runs
constexpr float kBiteLiftShare = 0.33f;   // the push's lift, of the bite's push along its facing (the boss's 3 of 9)
constexpr float kSoundPitch = 1.0f;       // the pet uses the boss's own unpitched chomp and flame
constexpr float kSoundVolume = 1.0f;
constexpr float kQuietShare = 0.5f;       // the pet's wing flaps and the bite's woosh are half as loud (the boss keeps its own)

// The share of a pet cue's volume by its file: the wing flaps (db_flap1, db_flap2, db_climb) and the bite's woosh (db_lunge) are quieter.
inline float cue_share(const char* file) {
    const char* quiet[] = {"db_flap1.wav", "db_flap2.wav", "db_climb.wav", "db_lunge.wav"};
    for (const char* q : quiet)
        if (std::strcmp(file, q) == 0) return kQuietShare;
    return 1.0f;
}

}  // namespace dragon::pet
