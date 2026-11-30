// draconix: riding the pet. No game access: who may ride, when R gets off, the speed the pet shows under its rider.
#pragma once
#include <cmath>
#include <cstdint>

#include "../move.hpp"
#include "pet.hpp"

namespace dragon::pet {

constexpr int kRideLevel = 50;            // a Dragon pet can be ridden from this level
constexpr uint32_t kModeRide = 106;       // cube::AbilityRidePet: the local player's mode while it rides a pet
constexpr uint32_t kVkR = 0x52;           // the key that gets off; the game uses it only to get on
constexpr float kRideKeyGuardS = 0.3f;    // an R this soon after the ride began is the press that began it (the game reads it in the same frame)
constexpr float kRideOffDelayS = 0.12f;   // the rider gets off this long after R is let go: the game reads a press a frame or two late, and a ride
                                          // ended sooner is begun again by the same press
constexpr float kRideSpeedSmooth = 0.1f;  // seconds: the speed shown under the rider is the owner's, smoothed over about this

// May the owner ride a pet of this level.
inline bool may_ride(int level, int ride_level) { return level >= ride_level; }

// The client's watch on the ride: how long the player's mode has been the ride, so an R can tell getting off from the press that got on.
struct RideWatch {
    bool riding = false;
    float riding_s = 0.0f;
    bool r_down = false;   // an R press that may get off is held; the ride ends when it is let go
};

inline void ride_watch_step(RideWatch& w, bool riding, float dt) {
    w.riding_s = riding ? (w.riding ? w.riding_s + dt : 0.0f) : 0.0f;
    w.riding = riding;
    if (!riding) w.r_down = false;
}

// An R key event (`down`, `repeat` as the loader's input.key gives them). An R pressed after the ride has run a moment is held; when it is let go,
// the ride ends (after kRideOffDelayS). Getting off at the press would be undone: the game reads the same press after the mod's frame, finds the crosshair
// on the pet and mounts again (the mode goes 0 and back to 106 within 15 ms). True when the release that gets off came.
inline bool dismount_key(RideWatch& w, uint32_t vk, bool down, bool repeat) {
    if (vk != kVkR) return false;
    if (down) {
        if (w.riding && w.riding_s >= kRideKeyGuardS) w.r_down = true;
        return false;
    }
    const bool off = w.r_down && w.riding;
    w.r_down = false;
    return off;
}

// A pet that has died does not end the ride by itself (the game's test passes at hp 0), so the mod ends it.
inline bool ride_ends(float pet_hp) { return !(pet_hp > 0.0f); }

// The ground speed of a rider, smoothed: `v` is the last value, (dx, dy) the blocks moved in `dt` seconds.
inline float ride_speed_step(float v, float dx, float dy, float dt) {
    if (!(dt > 0.0f)) return v;
    const float now = std::sqrt(dx * dx + dy * dy) / dt;
    const float a = 1.0f - std::exp(-dt / kRideSpeedSmooth);
    return v + (now - v) * a;
}

// How far the rider sits below the game's seat, in blocks: the game seats a rider at the mount's box height x 0.75, which on the Dragon is above its back
// . `drop_voxels` is a number of the pet's own voxels, so the drop grows with the pet's scale as its box does.
inline float ride_seat_drop(float pet_scale, float drop_voxels) {
    return (pet_scale > 0.0f && drop_voxels > 0.0f) ? pet_scale * drop_voxels : 0.0f;
}

// The clip the clients are told for a pet that is ridden at `speed` blocks a second: the walk and the gallop come from the speed (as for a pet that walks by
// itself), the standing clip below kStopSpeed. `fast` is the caller's, the gallop clip being on.
inline move::Pick ride_pick(float speed, float scale, bool& fast) {
    move::Pick p;
    if (std::fabs(speed) < kStopSpeed) {
        fast = false;
        return p;
    }
    p.gait = move::Gait::Walk;
    return shown_pick(p, speed, scale, fast);
}

}  // namespace dragon::pet
