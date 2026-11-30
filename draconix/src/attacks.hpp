// draconix: where an attack hits. The volumes are placed on the posed rig by the caller (pose.hpp); here are the tests of a point
// (a player's place) against them, and the numbers of the attacks. No game access. Blocks and degrees.
#pragma once
#include <cmath>

#include "tuning.hpp"

namespace dragon::attacks {

// The damage is a multiple of the dragon's damage stat (damage.hpp), which follows its level.
struct Tuning {
    float bite_radius = 3.6f;        // the sphere at the jaw
    float bite_damage = 0.75f;       // times the dragon's damage stat
    int bite_stun_ms = 600;
    float bite_knock = 9.0f;         // blocks a second, away along the dragon's facing
    float flame_length = 27.0f;      // the cone from the mouth
    float flame_half_angle = 16.0f;  // about 30 degrees wide
    float flame_back = 9.0f;         // the fire also burns this far back from the mouth toward the chest, along the ground
    float flame_back_radius = 3.5f;  // that close zone's half width
    float flame_back_below = 2.0f;   // the close zone reaches this far below the lower of the mouth and the body's centre, and a block above the higher
    float flame_damage = 0.12f;      // a tick
    float slam_radius = 11.0f;
    float slam_height = 4.0f;        // a player this far above or below the ground of the slam is missed
    float slam_damage = 1.75f;       // the falldown
    int slam_stun_ms = 800;
    float slam_knock = 14.0f;        // away from the centre, and half of it up
    float target_radius = 0.6f;      // a player's own half width, added to every volume

    // The same attacks of a body of `body_scale` blocks a voxel (the boss's numbers are for tuning.hpp's kBossScale):
    // every reach and speed grows with the body. The damage shares, the stun times, the cone's angle and the target's own width do not.
    Tuning at_scale(float body_scale) const {
        const float k = dragon::body_ratio(body_scale);
        Tuning t = *this;
        t.bite_radius *= k;
        t.bite_knock *= k;
        t.flame_length *= k;
        t.flame_back *= k;
        t.flame_back_radius *= k;
        t.flame_back_below *= k;
        t.slam_radius *= k;
        t.slam_height *= k;
        t.slam_knock *= k;
        return t;
    }
};

// How much of the fire is out at a time of the flame clip, 0 to 1, as the preview's clip switches it: on over 80 ms from `on_ms`,
// off over 100 ms from `off_ms`.
inline float flame_amount(float clip_ms, float on_ms, float off_ms) {
    if (clip_ms <= on_ms || clip_ms >= off_ms + 100.0f) return 0.0f;
    if (clip_ms < on_ms + 80.0f) return (clip_ms - on_ms) / 80.0f;
    if (clip_ms > off_ms) return 1.0f - (clip_ms - off_ms) / 100.0f;
    return 1.0f;
}

inline float len3(const float v[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

// A point within `radius` of `centre`.
inline bool in_sphere(const float centre[3], float radius, const float p[3]) {
    const float d[3] = {p[0] - centre[0], p[1] - centre[1], p[2] - centre[2]};
    return len3(d) <= radius;
}

// A point in the cone from `apex` along `dir` (any length), `length` long and `half_angle` degrees to each side. `slack` blocks
// are added round the cone (the target's own width).
inline bool in_cone(const float apex[3], const float dir[3], float length, float half_angle, float slack, const float p[3]) {
    const float dl = len3(dir);
    if (!(dl > 0.0f)) return false;
    const float d[3] = {p[0] - apex[0], p[1] - apex[1], p[2] - apex[2]};
    const float along = (d[0] * dir[0] + d[1] * dir[1] + d[2] * dir[2]) / dl;
    if (along < -slack || along > length + slack) return false;
    const float dist = len3(d);
    const float off = std::sqrt(std::fmax(0.0f, dist * dist - along * along));
    return off <= std::fmax(0.0f, along) * std::tan(half_angle * 0.017453292519943295f) + slack;
}

// The close zone of the fire, in the frame of the dragon (its feet at the origin): a flat capsule on the map from the mouth `back` blocks against the fire's
// heading, from the ground up to the mouth's height. The cone is a point at the mouth, so without it a target beside or under the jaw is not burned.
inline bool in_flame_back(const float apex[3], const float dir[3], float back, float radius, float slack, const float p[3], float below = 0.0f, float above = 0.0f) {
    const float hl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1]);
    if (!(hl > 0.0f)) return false;
    if (p[2] < std::fmin(apex[2], 0.0f) - below - slack || p[2] > std::fmax(apex[2], 0.0f) + above + slack) return false;
    const float hx = dir[0] / hl, hy = dir[1] / hl;
    const float dx = p[0] - apex[0], dy = p[1] - apex[1];
    const float along = std::fmin(0.0f, std::fmax(-back, dx * hx + dy * hy));
    const float ox = dx - hx * along, oy = dy - hy * along;
    return std::sqrt(ox * ox + oy * oy) <= radius + slack;
}

// What the fire burns: its cone and the close zone behind the mouth.
inline bool in_flame(const Tuning& t, const float apex[3], const float dir[3], const float p[3]) {
    return in_cone(apex, dir, t.flame_length, t.flame_half_angle, t.target_radius, p) ||
           in_flame_back(apex, dir, t.flame_back, t.flame_back_radius, t.target_radius, p, t.flame_back_below, 1.0f);
}

// The fire burns a target when the cone or the close zone meets its hitbox, not only its centre (a centre can sit above a level
// flame whose box the fire crosses). `centre` is the box's centre and `box` its full size, blocks from the same origin as `apex`; the box is axis-aligned. The box carries the target's
// width, so the volumes get no slack. The box is sampled on a grid about 0.6 blocks apart (at most 13 points a side, its faces and corners included): the cone is at least
// a block wide a little way from the mouth, so a miss between samples is a fire that only grazes the box's edge.
inline bool in_flame_box(const Tuning& t, const float apex[3], const float dir[3], const float centre[3], const float box[3]) {
    Tuning bare = t;
    bare.target_radius = 0.0f;
    int n[3];
    for (int i = 0; i < 3; ++i) {
        const int k = int(std::ceil(box[i] / 0.6f));
        n[i] = k < 1 ? 1 : (k > 12 ? 12 : k);
    }
    for (int a = 0; a <= n[0]; ++a)
        for (int b = 0; b <= n[1]; ++b)
            for (int c = 0; c <= n[2]; ++c) {
                const float p[3] = {centre[0] + box[0] * (float(a) / float(n[0]) - 0.5f), centre[1] + box[1] * (float(b) / float(n[1]) - 0.5f),
                                    centre[2] + box[2] * (float(c) / float(n[2]) - 0.5f)};
                if (in_flame(bare, apex, dir, p)) return true;
            }
    return false;
}

// The game's own rule for a stun (cube::World::hitCreature): a target is stunned only once its stun timer is below -3000, that is
// more than 3 s after the last stun ended (the timer counts down past 0 all the time; a fresh creature starts at -3000). While it is
// stunned or in that recovery the hit gives no stun at all; applyHit then also cuts the push to a tenth. The loader's creature_hit
// writes the mod's stun without that test, so the mod makes it: `stun_time` is cube::CreatureData.stun_time of the target.
constexpr int kStunRecoveryMs = 3000;
inline bool stunnable(int stun_time) { return stun_time < -kStunRecoveryMs; }
// `want` ms of stun for a target whose timer reads `stun_time`: `want` when the game would stun it, else 0.
inline int gated_stun(int want, int stun_time) { return stunnable(stun_time) ? want : 0; }

// A point within `radius` of `centre` on the ground and within `height` of its level (the slam's disc).
inline bool in_disc(const float centre[3], float radius, float height, const float p[3]) {
    const float dx = p[0] - centre[0], dy = p[1] - centre[1];
    return std::sqrt(dx * dx + dy * dy) <= radius && std::fabs(p[2] - centre[2]) <= height;
}

// The push of the slam: away from the centre at `speed`, half of it up. Straight up for a point on the centre.
inline void slam_push(const float centre[3], const float p[3], float speed, float out[3]) {
    const float dx = p[0] - centre[0], dy = p[1] - centre[1], d = std::sqrt(dx * dx + dy * dy);
    out[0] = d > 0.01f ? dx / d * speed : 0.0f;
    out[1] = d > 0.01f ? dy / d * speed : 0.0f;
    out[2] = 0.5f * speed;
}

}  // namespace dragon::attacks
