// draconix: the dragon moves with baked walk clips, so it moves the way the clips were made. Each gait
// has one speed, one turn rate and one point it turns about, written in its clips' headers; the dragon walks straight or on the turn
// clip's arc, never turns on the spot, and backs off straight. No game access: the terrain comes in through a callable (steer.hpp).
//
// The arc is kept, not the turn rate: while the speed eases up or down the turn rate goes with it (turn = clip turn * speed / clip
// speed), and the clip plays at speed / clip speed, so the planted feet stay on the ground they were baked on.
//
// An order can ask for more than the clips hold (else a player stays behind the dragon for ever): a gait's speed and turn rate
// times a factor (the feet slide a little: the price of a fight that can be lost), and a turn nearly on the spot toward a point
// (Face: the walk's turn clip at a creep, the body swung about the clips' pivot).
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

#include "steer.hpp"

namespace dragon::move {

enum class Gait : uint8_t { Stand = 0, Walk = 1, Gallop = 2, Back = 3 };

struct GaitInfo {
    float speed;            // voxels a second (times the body's scale: blocks a second)
    float turn;             // degrees a second of the turn clips at that speed; 0: no turn clips
    float pivot;            // voxels ahead of the rig's origin that the turn clips turn about
    float cycle_ms;         // one loop of each of its clips
    const char* clip[3];    // turning right, straight, turning left
};

// The numbers the walk clips were made with (each clip's header; test_move.cpp reads the headers and compares).
inline constexpr GaitInfo kGaits[4] = {
    {0.0f, 0.0f, 0.0f, 0.0f, {"idle", "idle", "idle"}},
    {17.5f, 25.0f, 8.76f, 1600.0f, {"walk_right", "walk", "walk_left"}},
    {78.7f, 35.0f, 11.06f, 720.0f, {"gallop_right", "gallop", "gallop_left"}},
    {8.75f, 0.0f, 8.76f, 1600.0f, {"walk_back", "walk_back", "walk_back"}},
};

// The companion's own gallop clips: a longer hang with all four feet off the ground. Speed, turn and pivot are the boss's gallop's, so
// only the clips and their cycle differ.
inline constexpr GaitInfo kPetGallop = {78.7f, 35.0f, 11.06f, 880.0f, {"pet_gallop_right", "pet_gallop", "pet_gallop_left"}};

inline const GaitInfo& info(Gait g) { return kGaits[int(g) & 3]; }

// What the body plays: the gait and the turn clip (-1 right, 0 straight, 1 left).
struct Pick {
    Gait gait = Gait::Stand;
    int8_t variant = 0;
    bool operator==(const Pick& o) const { return gait == o.gait && variant == o.variant; }
};

inline const char* clip_of(Pick p, bool pet = false) {
    const GaitInfo& gi = pet && p.gait == Gait::Gallop ? kPetGallop : info(p.gait);
    return gi.clip[(p.variant > 0) - (p.variant < 0) + 1];
}

// The gait a walk clip belongs to; Stand for any other clip.
inline Gait gait_of_clip(const char* clip) {
    for (int g = 1; g < 4; ++g)
        for (const char* c : kGaits[g].clip)
            if (std::strcmp(c, clip) == 0) return Gait(g);
    for (const char* c : kPetGallop.clip)
        if (std::strcmp(c, clip) == 0) return Gait::Gallop;
    return Gait::Stand;
}

constexpr float kVariantFadeMs = 250.0f;   // between the clips of one gait
constexpr float kGaitFadeMs = 300.0f;      // between gaits, and to and from the idle
constexpr float kRateMin = 0.5f;           // the slowest a walk clip plays
constexpr float kRateMax = 1.8f;           // the fastest
constexpr float kPace = 1.5f;              // every gait covers this much more ground than its clip was baked for; the clip's rate is
                                           // not raised by it (the feet slide)
constexpr float kStartTurnDeg = 4.0f;      // off the goal by more than this, a turn starts
constexpr float kSpeedUpS = 1.2f;          // seconds from standing to a gait's speed
constexpr float kSlowDownS = 0.8f;         // and back
constexpr float kStandBelow = 0.35f;       // stopping, the idle fades in under this part of the gait's speed
constexpr float kFaceSpeed = 0.3f;         // turning on the spot, it creeps forward at this part of the walk's speed
constexpr float kFaceDone = 4.0f;          // degrees: this near the point it has turned to it
constexpr float kSpeedMulMax = 40.0f;      // speed_abs: the most the gait's speed is multiplied by (the pet: 15 blocks a second on 1.9)
constexpr float kTurnMulMax = 40.0f;       // the same for the turn rate: the arc keeps its size at the pet's speed
constexpr float kPinnedHoldS = 0.25f;      // after a blocked step it goes on turning on the spot this long, so a free tick does not end the turn
constexpr float kPinnedTurnMin = 60.0f;    // degrees a second turning on the spot when blocked: at least this (the boss's walk arc is 25)...
constexpr float kPinnedTurnMax = 240.0f;   // ...and at most this (the pet's arc is 450 at its walk)
constexpr float kPivotInside = 25.0f;      // Order::pivot: a goal inside the turn circle and this far off the heading is pivoted to
constexpr float kPivotAlways = 60.0f;      // Order::pivot: a goal this far off the heading is pivoted to wherever it is

// ---- server: the steering

struct Order {
    enum class Kind : uint8_t { None, Goto, Back, Face } kind = Kind::None;
    Gait gait = Gait::Walk;    // Goto: Walk or Gallop
    float gx = 0, gy = 0;      // Goto: the goal, in the SteerState's blocks. Face: the point to turn to
    float speed_mul = 1.0f;    // Goto, Back: the gait's speed times this (0.5 to 2.5)
    float turn_mul = 1.0f;     // Goto: the gait's turn rate times this (0.5 to 4): a tighter arc than the clip's
    float speed_abs = 0.0f;    // Goto: blocks a second, when above 0 it replaces speed_mul (the pet's own speed: the boss's
                               // gait at the pet's scale would leave it behind a walking player) and turn_mul may go to kTurnMulMax
    float face_rate = 90.0f;   // Face: degrees a second
    float turn_floor = 0.0f;   // Goto: the least part (0 to 1) of the arc's full turn rate it turns at, standing or slow: 0 keeps the rate in step
                               // with the speed, so a dragon at rest cannot turn until it has sped up (the pet sets it)
    bool pivot = false;        // Goto: a goal well off the heading is turned to nearly on the spot, creeping, before it runs; without it a goal inside
                               // the turn circle is run away from until it is outside (the pet sets it)
    float arrive = 0.0f;       // Goto: blocks from the goal that count as there, the same in every gait, when above 0; at 0 it grows with the gait's turn circle
};

struct Mover {
    Gait gait = Gait::Stand;   // the gait in force (kept while it slows to a stop)
    int variant = 0;           // the turn wanted: -1 right, 0 straight, 1 left
    float curve = 0;           // the same, eased: the part of the gait's arc being walked
    bool stopping = false;     // no order moves it: it slows to a stop
    bool braking = false;      // it slows down (before its goal, or to a stop)
    bool facing = false;       // the last order that moved it was a Face
    float speed_mul = 1.0f;    // of the last order that moved it
    float turn_full = 0.0f;    // degrees a second at the full curve and the gait's full speed, of the last order that moved it
    float turn_floor = 0.0f;   // of the last order that moved it (Order::turn_floor; 0 for a Face)
    bool pivoting = false;     // Order::pivot: it is turning to its goal nearly on the spot
    float pinned_s = 0.0f;     // seconds left of turning on the spot: its last steps were blocked, and a blocked step has no speed to turn with
};

// The clip pick the clients are told: the idle once a dragon that slows to a stop, or before its goal, is slow.
inline Pick pick_of(const SteerState& s, const Mover& m, float scale) {
    Pick p;
    if (m.gait == Gait::Stand) return p;
    if (m.facing && !m.stopping) {   // turning on the spot: the walk's turn clip, however slow it creeps
        p.gait = Gait::Walk;
        // the way the body is still swinging: the wanted turn drops to straight while the swing eases out, and the clip must not follow it
        p.variant = int8_t(m.curve > 0.05f ? 1 : m.curve < -0.05f ? -1 : m.variant);
        return p;
    }
    if ((m.stopping || m.braking) && std::fabs(s.speed) < kStandBelow * info(m.gait).speed * scale) return p;
    p.gait = m.gait;
    p.variant = int8_t(m.gait == Gait::Back ? 0 : m.variant);
    return p;
}

// The radius of a gait's turn, blocks.
inline float turn_radius(Gait g, float scale) {
    const GaitInfo& gi = info(g);
    return gi.turn > 0.0f ? gi.speed * scale / (gi.turn * 0.017453292519943295f) : 1e9f;
}

// Which way to turn for a goal `err` degrees off the heading (left +). A turn in progress goes on until what is left is what the
// easing back to straight still turns (`brake`); a new one starts past kStartTurnDeg. A goal inside the turn's own circle cannot be
// reached by turning toward it: the dragon walks on until the goal is outside, then comes round.
inline int choose_variant(int now, float err, float brake, float side_dist_left, float side_dist_right, float radius) {
    int v = now;
    if (v != 0 && err * float(v) <= brake) v = 0;
    if (v == 0 && std::fabs(err) > kStartTurnDeg + 1.5f * brake) v = err > 0.0f ? 1 : -1;
    if (v != 0) {
        const float d = v > 0 ? side_dist_left : side_dist_right;
        if (d < radius * (v == now ? 0.85f : 1.0f)) v = 0;
    }
    return v;
}

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// One step of `dt` seconds. Goto: toward the goal in the order's gait, Arrived within reach of it (the speed is left to die down
// with the next steps' None). Face: turns toward the point nearly on the spot, Arrived once it faces it. Back: straight back, no
// turn, until the caller stops ordering it. None: slows to a stop, Arrived once it stands. A change between forward and back
// passes through a stop.
template <class Terrain>
SteerResult move_step(SteerState& s, Mover& m, const Order& o, float dt, Terrain& t, const SteerParams& base, float scale) {
    using Kind = Order::Kind;
    Gait g = m.gait;
    bool driven = false;   // the order moves it this step (not braking out of the other direction)
    if ((o.kind == Kind::Goto || o.kind == Kind::Face) && s.speed >= 0.0f) {
        g = o.kind == Kind::Goto && o.gait == Gait::Gallop ? Gait::Gallop : Gait::Walk;
        driven = true;
    } else if (o.kind == Kind::Back && s.speed <= 0.0f) {
        g = Gait::Back;
        driven = true;
    }
    if (g == Gait::Stand) return SteerResult::Arrived;
    const GaitInfo& gi = info(g);
    if (driven) {
        m.facing = o.kind == Kind::Face;
        const bool absolute = !m.facing && o.kind == Kind::Goto && o.speed_abs > 0.0f && gi.speed * scale * kPace > 0.0f;
        m.speed_mul = m.facing ? 1.0f : absolute ? clampf(o.speed_abs / (gi.speed * scale * kPace), 0.5f, kSpeedMulMax) : clampf(o.speed_mul, 0.5f, 2.5f);
        m.turn_full = m.facing ? clampf(o.face_rate, 10.0f, 360.0f) : gi.turn * clampf(o.turn_mul, 0.5f, absolute ? kTurnMulMax : 4.0f);
        m.turn_floor = m.facing ? 0.0f : clampf(o.turn_floor, 0.0f, 1.0f);
    }
    const float gs = gi.speed * scale * kPace * m.speed_mul;
    SteerParams p = base;
    p.walk_speed = gs;
    p.turn_rate = m.turn_full > 0.0f ? m.turn_full : base.turn_rate;
    p.pivot_back = -gi.pivot * scale;
    p.arrive = driven && o.kind == Kind::Goto && o.arrive > 0.0f ? o.arrive : std::fmax(base.arrive, 0.12f * turn_radius(g, scale));
    // Slowing down takes kSlowDownS from the speed it is at, not from the speed of the gait it is changing to: a gallop
    // that turns to a walk at the goal must not coast past it (at the bigger scale the gallop is 15 blocks a second).
    const float accel = std::fmax(base.accel, gs / kSpeedUpS);
    const float decel = std::fmax(base.decel, std::fmax(gs, std::fabs(s.speed)) / kSlowDownS);
    const float curve_rate = gi.turn > 0.0f ? base.turn_accel / gi.turn : 4.0f;   // of the arc a second

    float want_speed = 0.0f, err = 0.0f;
    int want_variant = 0;
    bool arrived = false;
    if (driven && g == Gait::Back) {
        want_speed = -gs;
    } else if (driven) {
        const float dx = o.gx - s.x, dy = o.gy - s.y;
        const float dist = std::sqrt(dx * dx + dy * dy);
        const float brake = m.curve * wrap180(yaw_to(dx, dy) - s.yaw) > 0.0f ? 0.5f * std::fabs(m.curve) * std::fabs(s.turn) / curve_rate : 0.0f;
        if (m.facing) {
            err = dist > 0.01f ? wrap180(yaw_to(dx, dy) - s.yaw) : 0.0f;
            arrived = std::fabs(err) <= kFaceDone;
            if (!arrived) {
                want_variant = choose_variant(m.variant, err, brake, 1e9f, 1e9f, 0.0f);
                want_speed = kFaceSpeed * gs;
            }
        } else {
            arrived = dist <= p.arrive;
            if (!arrived) {
                err = wrap180(yaw_to(dx, dy) - s.yaw);
                const float r = s.yaw * 0.017453292519943295f, fx = -std::sin(r), fy = std::cos(r);
                const float radius = m.turn_full > 0.0f ? gs / (m.turn_full * 0.017453292519943295f) : 1e9f;
                // the centres of the two turn circles: beside the point the dragon turns about
                const float px = s.x + fx * gi.pivot * scale, py = s.y + fy * gi.pivot * scale;
                const float lx = px - fy * radius, ly = py + fx * radius, rx = px + fy * radius, ry = py - fx * radius;
                const float dl = std::sqrt((o.gx - lx) * (o.gx - lx) + (o.gy - ly) * (o.gy - ly));
                const float dr = std::sqrt((o.gx - rx) * (o.gx - rx) + (o.gy - ry) * (o.gy - ry));
                want_variant = choose_variant(m.variant, err, brake, dl, dr, radius);
                // straight on passes the goal within reach: no last flick of a turn clip before the stop
                const bool passes = m.variant == 0 && std::fabs(err) < 60.0f && dist * std::fabs(std::sin(err * 0.017453292519943295f)) < 0.8f * p.arrive;
                if (passes) want_variant = 0;
                want_speed = std::fmin(gs, std::fmax(0.15f, std::sqrt(2.0f * decel * (dist - p.arrive))));
                if (o.pivot && !passes && (std::fabs(err) > kPivotAlways || (want_variant == 0 && std::fabs(err) > kPivotInside))) m.pivoting = true;
                if (m.pivoting) {   // past the circle's say: it turns to the goal, and ends once the turn has eased out
                    want_variant = choose_variant(m.variant, err, brake, 1e9f, 1e9f, 0.0f);
                    if (want_variant == 0 && std::fabs(m.curve) < 0.05f) m.pivoting = false;
                    want_speed = std::fmin(want_speed, kFaceSpeed * gs);
                }
                if (m.pinned_s > 0.0f) {   // blocked: it turns toward the goal on the spot, creeping, whatever the arc would ask
                    want_variant = err > kStartTurnDeg ? 1 : err < -kStartTurnDeg ? -1 : 0;
                    want_speed = std::fmin(want_speed, kFaceSpeed * gs);
                }
            }
        }
    }
    if (!driven || arrived || m.facing || g == Gait::Back || !o.pivot) m.pivoting = false;
    const bool pinned = driven && !m.facing && g != Gait::Back && !arrived && (m.pinned_s > 0.0f || m.pivoting);
    m.gait = g;
    m.variant = want_variant;
    m.stopping = !driven || arrived;
    m.braking = std::fabs(want_speed) < std::fabs(s.speed);
    s.speed = approach(s.speed, want_speed, (std::fabs(want_speed) > std::fabs(s.speed) ? accel : decel) * dt);
    m.curve = approach(m.curve, float(want_variant), curve_rate * dt);
    // the arc is the order's: the turn rate goes with the speed. A Face turns at its own rate, whatever the creep.
    // With a turn floor a dragon heading for a goal turns at that part of the rate even while it is still speeding up from a stand.
    const bool floored = driven && !arrived && g != Gait::Back && m.turn_floor > 0.0f;
    s.turn = m.facing ? m.curve * m.turn_full
             : pinned ? m.curve * clampf(m.turn_full, kPinnedTurnMin, kPinnedTurnMax)
             : (s.speed > 0.0f || floored) ? m.curve * m.turn_full * std::fmax(floored ? m.turn_floor : 0.0f, std::fmin(kRateMax, s.speed / gs))
             : 0.0f;
    const float old_yaw = s.yaw;
    s.yaw = wrap180(s.yaw + s.turn * dt);

    SteerResult res;
    if (s.speed < 0.0f) {   // straight back: no way round, a blocked way stops it
        const float r = s.yaw * 0.017453292519943295f, step = s.speed * dt;
        const float nx = s.x - std::sin(r) * step, ny = s.y + std::cos(r) * step;
        const auto gr = body_ground(t, nx, ny, s.yaw, p);
        if (gr && slope_ok(gr->top - s.z, p)) {
            s.x = nx;
            s.y = ny;
            s.z = gr->top;
            stand_on(s, support_height(t, nx, ny, gr->centre, p, held_by(s)));
            res = SteerResult::Moved;
        } else {
            s.speed = 0.0f;
            res = SteerResult::Blocked;
        }
    } else {
        res = steer_move(s, old_yaw, s.speed * dt, (err >= 0.0f ? 1.0f : -1.0f), dt, t, p);
        if (res == SteerResult::Turning) res = SteerResult::Moved;   // a slow step is still a step
        m.pinned_s = res == SteerResult::Blocked && driven && !m.facing ? kPinnedHoldS : std::fmax(0.0f, m.pinned_s - dt);
        if (res == SteerResult::Blocked && m.facing) res = SteerResult::Moved;   // a turn on the spot is never blocked: the yaw has turned
    }
    if (m.stopping && s.speed == 0.0f && (!m.facing || std::fabs(m.curve) < 0.02f)) {   // it stands
        m.gait = Gait::Stand;
        m.curve = 0.0f;
        m.variant = 0;
        m.braking = false;
        m.facing = false;
        s.turn = 0.0f;
        return res == SteerResult::Blocked ? res : SteerResult::Arrived;
    }
    if (arrived) return SteerResult::Arrived;
    return res;
}

// An attack's wind-up: the standing body turns toward (x, y) at `rate` degrees a second at most, eased in and out
// (`turn` is the caller's, degrees a second; 0 to start with). The feet do not step: the rates are low.
inline void face_step(SteerState& s, float& turn, float x, float y, float rate, float dt) {
    const float dx = x - s.x, dy = y - s.y;
    const float err = dx * dx + dy * dy > 0.01f ? wrap180(yaw_to(dx, dy) - s.yaw) : 0.0f;
    const float want = clampf(4.0f * err, -rate, rate);
    turn = approach(turn, want, 300.0f * dt);
    s.yaw = wrap180(s.yaw + turn * dt);
}

// ---- client: the clips

struct Play {
    bool play = false;
    const char* clip = "";
    float start_ms = 0.0f;
    float fade_ms = 0.0f;
};

// What to start for the pick `to` while the body plays `cur_clip` at `cur_ms`. Nothing when it plays already. Between the clips of
// one gait the new clip starts at the old one's time (one cycle and foot timing per gait: the phase is kept); any other change
// starts the clip at its start. The idle is started only out of a walk clip: a clip the brain plays (asleep, an attack) is left.
inline Play switch_clip(Pick to, const char* cur_clip, float cur_ms, bool pet = false) {
    Play out;
    const char* want = clip_of(to, pet);
    if (std::strcmp(want, cur_clip) == 0) return out;
    const Gait cur = gait_of_clip(cur_clip);
    if (to.gait == Gait::Stand && cur == Gait::Stand) return out;
    out.play = true;
    out.clip = want;
    const bool same = to.gait != Gait::Stand && cur == to.gait;
    out.start_ms = same ? cur_ms : 0.0f;
    out.fade_ms = same ? kVariantFadeMs : kGaitFadeMs;
    return out;
}

// The playback rate of a walk clip for a dragon seen moving at `speed` blocks a second.
inline float clip_rate(Gait g, float speed, float scale, float rate_max = kRateMax) {
    const float gs = info(g).speed * scale * kPace;
    if (!(gs > 0.0f)) return 1.0f;
    const float r = std::fabs(speed) / gs;
    return r < kRateMin ? kRateMin : (r > rate_max ? rate_max : r);
}

// Not sent: the pick goes to the clients in `draconix:state` (state.hpp).
struct MoveMsg {
    int64_t id;
    uint8_t gait;
    int8_t variant;
    uint8_t reserved[6];
};
static_assert(sizeof(MoveMsg) == 16, "MoveMsg layout");

}  // namespace dragon::move
