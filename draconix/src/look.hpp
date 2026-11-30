// draconix: the dragon looks at a point. The yaw and pitch from its head to the point, in the body's frame,
// are limited, eased with a critically damped spring (momentum, no snaps) and split over chest_front, neck1, neck2 and head. The
// result is added to the playing clip as body offsets, so a walk clip's own head reach and the look add up. No game access.
//
// The rig's joints (dragon.rig.toml): yaw (rot_z, left +) of chest_front is root.pos.y, of neck1, neck2 and head head.pos.x, .y and
// .z; pitch (rot_x, up +) of chest_front is root.pos.x, of neck1, neck2 and head body.rot.x, .y and .z.
#pragma once
#include <cmath>
#include <cstring>

namespace dragon::look {

struct Params {
    float split[4] = {0.15f, 0.25f, 0.30f, 0.30f};   // chest_front, neck1, neck2, head
    float yaw_max = 110.0f;                          // degrees each way, all four together
    float pitch_down = -40.0f, pitch_up = 50.0f;
    float keep_side = 150.0f;                        // a point further round than this keeps the head on the side it is on
    float omega = 5.0f;                              // the spring's rate, 1/s: most of a turn in about 0.6 s
    float weight_ease = 3.0f;                        // the look's weight moves this much a second between clips
    float range = 80.0f;                             // blocks: no look at a point further than this
    float fire_down = -65.0f, fire_up = 4.0f;        // the fire's own pitch from level: it never goes up into the sky
};

// A critically damped spring, stepped exactly: no overshoot, stable at any dt.
struct Spring {
    float x = 0.0f, v = 0.0f;
    void step(float target, float omega, float dt) {
        const float d = x - target, n = (v + omega * d) * dt, e = std::exp(-omega * dt);
        x = target + (d + n) * e;
        v = (v - omega * n) * e;
    }
};

struct State {
    Spring yaw, pitch;
    float weight = 0.0f;
};

// How much of the look a clip takes: none asleep, most in the bite (the neck carries the jaws to a target off the line, on top of
// the clip's own lunge), all in the flame (the fire follows the target), the idle and the walk clips.
inline float clip_weight(const char* clip) {
    if (std::strncmp(clip, "sleep", 5) == 0) return 0.0f;
    if (std::strcmp(clip, "bite") == 0) return 0.85f;
    if (std::strncmp(clip, "leap", 4) == 0) return 0.5f;
    return 1.0f;
}

// The yaw (left +) and pitch (up +) wanted, in degrees, for a head at `head` on a body facing `body_yaw` (a creature faces
// (-sin yaw, cos yaw)) to look at `target` (all blocks). `now_yaw` is the look's yaw now: a point almost straight behind does not
// throw the head from one side to the other.
inline void aim(const double head[3], float body_yaw, const double target[3], float now_yaw, const Params& p, float& yaw, float& pitch) {
    const double dx = target[0] - head[0], dy = target[1] - head[1], dz = target[2] - head[2];
    const double flat = std::sqrt(dx * dx + dy * dy);
    float y = float(std::atan2(-dx, dy) * 57.29577951308232) - body_yaw;
    while (y > 180.0f) y -= 360.0f;
    while (y <= -180.0f) y += 360.0f;
    if (std::fabs(y) > p.keep_side && now_yaw * y < 0.0f && std::fabs(now_yaw) > 0.5f * p.yaw_max) y = now_yaw > 0.0f ? p.yaw_max : -p.yaw_max;
    yaw = y > p.yaw_max ? p.yaw_max : (y < -p.yaw_max ? -p.yaw_max : y);
    const float pt = float(std::atan2(dz, flat > 1e-6 ? flat : 1e-6) * 57.29577951308232);
    pitch = pt > p.pitch_up ? p.pitch_up : (pt < p.pitch_down ? p.pitch_down : pt);
}

// The pitch from level the fire is wanted at for a target `dz` blocks above the mouth and `flat` blocks from it on the
// ground, when the fire reaches `reach` blocks. The fire comes down on the ground at the target; for a target past its reach it
// comes down at the end of its reach, toward the target (aimed straight at a far target it would go over everything, up into the
// air); it never points above fire_up.
inline float fire_pitch(float dz, float flat, float reach, const Params& p) {
    const float f = flat < 1.0f ? 1.0f : (flat > reach ? reach : flat);
    const float fire = std::atan2(dz, f) * 57.29577951308232f;
    return fire > p.fire_up ? p.fire_up : (fire < p.fire_down ? p.fire_down : fire);
}

// Does a companion with no enemy look at its owner? It starts within 4 blocks, the distance its follow stops at, and stops past 5,
// so an owner standing at the edge does not make the head turn back and forth. `extra` is what its size adds to the follow
// distance (growth.hpp), so a big dragon standing at its own stopping distance still looks at its owner.
constexpr float kOwnerNear = 4.0f, kOwnerFar = 5.0f;
inline bool owner_near(bool was, float flat, float dz, float extra = 0.0f) {
    const float limit = was ? kOwnerFar : kOwnerNear;
    return flat <= limit + extra && std::fabs(dz) <= limit;
}

// The three body offsets of a look (KyubuApi parts and channels: root 0, body 1, head 2; pos 0, rot 1).
struct Offsets {
    float root_pos[3];   // part 0, channel 0
    float head_pos[3];   // part 2, channel 0
    float body_rot[3];   // part 1, channel 1
};

inline Offsets split(float yaw, float pitch, const Params& p) {
    Offsets o;
    o.root_pos[0] = pitch * p.split[0];
    o.root_pos[1] = yaw * p.split[0];
    o.root_pos[2] = 0.0f;
    for (int i = 0; i < 3; ++i) {
        o.head_pos[i] = yaw * p.split[i + 1];
        o.body_rot[i] = pitch * p.split[i + 1];
    }
    return o;
}

// One frame: the spring toward the wanted angles (toward straight ahead with no target), the weight toward the clip's.
inline Offsets frame(State& s, bool has_target, float want_yaw, float want_pitch, float clip_w, float dt, const Params& p) {
    s.yaw.step(has_target ? want_yaw : 0.0f, p.omega, dt);
    s.pitch.step(has_target ? want_pitch : 0.0f, p.omega, dt);
    const float step = p.weight_ease * dt;
    s.weight = s.weight < clip_w ? std::fmin(clip_w, s.weight + step) : std::fmax(clip_w, s.weight - step);
    return split(s.yaw.x, s.pitch.x, p);
}

}  // namespace dragon::look
