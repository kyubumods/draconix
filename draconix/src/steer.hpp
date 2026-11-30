// draconix: the dragon's server-side movement. No game access: the terrain comes in through a callable, so the
// steering can be tested alone. Units are blocks and degrees; yaw is counter-clockwise from north, a creature faces (-sin yaw, cos yaw).
//
// The motion is eased, so that the turn does not start and stop at its full rate (which snaps the body round) and the walk does not
// stop dead to turn at every waypoint: the turn rate builds up and dies down at turn_accel, the speed at accel and decel, the speed
// falls off with the angle to the goal (a curve, not a stop-turn-go), the dragon slows before the goal, and it turns about a point
// between its front and back feet (pivot_back), so the feet's sideways drift evens out on a turn.
#pragma once
#include <cmath>
#include <optional>

namespace dragon {

struct Ground {
    bool ok = false;            // false: no solid block within reach (an unloaded zone, or open sky)
    float top = 0.0f;           // z of the top of the highest solid block under the point, in blocks
    float centre = 0.0f;        // body_ground only: the ground under the body centre alone (the height the body stands at)
    float water = 0.0f;         // depth of water over that top, in blocks (0 on dry land)
};

struct SteerParams {
    float body_length = 16.0f;       // blocks, nose to tail
    float leg_height = 4.0f;         // water deeper than this blocks the dragon
    float max_step_rise = 0.5f;      // the most the mean ground under hips, centre and chest may rise in one step, so a ledge of
                                     // 1.5 blocks is walked (a third of it shows in the mean) and a wall of 3 or more is not
    float walk_speed = 3.0f;         // blocks a second, the most
    float turn_rate = 60.0f;         // degrees a second, the most
    float arrive = 0.5f;             // blocks: closer than this to the goal is arrived
    float accel = 1.5f;              // blocks a second per second, speeding up
    float decel = 2.5f;              // blocks a second per second, slowing down (and before the goal)
    float turn_accel = 90.0f;        // degrees a second per second: how fast the turn rate builds up and dies down
    float slow_from = 15.0f;         // degrees between the heading and the goal: full speed up to this...
    float stop_at = 100.0f;          // ...falling to none at this (beyond it the dragon turns standing)
    float pivot_back = 0.25f;        // blocks behind the centre that the body turns about (main.cpp: the middle of the rig's front and
                                     // back feet, 2.9 voxels behind the centre)
    float foot_half = 0.6f;          // blocks: half the side of the square the body stands on (the pet's 1.2 block box; the boss uses
                                     // the same, since a square as wide as its legs would make it bob at every block edge they cross)
    bool stairs = false;             // the pet: a step that lifts hips, centre and chest by at most a block each is walked, even all at once
};

struct SteerState {
    float x = 0, y = 0;     // feet position of the body centre, blocks
    float z = 0;            // mean ground z under the body (hips, centre, chest): the slope rule's reference only, blocks
    float h = 0;            // the ground the body stands on (support_height), never eased
    float step = 0;         // blocks of a step still to show: the body is drawn at h - step (shown_height), and this fades to 0 (fade_step)
    bool h_ok = false;      // h has been set (the first step snaps to the ground)
    bool falling = false;   // it has left a ledge higher than a step: drawn at fall_z until that reaches h
    float fall_z = 0;       // blocks: the height of the falling body
    float fall_v = 0;       // blocks a second, downward
    float yaw = 0;          // degrees
    float speed = 0;        // blocks a second along the heading (eased)
    float turn = 0;         // degrees a second, counter-clockwise (eased)
};

// Moved: it walks. Turning: it turns more than it walks (slower than a quarter of walk_speed).
enum class SteerResult { Arrived, Moved, Turning, Blocked };

inline float wrap180(float a) {
    while (a > 180.0f) a -= 360.0f;
    while (a <= -180.0f) a += 360.0f;
    return a;
}

inline float yaw_to(float dx, float dy) { return std::atan2(-dx, dy) * 57.29577951308232f; }

// The ground under the body for a body centre at (x, y) facing `yaw`: the hips, the centre and the chest are sampled (a quarter of the body
// length behind and ahead of the centre); z is their mean, the pitch is not modelled. nullopt when any sample is not ok or is too deep in water.
template <class Terrain>
std::optional<Ground> body_ground(Terrain& t, float x, float y, float yaw, const SteerParams& p) {
    const float r = yaw * 0.017453292519943295f;
    const float fx = -std::sin(r), fy = std::cos(r), q = p.body_length * 0.25f;
    Ground out;
    out.ok = true;
    float sum = 0.0f;
    float worst_water = 0.0f;
    for (int i = -1; i <= 1; ++i) {
        const Ground g = t(x + fx * q * float(i), y + fy * q * float(i));
        if (!g.ok) return std::nullopt;
        if (i == 0) out.centre = g.top;
        sum += g.top;
        if (g.water > worst_water) worst_water = g.water;
    }
    if (worst_water > p.leg_height) return std::nullopt;
    out.top = sum / 3.0f;
    out.water = worst_water;
    return out;
}

// The ground the body stands on at (x, y): the highest top under its square, so it rises as the square's edge reaches a step and stays up
// until the square has left a ledge. A top counts within one block of the ground under the centre, or up to `now`, the ground it stands on
// (a ledge of any height holds it until the square is clear): a wall beside the body is not stood on.
template <class Terrain>
float support_height(Terrain& t, float x, float y, float centre, const SteerParams& p, float now = -1e9f) {
    float top = centre;
    if (p.foot_half <= 0.0f) return top;
    const float reach = std::fmax(centre + 1.0f, now) + 1e-4f;
    for (int i = -1; i <= 1; ++i)
        for (int j = -1; j <= 1; ++j) {
            if (i == 0 && j == 0) continue;
            const Ground g = t(x + p.foot_half * float(i), y + p.foot_half * float(j));
            if (g.ok && g.top > top && g.top <= reach) top = g.top;
        }
    return top;
}

constexpr float kGravity = 30.0f;      // blocks a second per second, the game's
constexpr float kStepDown = 1.0f;      // blocks: a lower drop is walked down as a step (the game's), a higher one is a fall

// The height the body is drawn at.
inline float shown_height(const SteerState& s) { return s.falling ? s.fall_z : s.h - s.step; }

// The ground that holds the body for support_height: none while it falls.
inline float held_by(const SteerState& s) { return s.h_ok && !s.falling ? s.h : -1e9f; }

// Puts the body on `ground`, shown there at once (a placement: nothing is eased or falling).
inline void put_on(SteerState& s, float ground) {
    s.h = ground;
    s.step = 0.0f;
    s.h_ok = true;
    s.falling = false;
    s.fall_v = 0.0f;
}

// The body is let go at height `z` over `ground`, moving down at `v` blocks a second (a rider got off in the air): it falls from there. Within a
// step of the ground it is drawn where it was and the step fades.
inline void drop_from(SteerState& s, float ground, float z, float v) {
    put_on(s, ground);
    if (z - ground > kStepDown) {
        s.falling = true;
        s.fall_z = z;
        s.fall_v = std::fmax(v, 0.0f);
    } else if (ground - z <= kStepDown) {
        s.step = ground - z;
    }
}

// The body's ground is now `ground`. A step keeps what is drawn where it was (the difference goes into the step still to show); a drop
// higher than a step starts a fall from the height shown; a rise of more than 4 blocks is shown at once.
inline void stand_on(SteerState& s, float ground) {
    if (!s.h_ok) {
        put_on(s, ground);
        return;
    }
    if (s.falling) {
        s.h = ground;
        if (ground >= s.fall_z) {   // the ground under it has come up to the body
            const float rise = ground - s.fall_z;
            put_on(s, ground);
            s.step = rise <= 4.0f ? rise : 0.0f;
        }
        return;
    }
    if (s.h - ground > kStepDown + 1e-4f) {
        s.fall_z = shown_height(s);
        s.fall_v = 0.0f;
        s.falling = true;
        s.step = 0.0f;
        s.h = ground;
        return;
    }
    if (ground - shown_height(s) > 4.0f) {
        put_on(s, ground);
        return;
    }
    s.step += ground - s.h;
    s.h = ground;
}

// Once every tick, moving or not. A falling body falls at the game's gravity until it reaches its ground; else the step still to show fades
// as Cube.exe fades a creature's (+0x1180): 2% a millisecond going up, 1% going down.
inline void fade_step(SteerState& s, float dt) {
    if (s.falling) {
        s.fall_v += kGravity * dt;
        s.fall_z -= s.fall_v * dt;
        if (s.fall_z <= s.h) put_on(s, s.h);
        return;
    }
    s.step *= std::pow(s.step < 0.0f ? 0.99f : 0.98f, dt * 1000.0f);
    if (std::fabs(s.step) < 1e-3f) s.step = 0.0f;
}

// Is walking onto ground `rise` blocks higher (the mean of the three samples) allowed by the slope rule. Walking down is always allowed.
inline bool slope_ok(float rise, const SteerParams& p) { return rise <= p.max_step_rise + 1e-4f; }

// v moved toward `to` by at most `step`.
inline float approach(float v, float to, float step) { return v < to ? std::fmin(to, v + step) : std::fmax(to, v - step); }

// The turn rate wanted `err` degrees off the heading: the most that can still be braked to 0 at the heading (turn_accel), at most
// turn_rate, and within a few degrees in proportion (4 per second a degree), so it settles without hunting.
inline float wanted_turn(float err, const SteerParams& p) {
    const float a = std::fabs(err);
    const float w = std::fmin(std::fmin(p.turn_rate, std::sqrt(2.0f * p.turn_accel * a)), 4.0f * a);
    return err >= 0.0f ? w : -w;
}

// The part of walk_speed wanted `err` degrees off the heading: 1 up to slow_from, eased down to 0 at stop_at.
inline float heading_speed(float err, const SteerParams& p) {
    const float a = std::fabs(err);
    if (a <= p.slow_from) return 1.0f;
    if (a >= p.stop_at) return 0.0f;
    const float k = (p.stop_at - a) / (p.stop_at - p.slow_from);
    return k * k * (3.0f - 2.0f * k);
}

// A body that turned on the spot beside a wall has its hips or chest sample over that wall, so the mean under it is high and every step
// away would count as a climb. A step is still a way out when it raises the mean no higher than it is at this place with this heading,
// and the chest and the centre come down on ground the body can step onto.
template <class Terrain>
bool way_out(Terrain& t, const SteerState& s, float nx, float ny, float heading, const Ground& to, const SteerParams& p) {
    const auto here = body_ground(t, s.x, s.y, heading, p);
    if (!here || to.top > here->top + 1e-4f || to.centre > s.h + 1.0f + 1e-4f) return false;
    const float r = heading * 0.017453292519943295f, q = p.body_length * 0.25f;
    const Ground ahead = t(nx - std::sin(r) * q, ny + std::cos(r) * q);
    return ahead.ok && ahead.top <= s.h + 1.0f + 1e-4f;
}

// A staircase can lift all three samples in the same step when the body's quarter length is a whole number of blocks, so the mean rises a full block
// though no foot climbs more than one. A wall of two still fails: one sample alone rises by two.
template <class Terrain>
bool stairs_ok(Terrain& t, const SteerState& s, float nx, float ny, float heading, float top, const SteerParams& p) {
    if (!p.stairs || top - s.z > 1.0f + 1e-4f) return false;
    const float r = heading * 0.017453292519943295f, fx = -std::sin(r) * p.body_length * 0.25f, fy = std::cos(r) * p.body_length * 0.25f;
    for (int i = -1; i <= 1; ++i) {
        const Ground from = t(s.x + fx * float(i), s.y + fy * float(i)), to = t(nx + fx * float(i), ny + fy * float(i));
        if (!from.ok || !to.ok || to.top - from.top > 1.0f + 1e-4f) return false;
    }
    return true;
}

// The yaw has turned from `old_yaw` to s.yaw this step; move the body `step` blocks along the heading. The turn swings the centre round
// the pivot (pivot_back behind it). When the way is blocked (slope, deep water, no ground) it tries to walk round: first the side `side`
// (the goal's), at 45 then 90 degrees off; if all fail it stays (the turn still happens) and reports Blocked.
template <class Terrain>
SteerResult steer_move(SteerState& s, float old_yaw, float step, float side, float dt, Terrain& t, const SteerParams& p) {
    const float r0 = old_yaw * 0.017453292519943295f, r1 = s.yaw * 0.017453292519943295f;
    const float px = p.pivot_back * (std::sin(r0) - std::sin(r1)), py = p.pivot_back * (std::cos(r1) - std::cos(r0));
    const bool walking = s.speed >= 0.25f * p.walk_speed;
    if (step <= 1e-6f && px == 0.0f && py == 0.0f) return SteerResult::Turning;
    const float max_turn = p.turn_rate * dt;
    const float tries[5] = {0.0f, 45.0f * side, -45.0f * side, 90.0f * side, -90.0f * side};
    // the rise is measured from the ground the body stood on before this step (s.z), so turning on the spot cannot swing the chest
    // sample up onto a wall unchecked
    for (const float off : tries) {
        if (off != 0.0f && step <= 1e-6f) break;   // only the pivot's swing: nothing to walk round
        const float h = (s.yaw + off) * 0.017453292519943295f;
        const float nx = s.x + px - std::sin(h) * step, ny = s.y + py + std::cos(h) * step;
        const auto g = body_ground(t, nx, ny, s.yaw + off, p);
        if (!g) continue;
        const bool climbs_ok = slope_ok(g->top - s.z, p) || stairs_ok(t, s, nx, ny, s.yaw + off, g->top, p);
        if (!climbs_ok && (step <= 1e-6f || !way_out(t, s, nx, ny, s.yaw + off, *g, p))) continue;
        s.x = nx;
        s.y = ny;
        if (climbs_ok) s.z = g->top;   // on a way out s.z stays the ground it stands on: the wall under its tail is not its ground
        stand_on(s, support_height(t, nx, ny, g->centre, p, held_by(s)));
        if (off != 0.0f) {   // turn toward the side taken, at the turn rate
            const float d2 = wrap180(off);
            s.yaw = wrap180(s.yaw + (d2 > max_turn ? max_turn : (d2 < -max_turn ? -max_turn : d2)));
        }
        return walking ? SteerResult::Moved : SteerResult::Turning;
    }
    s.speed = 0.0f;
    return SteerResult::Blocked;
}

// One step of `dt` seconds toward (gx, gy): the turn rate and the speed eased toward what the goal asks (wanted_turn, heading_speed, and
// slowing so it stops at the goal), the body turned and moved (steer_move).
template <class Terrain>
SteerResult steer_step(SteerState& s, float gx, float gy, float dt, Terrain& t, const SteerParams& p) {
    const float dx = gx - s.x, dy = gy - s.y;
    const float dist = std::sqrt(dx * dx + dy * dy);
    if (dist <= p.arrive) {
        s.speed = 0.0f;
        return SteerResult::Arrived;
    }
    const float want_yaw = yaw_to(dx, dy);
    const float err = wrap180(want_yaw - s.yaw);
    s.turn = approach(s.turn, wanted_turn(err, p), p.turn_accel * dt);
    const float old_yaw = s.yaw;
    s.yaw = wrap180(s.yaw + s.turn * dt);
    float want = p.walk_speed * heading_speed(wrap180(want_yaw - s.yaw), p);
    want = std::fmin(want, std::fmax(0.15f, std::sqrt(2.0f * p.decel * std::fmax(0.0f, dist - p.arrive))));   // a creep at the end, so it gets there
    s.speed = s.speed < want ? std::fmin(want, s.speed + p.accel * dt) : std::fmax(want, s.speed - p.decel * dt);
    return steer_move(s, old_yaw, std::fmin(s.speed * dt, dist), err >= 0.0f ? 1.0f : -1.0f, dt, t, p);
}

// One step of `dt` seconds with no goal (stopped, or arrived): the speed and the turn rate die down at decel and turn_accel. Arrived once
// both are 0.
template <class Terrain>
SteerResult steer_coast(SteerState& s, float dt, Terrain& t, const SteerParams& p) {
    if (s.speed == 0.0f && s.turn == 0.0f) return SteerResult::Arrived;
    s.turn = approach(s.turn, 0.0f, p.turn_accel * dt);
    s.speed = approach(s.speed, 0.0f, p.decel * dt);
    const float old_yaw = s.yaw;
    s.yaw = wrap180(s.yaw + s.turn * dt);
    return steer_move(s, old_yaw, s.speed * dt, s.turn >= 0.0f ? 1.0f : -1.0f, dt, t, p);
}

}  // namespace dragon
