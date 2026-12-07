// draconix: how the pet dragon follows its owner. No game access: the goal, the gait, the speeds, the
// catch-up and the regeneration, so they can be tested alone. The boss's mover (move.hpp) does the walking; this decides what it is
// ordered. The follow distances are the game's (cube::CompanionBehavior: it sets off beyond 4 blocks, runs beyond 8), the speeds are
// the pet's own (a player walks 6 blocks a second and runs 12: the boss's gait at the pet's scale would be left behind).
#pragma once
#include <cmath>
#include <cstdint>

#include "../move.hpp"

namespace dragon::pet {

constexpr const char* kChannel = "draconix:pet";   // server -> clients: a state::StateMsg per pet (id, owner in `target`, the walk pick)

constexpr float kFollowStart = 4.0f;    // the game's: farther than this from its owner, it sets off
constexpr float kGoalShort = 3.0f;      // its goal is this far short of the owner, on the line to them
constexpr float kStopWithin = 3.75f;    // it walks on until this near (the game's pet stops at 4 and sets off again at 4: it would stutter);
                                        // above the goal's 3 by more than the mover's arrival radius (0.5), or it would stand "on its way" and count as stuck
constexpr float kFollowArrive = 0.5f;   // blocks from that goal that count as there, at any size and gait: kGoalShort + this stays inside kStopWithin, so it never halts short and sets off again
constexpr float kGallopBeyond = 8.0f;   // the game's run distance
constexpr float kGallopUntil = 6.0f;    // it falls back to a walk this near (no flicker at 8)
constexpr float kWalkSpeed = 6.0f;      // blocks a second: the owner's walk (cube::World update, speed 6)
constexpr float kSprintSpeed = 12.0f;   // never faster than a player's sprint (the game's 6 blocks a second x 2), however far behind it is
constexpr float kGallopSpeed = kSprintSpeed;
constexpr float kFightLeash = 200.0f;   // farther than this from its owner it drops a fight and goes back to them (the game's 200, where it brings a companion to its owner)
constexpr float kMaxStep = 0.75f;       // blocks a tick, whatever the speed: a slow frame must not carry it through a wall
constexpr float kLostBeyond = 200.0f;   // the last resort: farther than this (its owner travelled or respawned) it is put beside them at once
constexpr float kCutOffBeyond = 16.0f;  // the last resort: nearer than this it never teleports, it waits for its owner
constexpr float kCutOffS = 20.0f;       // ...farther, this long without getting closer to its owner and it is put beside them
constexpr float kBuriedAbove = 24.0f;   // a pet this far above or below its owner when it is placed is not where they are: put beside them
constexpr float kCutOffGain = 1.0f;     // blocks toward its owner that count as getting closer
constexpr float kGallopEndSpeed = 1.0f; // blocks a second: it falls back to a walk only once it has nearly stopped (the walk's braking would be too weak)
constexpr float kStopSpeed = 0.3f;      // blocks a second: slower than this, inside kStopWithin, it stands
constexpr float kStuckS = 3.0f;         // this long on foot without getting anywhere and it tries the air
constexpr float kStuckMove = 1.0f;      // blocks it must cover in that time to count as getting somewhere
constexpr float kBesideOwner = 2.0f;    // blocks behind the owner where it is put down
constexpr float kGameHpMultiplier = 100.0f;   // cube::DefaultHealthMultiplier: what the game's companion setup (initCompanion) gives a Dragon pet every time it builds one
constexpr float kHpMultiplier = 2.0f;         // the pet has twice the hp the game gives its level, on the game's own curve, red and black alike
constexpr float kRegenPerS = 0.1f;      // the game's companion rule: a tenth of its max hp a second (cube::CompanionBehavior::Update)
constexpr float kWalkRateMax = 3.0f;    // no clip plays faster than three times its speed; past what this covers it shows the gallop
constexpr float kGallopRateMax = 2.0f;  // the gallop clip is sped up at most 2x, at the smallest dragon...
constexpr float kGallopRateUntil = 10.0f / 3.0f;  // ...falling with its size to 1x (never sped up) at this many times the smallest length (level 70: 10 blocks against 3)
constexpr float kGallopSlide = 1.75f;   // at its fastest the gallop may cover this much more ground than its feet do
constexpr float kWalkBackShare = 0.8f;  // slowing down, the walk clip comes back under this part of the speed the gallop clip started at (no flicker)
constexpr float kTurnBoost = 1.25f;     // it may turn a bit faster than the arc of its clips at its speed
constexpr float kMaxTurnRadius = 5.0f;  // no turn is wider than this, blocks (the feet slide more the bigger the body, since the clips were
                                        // baked for the arc of their own size)
constexpr float kTurnFloor = 0.5f;      // it turns at least this part of its full rate at once, without first speeding up
constexpr float kGroundAccel = 80.0f;   // on foot it reaches its speed at once, as a player does: blocks a second per second, 0.15 s to a sprint
constexpr float kGroundDecel = 80.0f;   // and stops as fast; it also holds its speed until about a block from its goal, so it keeps pace with a walking owner

// The max hp multiplier a Dragon pet is given, for the `game` multiplier the game wrote at the build: twice it, whatever it is. The game writes 100 times
// (1 + half the owner's Pet Taming bonus) (initCompanion), so a skilled owner's pet is above 100, and the doubling must keep that bonus. A rebuild writes the game's
// value again; the caller must not raise a value it has raised itself (main.cpp pet_raise_hp remembers what it wrote).
inline float raised_hp_multiplier(float game) {
    return (game > 0.0f && game < 1.0e6f) ? game * kHpMultiplier : game;
}

// The ground speed at which a gait's planted feet stay put with its clip at rate 1 (kPace is not in it: that is ground covered beyond the clip).
inline float foot_speed(move::Gait g, float scale) { return move::info(g).speed * scale; }

// The fastest it goes on the ground at this size: the gallop's stride at its fastest clip, with the slide it is allowed, never past a player's sprint. A small
// dragon has a short stride (6.53 b/s for the hatchling); from level 30 the sprint is the limit. The ground speed does not depend on the clip's rate.
constexpr float kGroundRateMax = 3.0f;
inline float top_speed(float scale) { return std::fmin(foot_speed(move::Gait::Gallop, scale) * kGroundRateMax * kGallopSlide, kSprintSpeed); }

// The most the gallop clip is sped up at this size: kGallopRateMax at the smallest (`base` is the smallest size's scale), 1 from kGallopRateUntil times it, between linear.
inline float gallop_rate_max(float scale, float base) {
    if (!(base > 0.0f)) return 1.0f;
    const float k = (scale / base - 1.0f) / (kGallopRateUntil - 1.0f);
    return kGallopRateMax + (1.0f - kGallopRateMax) * (k < 0.0f ? 0.0f : (k > 1.0f ? 1.0f : k));
}

// A walk or a gallop to (gx, gy) at the pet's own speed (6 or 12 blocks a second, or `speed` when above 0), never past top_speed, the arc kept the size the
// clip's has at this scale.
inline move::Order goto_order(bool gallop, float gx, float gy, float scale, float speed = 0.0f) {
    const move::Gait g = gallop ? move::Gait::Gallop : move::Gait::Walk;
    const float ordered = std::fmin(speed > 0.0f ? speed : gallop ? kGallopSpeed : kWalkSpeed, top_speed(scale));
    const float own = move::info(g).speed * scale * move::kPace;   // the gait's speed at this scale
    move::Order o;
    o.kind = move::Order::Kind::Goto;
    o.gait = g;
    o.speed_abs = ordered;
    // The clip's arc at this size (times the boost), but no wider than kMaxTurnRadius: the radius is speed / turn rate, so the rate that gives it is
    // ordered / (radius in radians) degrees a second, a share of the gait's baked turn.
    const float tight = move::info(g).turn > 0.0f ? ordered / (kMaxTurnRadius * 0.017453292519943295f * move::info(g).turn) : 1.0f;
    o.turn_mul = own > 0.0f ? std::fmax(kTurnBoost * ordered / own, tight) : 1.0f;
    o.turn_floor = kTurnFloor;
    o.pivot = true;
    o.gx = gx;
    o.gy = gy;
    return o;
}

struct Follow {
    bool moving = false;
    bool gallop = false;
    float window_t = 0.0f;   // seconds since the window started
    float wx = 0.0f, wy = 0.0f;
    bool have_window = false;
};

enum class Act : uint8_t { Stand, Go };

struct Decision {
    Act act = Act::Stand;
    move::Order order;   // Stand: kind None; Go: Goto, with the pet's speed and an arc the size the clip's has at that scale
    bool stuck = false;  // Go: its walk has got nowhere for kStuckS: time to try the air
};

// The one rule that teleports a pet: it is too far to come back, or cut off from its owner.
struct Strand {
    float t = 0.0f;      // seconds without getting closer
    float gain = 0.0f;   // blocks covered toward its owner in that time, net: going to and fro adds up to nothing
    float x = 0.0f, y = 0.0f, z = 0.0f;
    bool seen = false;
};

// One tick, the pet at (px, py, pz) and its owner at (ox, oy, oz). `busy`: it is fighting or hatching, and is left alone. True: put it beside its owner.
inline bool strand_step(Strand& s, float px, float py, float pz, float ox, float oy, float oz, bool busy, float dt) {
    const float dx = ox - px, dy = oy - py, dz = oz - pz, dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (busy || dist <= kCutOffBeyond) {
        s = Strand{};
        return false;
    }
    if (dist > kLostBeyond) return true;
    if (s.seen) s.gain += ((px - s.x) * dx + (py - s.y) * dy + (pz - s.z) * dz) / dist;
    s.x = px;
    s.y = py;
    s.z = pz;
    s.seen = true;
    if (s.gain >= kCutOffGain) {
        s.gain = 0.0f;
        s.t = 0.0f;
        return false;
    }
    s.t += dt;
    return s.t >= kCutOffS;
}

// One tick: the pet at (px, py) moving at `speed` (blocks a second) and its owner at (ox, oy), blocks in one frame, `dt` seconds. Horizontal distances
// only: the pet is on the ground. It stops ordering a walk only once it is inside kStopWithin AND has nearly stopped: set Go until then, so the
// mover brakes onto its goal (stopping the order at 3.75 blocks from a gallop of 15 would let it slide on to 0.7 blocks from the owner).
// `extra`: blocks added to all its distances for its size (growth.hpp follow_extra).
inline Decision follow_step(Follow& f, float px, float py, float ox, float oy, float dt, float scale, float speed = 0.0f, float extra = 0.0f) {
    Decision d;
    const float dx = ox - px, dy = oy - py;
    const float dist = std::sqrt(dx * dx + dy * dy);
    const float goal_short = kGoalShort + extra;
    if (!f.moving && dist > kFollowStart + extra) f.moving = true;
    if (f.moving && dist <= kStopWithin + extra && std::fabs(speed) < kStopSpeed) f.moving = false;
    if (!f.moving) {
        f.gallop = false;
        f.have_window = false;
        return d;
    }
    if (dist > kGallopBeyond + extra) f.gallop = true;
    else if (dist < kGallopUntil + extra && std::fabs(speed) < kGallopEndSpeed) f.gallop = false;   // not while it is still running: the gallop's braking is the faster one
    // stuck: no way through, or the owner in the air over a cliff: it has covered less than kStuckMove in kStuckS
    if (!f.have_window) {
        f.have_window = true;
        f.wx = px;
        f.wy = py;
        f.window_t = 0.0f;
    } else {
        f.window_t += dt;
        const float mx = px - f.wx, my = py - f.wy;
        if (mx * mx + my * my >= kStuckMove * kStuckMove) {
            f.wx = px;
            f.wy = py;
            f.window_t = 0.0f;
        } else if (f.window_t >= kStuckS) {
            f.wx = px;
            f.wy = py;
            f.window_t = 0.0f;
            d.stuck = true;
        }
    }
    const float k = dist > goal_short ? goal_short / dist : 1.0f;   // the goal: goal_short short of the owner on the line to them; inside it, where it is
    d.order = goto_order(f.gallop, dist > goal_short ? ox - dx * k : px, dist > goal_short ? oy - dy * k : py, scale);
    d.order.arrive = kFollowArrive;
    d.act = Act::Go;
    return d;
}

// Where a pet that was left behind is put down: kBesideOwner behind the owner (a creature faces (-sin yaw, cos yaw)).
inline void beside_owner(float ox, float oy, float owner_yaw_deg, float& x, float& y) {
    const float r = owner_yaw_deg * 0.017453292519943295f;
    x = ox + std::sin(r) * kBesideOwner;
    y = oy - std::cos(r) * kBesideOwner;
}

// A block a body can be in: air, water or leaves (a block kind, -1 for a column that is not loaded).
inline bool open_kind(int kind) { return kind == 0 || kind == 2 || kind == 8; }

// Placing a pet: its own place is no use when the ground scan from over it would start inside terrain and its owner (dx, dy, dz away) is far.
// So it is on world entry, where the pet is still at height 0 after the game has put its owner on the surface.
inline bool own_place_lost(int scan_start_kind, float dx, float dy, float dz) {
    return !open_kind(scan_start_kind) && dx * dx + dy * dy + dz * dz > kCutOffBeyond * kCutOffBeyond;
}

// A pet the game put inside terrain (its own block is solid, or it is high over its owner under a roof: a den's cave under the hill): it
// is not seen, so it is put beside its owner at once, whatever the distance. `own_kind` is the block kind at the pet's place, `dz` its height
// over the owner.
inline bool own_place_buried(int own_kind, float dz) {
    return (own_kind >= 0 && !open_kind(own_kind)) || dz > kBuriedAbove || dz < -kBuriedAbove;
}

// The hp after `dt` seconds of the game's regeneration; `max_hp` is the creature's own (Creature::maxHp). Never above the max, none for a
// dead pet (the game's 20 s return fills it) or a pet at or above its max.
inline float regen_hp(float hp, float max_hp, float dt) {
    if (!(hp > 0.0f) || !(max_hp > 0.0f) || hp >= max_hp) return hp;
    const float next = hp + max_hp * kRegenPerS * dt;
    return next > max_hp ? max_hp : next;
}

// Whether the regeneration runs this tick. In the game it lives in CompanionBehavior, behind CombatBehavior in the pet's sequence, and that
// returns true (so the sequence stops) while the pet has a target: a pet heals only when it is not fighting. A pet that has given up on a target
// it cannot reach (`pause_s` still running) is following its owner again, as the game's CombatBehavior then returns false.
inline bool regen_runs(bool has_target, float pause_s) {
    return !has_target || pause_s > 0.0f;
}

// The rate that keeps the feet on the ground at `speed`, within what the clip can show.
inline float foot_rate(move::Gait g, float speed, float scale, float base) {
    const float foot = foot_speed(g, scale);
    if (!(foot > 0.0f)) return 1.0f;
    return move::clampf(std::fabs(speed) / foot, move::kRateMin, g == move::Gait::Gallop ? gallop_rate_max(scale, base) : kWalkRateMax);
}

// The clip shown for a moving pet comes from how fast it really goes, not from the order: an order for a walk while it is still braking from a gallop
// would show the walk clip at 12 blocks a second. `fast` is the caller's, the gallop clip being on. `braking`: it is slowing down, so
// the gallop clip stays on until the idle takes over, with no flash of the walk in the 0.15 s a stop takes.
inline move::Pick shown_pick(move::Pick p, float speed, float scale, bool& fast, bool braking = false) {
    if (p.gait != move::Gait::Walk && p.gait != move::Gait::Gallop) {
        fast = false;
        return p;
    }
    const float top = kWalkRateMax * foot_speed(move::Gait::Walk, scale), a = std::fabs(speed);
    if (a >= top) fast = true;
    else if (a < kWalkBackShare * top && !braking) fast = false;
    p.gait = fast ? move::Gait::Gallop : move::Gait::Walk;
    return p;
}

// The colour a pet item names: 0 red, 1 black.
inline uint8_t colour_of_material(int material) { return material == 1 ? 1 : 0; }

}  // namespace dragon::pet
