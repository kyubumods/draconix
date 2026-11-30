// draconix: the pet's flight on foot's behalf: it cannot climb, so it flies up slowly
// while its owner climbs or stands where no walk leads. No game access: the blocks come in through a callable,
// Ground at(float x, float y, float zfrom), the first solid block going down from zfrom, in the SteerState's blocks.
#pragma once
#include <cmath>
#include <cstdint>

#include "air.hpp"
#include "pet.hpp"

namespace dragon::pet {

constexpr float kFlySpeed = 7.0f;        // blocks a second in the air
constexpr float kFlyFastSpeed = 11.0f;   // when it has fallen behind
constexpr float kFlyFastBeyond = 10.0f;  // blocks from its owner
constexpr float kFlyClimbSpeed = 4.0f;   // along the wall while its owner climbs: a slow flight
constexpr float kFlyAccel = 6.0f;        // blocks a second per second
constexpr float kFlyDecel = 9.0f;
constexpr float kRiseSpeed = 3.0f;       // blocks a second going up
constexpr float kSinkSpeed = 3.5f;       // and coming down
constexpr float kVertAccel = 8.0f;
constexpr float kFlyTurn = 200.0f;       // degrees a second
constexpr float kFlyTurnAccel = 600.0f;
constexpr float kOverGround = 1.0f;      // blocks over the ground on its way
constexpr float kOwnerHalf = 1.08f;      // half a player's box (0.96 x 0.96 x 2.16): a creature's place is the middle of its box
constexpr uint16_t kToggleClimb = 0x01;  // CreatureData.flags: the climb key is held (it says nothing about a wall)
constexpr uint16_t kToggleGlide = 0x10;  // CreatureData.flags: the glider is out
constexpr uint32_t kPhysicsGround = 0x01;  // CreatureData.physics_flags: on the ground
constexpr uint32_t kPhysicsWall = 0x04;    // CreatureData.physics_flags: against a wall
constexpr float kHangS = 0.25f;          // its owner has been climbing for this long
constexpr float kHangKeepS = 0.5f;       // once flying it keeps to its owner's height this long after they stop hanging
constexpr float kFlyUpBy = 2.0f;         // its owner is this much higher: a reason to go up
constexpr float kFlyStrafe = 0.35f;      // the part of its speed it keeps while still turning toward where it goes
constexpr float kLandStep = 1.0f;        // a landing minds what is beside it down to this far over its ground: a one-block step may end up under its tail
constexpr float kLandLook = 12.0f;       // blocks under it that are checked before it comes straight down
constexpr float kDownBy = 4.0f;          // its owner's ground is this far under its own: too far to step down, it flies there even when close
constexpr int kSpotRing = 6;             // blocks round its owner where it looks for a place to land
constexpr float kSpotStep = 3.0f;        // a landing place is at most this far above or below its owner's ground
constexpr float kSpotLeash = 8.0f;       // its owner has moved this far from the place: it looks for another
constexpr float kSpotRetryS = 1.0f;      // seconds between the looks
constexpr float kLegsDownAt = 0.9f;      // blocks over its ground where a landing waits to stop, then shows the standing clip: the hover's feet are 0.74 higher than a standing body's
constexpr float kBrakeAt = 1.6f;         // blocks over its ground from which a landing brakes (legs out at speed look like sliding)
constexpr float kLandGlideS = 1.5f;      // low over the ground it glides on to its goal, and brakes after this long even if its owner keeps moving
constexpr float kLegsStopSpeed = 0.4f;  // blocks a second: slower than this it counts as stopped and puts its legs down
constexpr float kBackOnFoot = 1.5f;     // stuck with its body in blocks this near its ground, it goes back to walking
constexpr int kGoalLift = 4;           // blocks a goal in the leaves or a bump is raised until the body fits there
constexpr float kFlyStuckS = 3.0f;       // this long in the air without getting anywhere and it counts as stuck: it gives up a rescue flight
constexpr float kRescueWaitS = 12.0f;    // after a rescue flight that got nowhere it does not try another for this long
constexpr float kFlyFarBeyond = float(air::kRange) - 4.0f;   // blocks to its goal past which no route is searched: it follows the ground and rises over what blocks it
constexpr float kFlyFarRise = 3.0f;      // blocks over its feet it aims for while something blocks it out there
constexpr float kFlyCoolS = 0.5f;        // after a landing it does not take off again for this long
constexpr int kFlyScan = 48;             // blocks a column is read down in flight
constexpr float kFlyShowOn = 1.0f;       // blocks a second: faster than this it shows the fly clip...
constexpr float kFlyShowOff = 0.5f;      // ...and slower than this the hover

struct Flight {
    bool on = false;
    float z = 0.0f, vz = 0.0f;      // its feet, blocks, and how fast they rise
    float hang_s = 0.0f;            // seconds its owner has been off the ground, high up
    float hang_left = 0.0f;         // seconds it goes on keeping to its owner's height
    float cool_s = 0.0f;
    float t = 0.0f, wx = 0.0f, wy = 0.0f, wz = 0.0f;   // the stuck window
    bool show_fly = true;           // the fly clip, else the hover
    air::Nav nav;                   // its way through the blocks
    bool rescue = false;            // its walk got nowhere: it stays up until it is by its owner
    float rescue_wait = 0.0f;       // seconds before another rescue flight
    bool pushing = false;           // the last tick's move was refused
    bool round = false;             // coming down, something was under it: it went round, and drops straight down from the clear column it found
    bool spot_on = false;           // the place it is flying to, to land
    float spot_x = 0.0f, spot_y = 0.0f, spot_z = 0.0f;
    float spot_wait = 0.0f;         // seconds before it looks for a place again
    bool braking = false;           // landing, near its ground: it stops before it puts its legs down
    float land_t = 0.0f;            // seconds it has been landing, low over the ground
    bool legs_down = false;         // stopped and about to touch down: it shows the standing clip
};

// What a tick reads of the world.
struct Sense {
    bool here_ok = false;
    float here = 0.0f;                      // the ground under it (in water: the float line, swim.hpp)
    bool owner_ok = false;
    float owner_z = 0.0f, owner_ground = 0.0f;
    bool no_route = false;                  // the route search found no walk to its owner
    bool owner_far = false;                 // its owner is beyond the follow distance
    float follow_extra = 0.0f;              // blocks added to the follow distances for its size (growth.hpp)
    bool owner_climbing = false;            // the game has its owner on a wall (is_climbing)
    bool walk_ok = false;                   // in the air: a walk from the ground under it to its owner was found
};

// Whether a creature is on a wall, as the game's own movement decides it: the climb key alone is only a held key.
inline bool is_climbing(uint16_t toggles, uint32_t physics) {
    return (toggles & kToggleClimb) && !(toggles & kToggleGlide) && (physics & kPhysicsWall) && !(physics & kPhysicsGround);
}

struct FlyGoal {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float arrive = 0.5f, speed = kFlySpeed;
    bool land = false;
    float reach = 1.5f;             // blocks from the goal a route may end
    bool need_floor = false;        // a route must end over ground (its owner's level)
    bool follow = false;            // along a route: the height and the distance are covered together, on the line
};

struct FlyOut {
    bool flying = false, took_off = false, landed = false, stuck = false;
};

template <class At>
Sense sense_at(const SteerState& s, At& at, float owner_z, float ox, float oy, bool no_route, bool climbing = false, bool walk_ok = false,
               float follow_extra = 0.0f) {
    Sense out;
    const float feet = shown_height(s);
    const Ground here = at(s.x, s.y, feet + 1.0f);
    out.here_ok = here.ok;
    out.here = here.top;
    const Ground og = at(ox, oy, owner_z);
    out.owner_ok = og.ok;
    out.owner_ground = og.top;
    out.owner_z = owner_z;
    out.no_route = no_route;
    out.owner_climbing = climbing;
    out.walk_ok = walk_ok;
    const float far_at = kFollowStart + follow_extra;
    out.follow_extra = follow_extra;
    out.owner_far = (ox - s.x) * (ox - s.x) + (oy - s.y) * (oy - s.y) > far_at * far_at;
    return out;
}

inline bool hung(const Flight& f) { return f.hang_s >= kHangS || (f.on && f.hang_left > 0.0f); }

inline bool takes_off(const Flight& f, const Sense& s) {
    if (f.cool_s > 0.0f) return false;
    if (hung(f) && s.owner_z - kOwnerHalf - s.here >= kFlyUpBy) return true;
    return s.no_route && s.owner_ok && std::fabs(s.owner_ground - s.here) >= kFlyUpBy;   // up, or down from a tree too high to step off
}

// In the air: what keeps it there. An owner on a wall, or an owner on ground it has not reached yet.
inline bool stays_up(const Flight& f, const Sense& s) {
    if (hung(f) || !s.here_ok || (f.rescue && s.owner_far)) return true;
    if (!s.owner_ok || s.walk_ok) return false;   // a walk leads to its owner: it comes down and takes it
    const float up = s.owner_ground - s.here;   // over a tree or a ledge it does not stop there while its owner is on another level
    return up >= kFlyUpBy || -up >= kDownBy || (s.owner_far && -up >= kFlyUpBy);
}

inline FlyGoal flight_goal(const Flight& f, const SteerState& s, const Sense& se, float ox, float oy) {
    FlyGoal g;
    const float dx = ox - s.x, dy = oy - s.y, dist = std::sqrt(dx * dx + dy * dy);
    const bool hanging = hung(f);
    const bool up_there = se.owner_ok && se.owner_ground - se.here >= kFlyUpBy;
    const bool rescued = f.rescue && se.owner_ok;
    const bool down_there = se.owner_ok && se.here - se.owner_ground >= kDownBy;
    if ((up_there || rescued || down_there) && !hanging) {   // its owner has topped out or is far below, or its walk got nowhere: onto its owner's ground
        g.x = ox;
        g.y = oy;
        g.arrive = 0.6f;
        g.reach = 3.0f;
        g.need_floor = true;
    } else if (dist > kGoalShort + se.follow_extra) {
        const float k = (kGoalShort + se.follow_extra) / dist;
        g.x = ox - dx * k;
        g.y = oy - dy * k;
    } else {
        g.x = s.x;
        g.y = s.y;
    }
    g.speed = hanging ? kFlyClimbSpeed : dist > kFlyFastBeyond ? kFlyFastSpeed : kFlySpeed;
    if (!stays_up(f, se)) {
        g.land = true;
        g.z = se.here;
        return g;
    }
    g.z = (se.here_ok ? se.here : f.z) + kOverGround;
    if ((rescued || down_there) && dist <= kFlyFarBeyond) g.z = se.owner_ground + kOverGround;
    if (hanging) g.z = std::fmax(g.z, se.owner_z - kOwnerHalf);
    if (up_there) g.z = std::fmax(g.z, se.owner_ground + kOverGround);
    return g;
}

inline void start_flight(Flight& f, SteerState& s) {
    f.on = true;
    f.z = shown_height(s);
    f.vz = 0.0f;
    f.t = 0.0f;
    f.wx = s.x;
    f.wy = s.y;
    f.wz = f.z;
    f.show_fly = true;
    f.round = f.spot_on = f.braking = f.legs_down = false;
    f.spot_wait = f.land_t = 0.0f;
    f.nav.stop();
    s.falling = false;
}

// Whether its body can come straight down to `ground` from where it is, a one-block step beside it allowed.
template <class Solid>
bool way_down(const SteerState& s, const Flight& f, float ground, Solid& solid, double wx, double wy) {
    const double x = wx + double(s.x), y = wy + double(s.y);
    const float low = ground + kLandStep;
    if (f.z <= low) return true;
    const int now = air::body_hits(solid, x, y, f.z, s.yaw);
    const float stop = std::fmax(low, f.z - kLandLook);
    for (float z = f.z - 1.0f; z > stop; z -= 1.0f)
        if (air::body_hits(solid, x, y, z, s.yaw) > now) return false;
    return air::body_hits(solid, x, y, stop, s.yaw) <= now;
}

// The lowest height from z up, by at most kGoalLift blocks, at which the body fits over (x, y); z itself if there is none.
template <class Solid>
float free_height(Solid& solid, double x, double y, float z) {
    air::Cache c;
    const int cx = int(std::floor(x)), cy = int(std::floor(y)), base = int(std::floor(z));
    for (int h = 0; h <= kGoalLift; ++h)
        if (c.fill(solid, cx, cy, base + h) == 0) return h == 0 ? z : float(base + h) + air::kFeetOver;
    return z;
}

// Its walk got nowhere: it tries the air, unless a try has just failed. True when it took off.
inline bool start_rescue(Flight& f, SteerState& s) {
    if (f.on || f.rescue_wait > 0.0f) return false;
    start_flight(f, s);
    f.rescue = true;
    return true;
}

// A place near its owner where the whole body can come down: the nearest ring round them with one, and on it the column nearest the pet.
template <class At, class Solid>
bool find_spot(Flight& f, const SteerState& s, const Sense& se, float ox, float oy, At& at, Solid& solid, double wx, double wy) {
    if (!se.owner_ok) return false;
    air::Cache c;
    const int cx = int(std::floor(wx + double(ox))), cy = int(std::floor(wy + double(oy)));
    for (int r = 2; r <= kSpotRing; ++r) {
        float best = 1e18f;
        for (int i = -r; i <= r; ++i)
            for (int j = -r; j <= r; ++j) {
                if (std::max(std::abs(i), std::abs(j)) != r) continue;
                const float x = float(double(cx + i) + 0.5 - wx), y = float(double(cy + j) + 0.5 - wy);
                const Ground g = at(x, y, se.owner_ground + kSpotStep);
                if (!g.ok || std::fabs(g.top - se.owner_ground) > kSpotStep) continue;
                if (c.fill(solid, cx + i, cy + j, int(std::floor(g.top)) + 1) != 0) continue;   // the layer on the ground may hold a one-block step
                const float d = (x - s.x) * (x - s.x) + (y - s.y) * (y - s.y);
                if (d < best) {
                    best = d;
                    f.spot_x = x;
                    f.spot_y = y;
                    f.spot_z = g.top + 1.0f + air::kFeetOver;
                }
            }
        if (best < 1e17f) return true;
    }
    return false;
}

inline float clampf_fly(float v) { return v < -kSinkSpeed ? -kSinkSpeed : v > kRiseSpeed ? kRiseSpeed : v; }

// One tick in the air; true when it has touched down. Nothing it does may put more of its body into blocks than is there now (it can take off with
// its tail over a step); `blocked` says a move was refused. (wx, wy) is the SteerState's origin in world blocks.
template <class At, class Solid>
bool fly_step(SteerState& s, Flight& f, const FlyGoal& g, float dt, At& at, Solid& solid, double wx, double wy, bool& blocked) {
    SteerParams turn;
    turn.turn_rate = kFlyTurn;
    turn.turn_accel = kFlyTurnAccel;
    auto hits = [&](float x, float y, float z, float yaw) { return air::body_hits(solid, wx + double(x), wy + double(y), z, yaw); };
    const float dx = g.x - s.x, dy = g.y - s.y, dist = std::sqrt(dx * dx + dy * dy);
    const float want_yaw = dist > 0.1f && !f.legs_down ? yaw_to(dx, dy) : s.yaw;
    const bool low = g.land && f.z - g.z < kBrakeAt;
    f.land_t = g.land ? f.land_t + (low ? dt : 0.0f) : 0.0f;
    f.braking = g.land && (f.braking || (low && (dist <= s.speed * s.speed / (2.0f * kFlyDecel) + 0.5f || f.land_t >= kLandGlideS)));
    int now = hits(s.x, s.y, f.z, s.yaw);
    s.turn = approach(s.turn, wanted_turn(wrap180(want_yaw - s.yaw), turn), turn.turn_accel * dt);
    const float yaw = wrap180(s.yaw + s.turn * dt);
    const int turned = hits(s.x, s.y, f.z, yaw);
    if (turned <= now) {
        s.yaw = yaw;
        now = turned;
    } else {
        s.turn = 0.0f;
    }
    const float gap = g.z - f.z;
    float want = dist > g.arrive ? std::fmin(g.speed, std::sqrt(2.0f * kFlyDecel * (dist - g.arrive))) * std::fmax(kFlyStrafe, heading_speed(wrap180(want_yaw - s.yaw), turn)) : 0.0f;
    if (g.follow && std::fabs(gap) > 0.15f) want = std::fmin(want, (gap > 0.0f ? kRiseSpeed : kSinkSpeed) * dist / std::fabs(gap));
    if (f.braking) want = 0.0f;
    s.speed = s.speed < want ? std::fmin(want, s.speed + kFlyAccel * dt) : std::fmax(want, s.speed - kFlyDecel * dt);
    const float step = std::fmin(std::fmin(s.speed * dt, dist), kMaxStep);
    if (step > 1e-5f && dist > 1e-4f) {   // it goes where it is going, even before it has finished turning that way
        const float nx = s.x + dx / dist * step, ny = s.y + dy / dist * step;
        const int moved = hits(nx, ny, f.z, s.yaw);
        if (moved <= now) {
            s.x = nx;
            s.y = ny;
            now = moved;
        } else {
            s.speed = 0.0f;
            blocked = true;
        }
    }
    const bool waits = g.land && !f.legs_down;   // landing, not stopped yet: it comes no lower than kLegsDownAt
    const float hold = g.z + kLegsDownAt, above = f.z - hold;
    float want_v = waits ? (above > 0.0f ? -std::fmax(0.3f, std::fmin(kSinkSpeed, above * 2.5f)) : 0.0f)
                 : g.land ? -std::fmax(0.8f, std::fmin(kSinkSpeed, -gap * 2.5f)) : clampf_fly(gap * 2.5f);
    if (g.follow && std::fabs(gap) > 0.01f && std::fabs(want_v) < 0.6f) want_v = gap > 0.0f ? 0.6f : -0.6f;   // it reaches a route's point, not just nears it
    f.vz = approach(f.vz, want_v, kVertAccel * dt);
    float nz = f.z + f.vz * dt;
    if (g.follow && (nz - g.z) * (f.z - g.z) < 0.0f) {   // no overshoot of a route's point
        nz = g.z;
        f.vz = 0.0f;
    }
    if (waits && nz < hold) {
        nz = std::fmin(f.z, hold);
        f.vz = 0.0f;
    }
    if (hits(s.x, s.y, g.land ? std::fmax(nz, g.z + kLandStep) : nz, s.yaw) <= now) {
        f.z = nz;
    } else {
        f.vz = 0.0f;
        if (std::fabs(gap) > 0.1f) blocked = true;
    }
    const Ground under = at(s.x, s.y, f.z);
    if (under.ok && under.top > f.z) {
        f.z = under.top;
        f.vz = std::fmax(f.vz, 0.0f);
    }
    f.legs_down = g.land && f.z - g.z <= kLegsDownAt + 0.02f && (f.legs_down || std::fabs(s.speed) <= kLegsStopSpeed);
    if (f.legs_down && under.ok && f.z <= under.top + 0.03f) {
        f.on = false;
        f.braking = f.legs_down = false;
        s.speed = 0.0f;
        s.turn = 0.0f;
        f.vz = 0.0f;
        f.cool_s = kFlyCoolS;
        f.hang_s = f.hang_left = 0.0f;
        f.rescue = false;
        f.nav.stop();
        s.z = under.top;
        put_on(s, under.top);
        return true;
    }
    s.z = f.z;
    put_on(s, f.z);
    return false;
}

// Not getting anywhere: not where it wants to be, and it has covered under a block in kFlyStuckS.
inline bool fly_stuck(Flight& f, const SteerState& s, const FlyGoal& g, float dt) {
    const float gx = g.x - s.x, gy = g.y - s.y;
    const bool there = gx * gx + gy * gy <= (g.arrive + 0.5f) * (g.arrive + 0.5f) && std::fabs(g.z - f.z) < 0.5f;
    const float mx = s.x - f.wx, my = s.y - f.wy, mz = f.z - f.wz;
    if (there || mx * mx + my * my + mz * mz >= 1.0f) {
        f.t = 0.0f;
        f.wx = s.x;
        f.wy = s.y;
        f.wz = f.z;
        return false;
    }
    f.t += dt;
    return f.t >= kFlyStuckS;
}

// One tick of the pet's flight. Not flying and no reason to: flying stays false and the walk goes on.
template <class At, class Solid>
FlyOut flight_tick(Flight& f, SteerState& s, const Sense& se, float ox, float oy, float dt, At& at, Solid& solid, double wx = 0.0, double wy = 0.0) {
    FlyOut out;
    if (se.owner_climbing) {
        f.hang_s += dt;
        f.hang_left = kHangKeepS;
    } else {
        f.hang_s = 0.0f;
        f.hang_left = std::fmax(0.0f, f.hang_left - dt);
    }
    f.cool_s = std::fmax(0.0f, f.cool_s - dt);
    f.rescue_wait = std::fmax(0.0f, f.rescue_wait - dt);
    if (!f.on) {
        if (!takes_off(f, se)) return out;
        start_flight(f, s);
        out.took_off = true;
    }
    FlyGoal g = flight_goal(f, s, se, ox, oy);
    if (!g.land) {
        f.round = f.spot_on = false;
    } else if (!way_down(s, f, g.z, solid, wx, wy)) {   // a bump or a ledge under its body: it flies to a place near its owner where all of it fits
        f.round = true;
        g.land = false;
        f.spot_wait = std::fmax(0.0f, f.spot_wait - dt);
        if (f.spot_on && std::hypot(f.spot_x - ox, f.spot_y - oy) > kSpotLeash) f.spot_on = false;
        if (!f.spot_on && f.spot_wait <= 0.0f) {
            f.spot_on = find_spot(f, s, se, ox, oy, at, solid, wx, wy);
            f.spot_wait = kSpotRetryS;
        }
        g.x = f.spot_on ? f.spot_x : s.x;
        g.y = f.spot_on ? f.spot_y : s.y;
        g.z = f.spot_on ? f.spot_z : f.z;
        g.arrive = 0.05f;
        g.reach = 0.75f;
    } else if (f.round) {   // heading for its owner from here would drift it back over what it has just gone round
        g.x = s.x;
        g.y = s.y;
    }
    if (g.land) {
        f.nav.stop();
    } else if ((g.x - s.x) * (g.x - s.x) + (g.y - s.y) * (g.y - s.y) > kFlyFarBeyond * kFlyFarBeyond) {   // too far for a route
        f.nav.stop();
        if (f.pushing) g.z = f.z + kFlyFarRise;
    } else {
        g.z = free_height(solid, wx + double(g.x), wy + double(g.y), g.z);
        air::Point to;
        const air::Go go = air::nav_step(f.nav, {wx + double(s.x), wy + double(s.y), f.z}, {wx + double(g.x), wy + double(g.y), g.z}, g.reach, g.need_floor, dt, solid, to);
        if (go == air::Go::Route) {
            g.x = float(to.x - wx);
            g.y = float(to.y - wy);
            g.z = to.z;
            g.arrive = 0.02f;
            g.follow = true;
        } else if (go == air::Go::Hold) {
            g.x = s.x;
            g.y = s.y;
            g.z = f.z;
        }
    }
    bool blocked = false;
    if (fly_step(s, f, g, dt, at, solid, wx, wy, blocked)) {
        out.landed = true;
        return out;
    }
    air::nav_after(f.nav, blocked, dt);
    f.pushing = blocked;
    out.flying = true;
    out.stuck = fly_stuck(f, s, g, dt);
    if (out.stuck) {   // on foot it goes through low leaves, so it can take off inside them, where no move is free: it walks out and tries again later
        const Ground under = at(s.x, s.y, f.z);
        if (under.ok && f.z - under.top < kBackOnFoot && air::body_hits(solid, wx + double(s.x), wy + double(s.y), f.z, s.yaw) > 0) {
            f.on = f.rescue = f.round = f.spot_on = f.braking = f.legs_down = false;
            f.vz = 0.0f;
            f.cool_s = kRescueWaitS;
            f.hang_s = f.hang_left = 0.0f;
            f.nav.stop();
            s.z = under.top;
            put_on(s, under.top);
            out.flying = out.stuck = false;
            out.landed = true;
            return out;
        }
    }
    if (out.stuck && f.rescue) {   // the air leads nowhere either: it comes down and waits
        f.rescue = false;
        f.rescue_wait = kRescueWaitS;
    }
    const float moving = std::fmax(std::fabs(s.speed), std::fabs(f.vz));
    if (moving >= kFlyShowOn) f.show_fly = true;
    else if (moving < kFlyShowOff) f.show_fly = false;
    return out;
}

}  // namespace dragon::pet
