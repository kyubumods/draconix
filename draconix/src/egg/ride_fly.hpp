// draconix: the ridden dragon's flight. No game access: one step takes what the player presses and the state of the rider,
// and gives the velocity, the stamina and the clip.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "../brain.hpp"

namespace dragon::pet {

constexpr const char* kRideChannel = "draconix:ride";   // client -> server: RideClipMsg, the clip the rider's flight calls for
constexpr float kFlyRunSpeed = 12.0f;     // the rider's run speed, blocks a second: the game's 6, doubled by fast movement
constexpr float kFlyWalkForce = 80.0f;    // the game's push for one movement key (moveCharacter): a push divided by this is the key's share
constexpr float kFlyLiftS = 0.3f;         // a take-off climbs this long, so a tap of Space leaves the ground and the ground is not a landing yet
constexpr float kLandClipS = 2.32f;       // the `land` clip

// The ridden flight's numbers.
struct RideFlyTuning {
    float takeoff_min = 0.25f;   // the stamina a take-off needs
    float fly_mult = 1.2f;       // forward speed, times the run speed and the riding boost
    float side_mult = 0.7f;      // side speed, times the forward speed
    float climb_speed = 6.0f;    // blocks a second, times the riding boost
    float dive_speed = 10.0f;    // blocks a second
    float ease_s = 0.4f;         // the velocity eases to its target over about this
    float drain_s = 40.0f;       // seconds of flight from a full bar
    float climb_drain = 2.0f;    // climbing spends this many times as fast
    float fall_gravity = 30.0f;  // blocks a second per second with an empty bar, the game's gravity
};

enum class RideFlyPhase : uint8_t { Ground = 0, Air = 1, Fall = 2 };

struct RideFlight {
    RideFlyPhase phase = RideFlyPhase::Ground;
    float air_s = 0.0f;       // seconds since the take-off
    float v[3] = {0.0f, 0.0f, 0.0f};
    float stamina = 0.0f;     // held here in the air: the game's step refills the bar even there
    float land_s = 0.0f;      // what is left of the `land` clip
    bool climb_was = false;   // Space was down last step: a take-off needs a new press
    brain::Clip clip = brain::Clip::Move;
};

struct RideFlyInput {
    float dt = 0.0f;
    float forward = 0.0f;     // the movement keys along the camera, -1 to 1; below 0 is S, which does nothing in the air
    float side = 0.0f;        // across it, positive to the left (A)
    float fx = 0.0f, fy = 1.0f;   // the camera's horizontal forward, unit length
    float v[3] = {0.0f, 0.0f, 0.0f};   // the rider's velocity now
    float stamina = 0.0f;
    float boost = 1.0f;       // the game's ridingSpeed for the rider's Pet Riding points
    bool climb = false;       // Space
    bool dive = false;        // Shift
    bool on_ground = false;
    bool in_water = false;
    bool stunned = false;
    bool leave = false;       // R in the air: it goes down and the rider gets off once it has landed
    bool moving = false;      // on the ground: the rider is moving (cuts the `land` clip short)
};

struct RideFlyOut {
    bool flying = false;      // the `flying` flag should be on
    bool write_v = false;     // write `v` to the rider this step
    bool took_off = false;
    bool landed = false;
    float v[3] = {0.0f, 0.0f, 0.0f};
    float stamina = 0.0f;     // write this to the bar when `flying`
};

inline bool ride_in_air(const RideFlight& f) { return f.phase != RideFlyPhase::Ground; }

// One step of the flight.
inline RideFlyOut ride_fly_rule(RideFlight& f, const RideFlyInput& in, const RideFlyTuning& t = {}) {
    RideFlyOut out;
    const bool press = in.climb && !f.climb_was;
    f.climb_was = in.climb;
    if (!(in.dt > 0.0f)) {
        out.flying = ride_in_air(f);
        out.stamina = f.stamina;
        return out;
    }
    if (f.phase == RideFlyPhase::Ground) {
        f.land_s = in.moving ? 0.0f : std::max(f.land_s - in.dt, 0.0f);
        f.clip = f.land_s > 0.0f ? brain::Clip::Land : brain::Clip::Move;
        if (!press || in.leave || in.stamina < t.takeoff_min) return out;   // on the ground or already falling
        f.phase = RideFlyPhase::Air;
        f.air_s = 0.0f;
        f.land_s = 0.0f;
        f.stamina = in.stamina;
        for (int i = 0; i < 3; ++i) f.v[i] = in.v[i];
        f.v[2] = std::max(f.v[2], 0.0f);   // a fall is caught at once
        out.took_off = true;
    } else {
        f.air_s += in.dt;
    }

    const bool lifting = f.air_s < kFlyLiftS;
    float forward = in.stunned ? 0.0f : std::clamp(in.forward, 0.0f, 1.0f);   // no backwards
    float side = in.stunned ? 0.0f : std::clamp(in.side, -1.0f, 1.0f);
    const float keys = std::sqrt(forward * forward + side * side);
    if (keys > 1.0f) {
        forward /= keys;
        side /= keys;
    }
    const float lx = -in.fy, ly = in.fx;   // the camera's left
    float target[3] = {0.0f, 0.0f, 0.0f};
    bool climbing = false;

    if (f.phase == RideFlyPhase::Air) {
        const bool empty = f.stamina <= 0.0f;   // an empty bar forces the descent R makes: it keeps flying and steering, and cannot climb
        const bool diving = empty || (!in.stunned && !lifting && (in.leave || (in.dive && !in.climb)));   // Space and Shift together hold the height
        climbing = !empty && !in.stunned && !diving && (lifting || (in.climb && !in.dive && !in.leave));
        const float along = t.fly_mult * kFlyRunSpeed * in.boost * forward;
        const float across = t.fly_mult * t.side_mult * kFlyRunSpeed * in.boost * side;
        target[0] = in.fx * along + lx * across;
        target[1] = in.fy * along + ly * across;
        target[2] = climbing ? t.climb_speed * in.boost : diving ? -t.dive_speed : 0.0f;
        if (!in.stunned && !diving && (forward > 0.0f || side != 0.0f || climbing))
            f.stamina -= in.dt / t.drain_s * (climbing ? t.climb_drain : 1.0f);
        if (f.stamina < 0.0f) f.stamina = 0.0f;
    }

    if (!lifting && (in.in_water || (in.on_ground && target[2] < 0.0f))) {
        f.phase = RideFlyPhase::Ground;
        f.land_s = kLandClipS;
        f.clip = brain::Clip::Land;
        f.v[2] = 0.0f;
        out.landed = true;
        out.write_v = true;
        for (int i = 0; i < 3; ++i) out.v[i] = f.v[i];
        return out;
    }

    const float a = 1.0f - std::exp(-in.dt / t.ease_s);
    for (int i = 0; i < 3; ++i) {
        f.v[i] += (target[i] - f.v[i]) * a;
        out.v[i] = f.v[i];
    }
    f.clip = climbing                 ? brain::Clip::Climb
             : forward > 0.0f || side != 0.0f ? brain::Clip::Fly
                                              : brain::Clip::Hover;
    out.flying = true;
    out.write_v = true;
    out.stamina = f.stamina;
    return out;
}

// The rider's client tells the server side which clip its flight calls for. 24 bytes, little endian.
struct RideClipMsg {
    int64_t pet;
    int64_t rider;
    uint8_t clip;       // brain::Clip: Move on the ground, else one of the flight's
    uint8_t reserved[7];
};
static_assert(sizeof(RideClipMsg) == 24, "RideClipMsg layout");

inline bool ride_clip_ok(uint8_t clip) {
    const brain::Clip c = brain::Clip(clip);
    return c == brain::Clip::Move || c == brain::Clip::Fly || c == brain::Clip::Hover || c == brain::Clip::Climb || c == brain::Clip::Glide || c == brain::Clip::Land;
}

}  // namespace dragon::pet
