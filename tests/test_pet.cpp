// draconix: how the pet follows its owner (src/egg/pet.hpp) with the boss's mover at the pet's scale
// and the pet's own speeds. No game.
#include "doctest.h"

#include <cmath>

#include "walk.hpp"
#include "egg/growth.hpp"
#include "egg/pet.hpp"
#include "egg/ride.hpp"
#include "egg/ride_camera.hpp"
#include "egg/ride_fly.hpp"
#include "egg/seat.hpp"

using namespace dragon;
using namespace dragon::pet;

namespace {

constexpr float kScale = 0.0158f;   // pet_scale
constexpr float kGrown = kScale * 7.0f / 3.0f;   // the size planned for level 40 (7 blocks long): the first whose stride reaches the 15 blocks a second
constexpr float kDt = 0.02f;

struct Plain {
    Ground operator()(float, float) {
        Ground g;
        g.ok = true;
        g.top = 10.0f;
        return g;
    }
};

SteerParams pet_params() {
    SteerParams p;
    p.body_length = kScale * 190.0f;
    p.leg_height = 0.25f * p.body_length;
    p.accel = kGroundAccel;
    p.decel = kGroundDecel;
    return p;
}

float dist(float ax, float ay, float bx, float by) { return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by)); }

struct Run {
    SteerState s;
    move::Mover m;
    Follow f;
    float t = 0, max_speed = 0, seen_gallop_s = 0, seen_walk_s = 0;
    int catch_ups = 0;
    float scale;
    explicit Run(float size = kGrown) : scale(size) { s.z = 10.0f; }
    float closest = 1e9f;
    // One tick with the owner at (ox, oy).
    Act step(float ox, float oy) {
        Plain terrain;
        const Decision d = follow_step(f, s.x, s.y, ox, oy, kDt, scale, s.speed);
        if (d.stuck) ++catch_ups;
        move::move_step(s, m, d.order, kDt, terrain, pet_params(), scale);
        t += kDt;
        max_speed = std::fmax(max_speed, std::fabs(s.speed));
        closest = std::fmin(closest, dist(s.x, s.y, ox, oy));
        if (m.gait == move::Gait::Gallop) seen_gallop_s += kDt;
        if (m.gait == move::Gait::Walk) seen_walk_s += kDt;
        return d.act;
    }
};

}  // namespace

TEST_CASE("pet: a big dragon stops from the gallop to the idle once, without setting off again") {
    for (const float scale : {kScale, 0.0474f, 0.0685f}) {   // levels 1, 65 and 100
        CAPTURE(scale);
        Run r(scale);
        bool fast = false, stopping = false;
        int restarts = 0, walk_flashes = 0;
        move::Gait last = move::Gait::Stand;
        for (int i = 0; i < int(5.0f / kDt); ++i) {
            r.step(0.0f, 14.0f);
            const move::Gait g = shown_pick(move::pick_of(r.s, r.m, scale), r.s.speed, scale, fast, r.m.braking).gait;
            if (stopping && g != move::Gait::Stand) ++restarts;
            if (last == move::Gait::Gallop && g == move::Gait::Walk) ++walk_flashes;
            if (last != move::Gait::Stand && g == move::Gait::Stand) stopping = true;
            last = g;
        }
        CHECK(stopping);
        CHECK(restarts == 0);
        CHECK(walk_flashes == 0);
        CHECK(dist(r.s.x, r.s.y, 0.0f, 14.0f) <= kStopWithin);
        CHECK_FALSE(r.f.moving);
    }
}

TEST_CASE("pet: on foot it reaches its speed at once and holds a walking owner's pace") {
    Run r(kGrown);
    float ox = 0.0f;
    const float oy = 20.0f;   // ahead of it, so it sets off at a gallop
    r.s.yaw = 0.0f;
    for (int i = 0; i < int(0.2f / kDt); ++i) r.step(ox, oy);
    CHECK(r.s.speed >= top_speed(kGrown) - 0.01f);   // a fifth of a second from a stand

    Run w(kGrown);
    float walker = 8.0f;
    for (int i = 0; i < int(3.0f / kDt); ++i) {   // settles behind an owner walking straight on
        walker += kWalkSpeed * kDt;
        w.step(0.0f, walker);
    }
    float lo = 1e9f, hi = 0.0f;
    for (int i = 0; i < int(4.0f / kDt); ++i) {
        walker += kWalkSpeed * kDt;
        w.step(0.0f, walker);
        lo = std::fmin(lo, w.s.speed);
        hi = std::fmax(hi, w.s.speed);
    }
    CHECK(lo >= kWalkSpeed - 0.3f);   // no surging and easing off
    CHECK(hi <= kWalkSpeed + 0.3f);
}

TEST_CASE("pet: it sets off beyond 4 blocks and stops within 3.75") {
    Follow f;
    CHECK(follow_step(f, 0, 0, 3.5f, 0, kDt, kScale).act == Act::Stand);   // inside the game's follow distance: it stays
    CHECK(follow_step(f, 0, 0, 4.2f, 0, kDt, kScale).act == Act::Go);
    CHECK(follow_step(f, 0, 0, 3.8f, 0, kDt, kScale).act == Act::Go);       // set off: it walks on, no stutter at 4
    CHECK(follow_step(f, 0, 0, 3.7f, 0, kDt, kScale).act == Act::Stand);
    CHECK(follow_step(f, 0, 0, 3.9f, 0, kDt, kScale).act == Act::Stand);   // stopped: it stays until beyond 4 again
}

TEST_CASE("pet: inside the stop distance but still fast it keeps its order, with the goal where it is, so it brakes")  {
    Follow f;
    follow_step(f, 0, 0, 12.0f, 0, kDt, kScale);   // set off
    const Decision d = follow_step(f, 9.0f, 0.0f, 12.0f, 0, kDt, kScale, 9.0f);   // 3 blocks off, at 9 blocks a second
    CHECK(d.act == Act::Go);
    CHECK(d.order.gx == doctest::Approx(9.0f));
    CHECK(d.order.gy == doctest::Approx(0.0f));
    CHECK(follow_step(f, 9.0f, 0.0f, 12.0f, 0, kDt, kScale, 0.1f).act == Act::Stand);   // slow enough: it stands
}

TEST_CASE("pet: the goal is on the line to the owner, 3 blocks short of them") {
    Follow f;
    const Decision d = follow_step(f, 1.0f, 2.0f, 11.0f, 2.0f, kDt, kScale);
    REQUIRE(d.act == Act::Go);
    CHECK(d.order.kind == move::Order::Kind::Goto);
    CHECK(d.order.gx == doctest::Approx(8.0f));
    CHECK(d.order.gy == doctest::Approx(2.0f));
}

TEST_CASE("pet: a walk to 8 blocks, a gallop beyond, back to a walk inside 6") {
    Follow f;
    Decision d = follow_step(f, 0, 0, 7.0f, 0, kDt, kGrown);
    CHECK(d.order.gait == move::Gait::Walk);
    CHECK(d.order.speed_abs == doctest::Approx(kWalkSpeed));
    d = follow_step(f, 0, 0, 9.0f, 0, kDt, kGrown);
    CHECK(d.order.gait == move::Gait::Gallop);
    CHECK(d.order.speed_abs == doctest::Approx(kGallopSpeed));
    d = follow_step(f, 0, 0, 7.0f, 0, kDt, kGrown);   // no flicker between 6 and 8
    CHECK(d.order.gait == move::Gait::Gallop);
    d = follow_step(f, 0, 0, 5.5f, 0, kDt, kGrown);
    CHECK(d.order.gait == move::Gait::Walk);
    CHECK(kGallopSpeed == doctest::Approx(12.0f));   // the owner's sprint
}

TEST_CASE("pet: the arc is the clip's at that scale, tightened by the turn boost") {
    Follow f;
    const Decision d = follow_step(f, 0, 0, 9.0f, 0, kDt, kScale);
    const float own = move::info(move::Gait::Gallop).speed * kScale * move::kPace;
    CHECK(d.order.turn_mul == doctest::Approx(kTurnBoost * top_speed(kScale) / own));
}

TEST_CASE("stride: the top speed is the gallop's at three times its clip with 75% slide, up to the speeds it was given") {
    CHECK(top_speed(kScale) == doctest::Approx(78.7f * kScale * 3.0f * 1.75f));
    CHECK(top_speed(kScale) == doctest::Approx(6.53f).epsilon(0.01));
    CHECK(goto_order(true, 0, 10, kScale).speed_abs == doctest::Approx(top_speed(kScale)));   // the hatchling's gallop
    CHECK(goto_order(false, 0, 10, kScale).speed_abs == doctest::Approx(kWalkSpeed));         // its walk order: 6 is within its stride now
    CHECK(goto_order(true, 0, 10, kScale * 5.0f / 3.0f).speed_abs < kSprintSpeed);            // level 20: still short of the sprint
    CHECK(goto_order(true, 0, 10, kScale * 6.0f / 3.0f).speed_abs == doctest::Approx(kSprintSpeed));   // level 30: at the cap
    CHECK(goto_order(true, 0, 10, kGrown).speed_abs == doctest::Approx(kSprintSpeed));
    CHECK(goto_order(false, 0, 10, kGrown).speed_abs == doctest::Approx(kWalkSpeed));
    CHECK(goto_order(true, 0, 10, kScale * 13.0f / 3.0f, 30.0f).speed_abs == doctest::Approx(kSprintSpeed));   // level 100: an order above the sprint is cut to it
}

TEST_CASE("stride: a hatchling after a running owner stays at its top speed and is not called stuck") {
    Run r(kScale);
    float ox = 5.0f;
    for (int i = 0; i < 50 * 20; ++i) {
        ox += 12.0f * kDt;
        r.step(ox, 0.0f);
    }
    CHECK(r.max_speed <= top_speed(kScale) + 0.05f);
    CHECK(r.max_speed >= top_speed(kScale) - 0.2f);
    CHECK(r.catch_ups == 0);
}

TEST_CASE("teleport: distance alone only moves it past 200 blocks, and it is put behind its owner") {
    Follow f;
    CHECK(follow_step(f, 0, 0, 150.0f, 0, kDt, kScale).act == Act::Go);
    Strand near, far;
    CHECK_FALSE(strand_step(near, 0, 0, 0, 199.0f, 0, 0, false, kDt));
    CHECK(strand_step(far, 0, 0, 0, 201.0f, 0, 0, false, kDt));
    float x = 0, y = 0;
    beside_owner(10.0f, 5.0f, 0.0f, x, y);   // facing north (+y): behind is south
    CHECK(x == doctest::Approx(10.0f).epsilon(0.001));
    CHECK(y == doctest::Approx(5.0f - kBesideOwner));
    beside_owner(10.0f, 5.0f, 90.0f, x, y);   // facing west (-x): behind is east
    CHECK(x == doctest::Approx(10.0f + kBesideOwner));
    CHECK(y == doctest::Approx(5.0f).epsilon(0.001));
}

TEST_CASE("pet: no progress on foot for 3 s reports stuck and keeps its order; progress restarts the window") {
    Follow f;
    float t = 0;
    Decision d;
    for (; t < 10.0f && !d.stuck; t += kDt) d = follow_step(f, 0, 0, 12.0f, 0, kDt, kScale);   // it never moves
    CHECK(d.stuck);
    CHECK(d.act == Act::Go);
    CHECK(t == doctest::Approx(kStuckS).epsilon(0.05));
    // moving 1 block every 2 s: never stuck
    Follow g;
    float x = 0;
    bool stuck = false;
    for (int i = 0; i < 2000 && !stuck; ++i) {
        if (i % 100 == 99) x += 1.2f;
        stuck = follow_step(g, x, 0, 60.0f - 30.0f, 0, kDt, kScale).stuck;
    }
    CHECK(!stuck);
}

TEST_CASE("teleport: near its owner it waits however long it is stuck") {
    Strand s;
    for (int i = 0; i < 50 * 300; ++i) REQUIRE_FALSE(strand_step(s, 0, 0, 0, 15.0f, 0, 0, false, kDt));
}

TEST_CASE("teleport: cut off, it goes only after 20 s without getting closer") {
    Strand s;
    float t = 0.0f;
    bool out = false;
    for (; t < 40.0f && !out; t += kDt) out = strand_step(s, 0, 0, 0, 50.0f, 0, 0, false, kDt);
    CHECK(out);
    CHECK(t == doctest::Approx(kCutOffS).epsilon(0.01));
}

TEST_CASE("teleport: chasing an owner who keeps away is not being cut off, going to and fro is") {
    Strand chase;
    float x = 0.0f, ox = 100.0f;
    for (int i = 0; i < 50 * 60; ++i) {
        x += 25.0f * kDt;
        ox += 25.0f * kDt;
        REQUIRE_FALSE(strand_step(chase, x, 0, 0, ox, 0, 0, false, kDt));
    }
    Strand pace;
    bool out = false;
    for (int i = 0; i < 50 * 40 && !out; ++i) out = strand_step(pace, i % 100 < 50 ? float(i % 100) * 0.1f : float(100 - i % 100) * 0.1f, 0, 0, 80.0f, 0, 0, false, kDt);
    CHECK(out);
}

TEST_CASE("teleport: never during a fight or a hatching") {
    Strand s;
    for (int i = 0; i < 50 * 60; ++i) REQUIRE_FALSE(strand_step(s, 0, 0, 0, 500.0f, 0, 0, true, kDt));
}

TEST_CASE("no catch-up: however far behind, a grown pet is ordered a player's sprint at most") {
    const float big = kScale * 13.0f / 3.0f;   // level 100
    for (float behind : {9.0f, 40.0f, 100.0f, 190.0f}) {
        Follow f;
        CHECK(follow_step(f, 0, 0, behind, 0, 1.0f / 60.0f, big).order.speed_abs == doctest::Approx(kSprintSpeed));
    }
}

TEST_CASE("pet: the regeneration is a tenth of the max hp a second, never above the max, none when dead") {
    float hp = 20.0f;
    for (int i = 0; i < 50; ++i) hp = regen_hp(hp, 100.0f, 0.02f);   // one second
    CHECK(hp == doctest::Approx(30.0f).epsilon(0.001));
    CHECK(regen_hp(99.5f, 100.0f, 1.0f) == 100.0f);
    CHECK(regen_hp(100.0f, 100.0f, 1.0f) == 100.0f);
    CHECK(regen_hp(0.0f, 100.0f, 1.0f) == 0.0f);
    CHECK(regen_hp(50.0f, 0.0f, 1.0f) == 50.0f);
}

TEST_CASE("pet: the regeneration stops while it fights, as the game's does (CombatBehavior ends the tick first)") {
    CHECK(regen_runs(false, 0.0f));    // no target: it heals
    CHECK_FALSE(regen_runs(true, 0.0f));   // a target: it does not
    CHECK(regen_runs(true, 2.0f));     // given up on a target it cannot reach: it follows its owner and heals
}

TEST_CASE("pet: the colour of a pet item") {
    CHECK(colour_of_material(0) == 0);
    CHECK(colour_of_material(1) == 1);
    CHECK(colour_of_material(7) == 0);
}

TEST_CASE("pet: following a walking owner at 6 blocks a second at pet_scale it keeps up and stops near") {
    Run r;
    float ox = 12.0f;
    bool walked = false;
    for (int i = 0; i < 50 * 20; ++i) {   // the owner walks 6 blocks a second east for 10 s, then stands
        if (r.t < 10.0f) ox += 6.0f * kDt;
        r.step(ox, 0.0f);
        if (r.t >= 5.0f && r.t < 5.02f) walked = true;
    }
    CHECK(walked);
    CHECK(r.max_speed <= top_speed(kGrown) + 0.2f);
    CHECK(r.max_speed > 10.0f);        // it galloped to catch up
    CHECK(r.seen_gallop_s > 1.0f);
    const float d = dist(r.s.x, r.s.y, ox, 0.0f);
    CHECK(d <= kFollowStart + 0.5f);   // it stands within the follow distance
    CHECK(d >= 2.0f);                  // and not on top of its owner: it brakes onto its goal (without the brake it slides on to 0.7 blocks)
    CHECK(r.closest >= 2.0f);
    CHECK(r.m.gait == move::Gait::Stand);
    CHECK(r.catch_ups == 0);
}

TEST_CASE("pet: sent 20 blocks to a standing owner it gallops, brakes onto its goal and stands 2.5 to 4 blocks off") {
    Run r;
    for (int i = 0; i < 50 * 8; ++i) r.step(20.0f, 0.0f);
    CHECK(r.max_speed > 11.0f);
    CHECK(r.max_speed <= top_speed(kGrown) + 0.2f);
    CHECK(r.m.gait == move::Gait::Stand);
    CHECK(r.closest >= 2.5f);
    const float d = dist(r.s.x, r.s.y, 20.0f, 0.0f);
    CHECK(d >= 2.5f);
    CHECK(d <= 4.0f);
    CHECK(r.catch_ups == 0);
}

TEST_CASE("pet: grown, it keeps a sprinting owner's pace at the owner's own speed and never exceeds it") {
    Run r;
    float ox = 5.0f;
    float worst = 0.0f;
    for (int i = 0; i < 50 * 30; ++i) {   // 12 blocks a second for 30 s: the pet gallops at 12
        ox += 12.0f * kDt;
        r.step(ox, 0.0f);
        worst = std::fmax(worst, dist(r.s.x, r.s.y, ox, 0.0f));
    }
    CHECK(worst < 40.0f);
    CHECK(r.catch_ups == 0);
    CHECK(r.max_speed <= kSprintSpeed + 0.2f);
}

TEST_CASE("pet: a pet turns inside a few blocks, not on a circle as wide as its speed") {
    Run r;
    float maxd = 0.0f;
    for (int i = 0; i < 50 * 12; ++i) {   // the owner is beside it, then behind it, then far to the side
        const float ox = r.t < 3.0f ? 0.0f : r.t < 6.0f ? -10.0f : 0.0f;
        const float oy = r.t < 3.0f ? 12.0f : r.t < 6.0f ? 0.0f : -12.0f;
        r.step(ox, oy);
        maxd = std::fmax(maxd, dist(r.s.x, r.s.y, 0.0f, 0.0f));
    }
    CHECK(maxd < 30.0f);   // it never wanders off on a wide arc
    CHECK(dist(r.s.x, r.s.y, 0.0f, -12.0f) <= kFollowStart + 1.0f);
}

TEST_CASE("pet: speed_abs is the ground speed, and the boss's order without it is unchanged") {
    SteerState s;
    s.z = 10.0f;
    move::Mover m;
    Plain t;
    move::Order o;
    o.kind = move::Order::Kind::Goto;
    o.gait = move::Gait::Walk;
    o.gx = 0.0f;
    o.gy = 100.0f;
    o.speed_abs = 6.0f;
    o.turn_mul = 6.0f / (move::info(move::Gait::Walk).speed * kScale * move::kPace);
    float top = 0.0f;
    for (int i = 0; i < 50 * 5; ++i) {
        move::move_step(s, m, o, kDt, t, pet_params(), kScale);
        top = std::fmax(top, s.speed);
    }
    CHECK(top == doctest::Approx(6.0f).epsilon(0.02));
    // the boss's own: speed_mul 2 and no speed_abs gives twice the gait's speed
    SteerState s2;
    s2.z = 10.0f;
    move::Mover m2;
    move::Order o2;
    o2.kind = move::Order::Kind::Goto;
    o2.gait = move::Gait::Walk;
    o2.gx = 0.0f;
    o2.gy = 1000.0f;
    o2.speed_mul = 2.0f;
    float top2 = 0.0f;
    SteerParams boss;
    for (int i = 0; i < 50 * 30; ++i) {
        move::move_step(s2, m2, o2, kDt, t, boss, 0.126f);
        top2 = std::fmax(top2, s2.speed);
    }
    CHECK(top2 == doctest::Approx(2.0f * move::info(move::Gait::Walk).speed * 0.126f * move::kPace).epsilon(0.02));
    CHECK(foot_rate(move::Gait::Walk, 6.0f, kScale, kScale) == doctest::Approx(kWalkRateMax));
    CHECK(move::clip_rate(move::Gait::Walk, 6.0f, kScale) == doctest::Approx(move::kRateMax));
}

TEST_CASE("pet: the gallop clip's speed-up falls with size, from 2x at the smallest to 1x at level 70") {
    using move::Gait;
    const auto at = [](int tier) { return gallop_rate_max(kScale * (3.0f + float(tier)) / 3.0f, kScale); };
    CHECK(at(0) == doctest::Approx(2.0f));
    CHECK(at(3) == doctest::Approx(1.0f + 4.0f / 7.0f));   // level 30
    CHECK(at(5) == doctest::Approx(1.0f + 2.0f / 7.0f));   // level 50
    CHECK(at(7) == doctest::Approx(1.0f));                 // level 70
    CHECK(at(10) == doctest::Approx(1.0f));                // level 100
    for (int tier = 1; tier <= 7; ++tier) CHECK(at(tier) < at(tier - 1));
    CHECK(foot_rate(Gait::Gallop, 50.0f, kScale, kScale) == doctest::Approx(2.0f));
    CHECK(foot_rate(Gait::Gallop, 28.0f, kScale * 13.0f / 3.0f, kScale) == doctest::Approx(1.0f));   // level 100: the clip stays at its own pace
    CHECK(top_speed(kScale * 13.0f / 3.0f) == doctest::Approx(kSprintSpeed));
}

TEST_CASE("pet play: the clip shown follows the real speed, never the walk clip at a run") {
    using move::Gait;
    bool fast = false;
    const float top = kWalkRateMax * foot_speed(Gait::Walk, kScale);
    move::Pick walk_order;
    walk_order.gait = Gait::Walk;
    walk_order.variant = 1;
    CHECK(shown_pick(walk_order, top * 0.5f, kScale, fast).gait == Gait::Walk);
    const move::Pick at_run = shown_pick(walk_order, 12.0f, kScale, fast);   // an order to walk, still braking from a gallop
    CHECK(at_run.gait == Gait::Gallop);
    CHECK(at_run.variant == 1);
    CHECK(shown_pick(walk_order, top * 0.9f, kScale, fast).gait == Gait::Gallop);   // no flicker around the switch
    CHECK(shown_pick(walk_order, top * 0.7f, kScale, fast).gait == Gait::Walk);
    move::Pick gallop_order;
    gallop_order.gait = Gait::Gallop;
    CHECK(shown_pick(gallop_order, 0.5f, kScale, fast).gait == Gait::Walk);   // a gallop order just starting moves slowly
    CHECK(shown_pick(move::Pick{}, 12.0f, kScale, fast).gait == Gait::Stand);
    CHECK_FALSE(fast);
}

TEST_CASE("pet play: the clip's rate keeps the feet on the ground up to the loader's limit") {
    using move::Gait;
    CHECK(foot_rate(Gait::Gallop, 2.0f, kScale, kScale) == doctest::Approx(2.0f / (78.7f * kScale)));
    CHECK(foot_rate(Gait::Walk, 0.4f, kScale, kScale) == doctest::Approx(0.4f / (17.5f * kScale)));
    CHECK(foot_rate(Gait::Gallop, 15.0f, kScale, kScale) == doctest::Approx(2.0f));   // never past twice the clip's speed
    CHECK(foot_rate(Gait::Walk, 6.0f, kScale, kScale) == doctest::Approx(3.0f));
    CHECK(foot_rate(Gait::Walk, 0.0f, kScale, kScale) == doctest::Approx(move::kRateMin));
}

TEST_CASE("pet hp: a Dragon pet has twice the game's hp multiplier, never stacked, a foreign value left alone") {
    using namespace dragon::pet;
    CHECK(raised_hp_multiplier(100.0f) == doctest::Approx(200.0f));
    CHECK(raised_hp_multiplier(130.0f) == doctest::Approx(260.0f));   // a Pet Taming bonus is kept and doubled with the rest
    CHECK(raised_hp_multiplier(0.0f) == doctest::Approx(0.0f));       // an unread field is not written
    // the curve is the game's, doubled: the same shape at every level
    const auto hp = [](int level, float mul) { return mul * std::pow(2.0f, 3.0f * (1.0f - 1.0f / ((float(level) - 1.0f) * 0.05f + 1.0f))); };
    for (int l : {1, 10, 50, 100}) CHECK(hp(l, raised_hp_multiplier(100.0f)) == doctest::Approx(2.0f * hp(l, 100.0f)));
    CHECK(hp(100, 200.0f) == doctest::Approx(1128.1f).epsilon(0.001));
}

TEST_CASE("pet turn: no turn is wider than kMaxTurnRadius, and a small body keeps the clip's own arc") {
    const float big = kScale * 13.0f / 3.0f;   // level 100
    for (bool gallop : {false, true}) {
        const move::Gait g = gallop ? move::Gait::Gallop : move::Gait::Walk;
        for (float speed : {0.0f, kSprintSpeed}) {
            const move::Order o = goto_order(gallop, 0, 10, big, speed);
            const float turn_full = move::info(g).turn * o.turn_mul;   // degrees a second at the full speed ordered
            const float radius = o.speed_abs / (turn_full * 0.017453292519943295f);
            CHECK(radius <= kMaxTurnRadius * 1.001f);
        }
    }
    CHECK(goto_order(true, 0, 10, big).turn_floor == doctest::Approx(kTurnFloor));
    // the hatchling's arc was already tighter than the cap: unchanged
    const float own = move::info(move::Gait::Gallop).speed * kScale * move::kPace;
    const move::Order h = goto_order(true, 0, 10, kScale);
    CHECK(h.turn_mul == doctest::Approx(kTurnBoost * h.speed_abs / own));
}

TEST_CASE("pet turn: with the floor a standing pet turns at once, without it it has to speed up first") {
    const float big = kScale * 13.0f / 3.0f;
    Plain t;
    const auto yaw_after = [&](float floor, float secs) {
        SteerState s;
        s.z = 10.0f;
        move::Mover m;
        move::Order o = goto_order(true, -30.0f, 0.0f, big);   // goal at 90 degrees to the left of a dragon facing +y
        o.turn_floor = floor;
        o.pivot = false;   // the floor alone: a pivot would turn both
        SteerParams slow = pet_params();   // the slow run-up, where the floor's part can be told from the speed's
        slow.accel = SteerParams{}.accel;
        slow.decel = SteerParams{}.decel;
        for (int i = 0; i < int(secs / kDt); ++i) move::move_step(s, m, o, kDt, t, slow, big);
        return s.yaw;
    };
    const float with = yaw_after(kTurnFloor, 0.5f), without = yaw_after(0.0f, 0.5f);
    CHECK(with > without + 8.0f);   // about 27 degrees against 15 in the first half second: the speed and the curve ramp up fast anyway
    CHECK(with > 0.0f);   // counter-clockwise: to the left
}

TEST_CASE("pet turn: standing side-on to its owner, it comes round as they walk off instead of running straight on first") {
    for (int level : {50, 100}) {
        const float scale = kScale * length_at(level) / 3.0f;
        for (float owner_speed : {6.0f, 12.0f}) {
            Run r(scale);
            float ox = -3.7f, ran = 0.0f, faced = -1.0f;
            for (int i = 0; i < int(6.0f / kDt); ++i) {
                ox -= owner_speed * kDt;
                r.step(ox, 0.0f);
                ran = std::fmax(ran, r.s.y);
                if (faced < 0.0f && std::fabs(wrap180(yaw_to(ox - r.s.x, -r.s.y) - r.s.yaw)) <= 20.0f) faced = r.t;
            }
            MESSAGE("level ", level, ", owner at ", owner_speed, " b/s: faces them after ", faced, " s, ran on ", ran, " blocks");
            CHECK(faced > 0.0f);
            CHECK(faced < 1.5f);
            CHECK(ran < 2.5f);
        }
    }
}

TEST_CASE("pet: a Dragon pet can be ridden from level 50, and the level is the tuning's") {
    CHECK_FALSE(may_ride(49, kRideLevel));
    CHECK(may_ride(50, kRideLevel));
    CHECK(may_ride(100, kRideLevel));
    CHECK(may_ride(10, 10));
    CHECK_FALSE(may_ride(49, 50));
}

TEST_CASE("pet: R gets off when it is let go, only if it was pressed after the ride had run a moment") {
    RideWatch w;
    CHECK_FALSE(dismount_key(w, kVkR, true, false));    // not riding
    CHECK_FALSE(dismount_key(w, kVkR, false, false));
    ride_watch_step(w, true, 0.016f);
    CHECK_FALSE(dismount_key(w, kVkR, true, false));    // the press that got on
    CHECK_FALSE(dismount_key(w, kVkR, false, false));   // and its release: still riding
    for (int i = 0; i < 30; ++i) ride_watch_step(w, true, 0.016f);
    CHECK(w.riding_s > kRideKeyGuardS);
    CHECK_FALSE(dismount_key(w, 0x57, true, false));    // another key
    CHECK_FALSE(dismount_key(w, 0x57, false, false));
    CHECK_FALSE(dismount_key(w, kVkR, true, false));    // pressed: nothing yet (the game reads this press first)
    CHECK_FALSE(dismount_key(w, kVkR, true, true));     // held down
    CHECK(dismount_key(w, kVkR, false, false));         // let go: off
    CHECK_FALSE(dismount_key(w, kVkR, false, false));   // once
    CHECK_FALSE(dismount_key(w, kVkR, true, false));
    ride_watch_step(w, false, 0.016f);                  // the ride ended before it was let go
    CHECK_FALSE(dismount_key(w, kVkR, false, false));
    ride_watch_step(w, true, 0.016f);
    CHECK(w.riding_s == 0.0f);                           // a second ride starts the guard again
}

TEST_CASE("pet: a pet at 0 hp ends the ride, a live one does not") {
    CHECK(ride_ends(0.0f));
    CHECK(ride_ends(-1.0f));
    CHECK_FALSE(ride_ends(0.1f));
}

TEST_CASE("pet: the seat is the same chest point on the full body and the half-detail body") {
    float full[3], half[3];
    seat_on_piece(kSeatFullBody, full);
    seat_on_piece(kSeatHalfBody, half);
    CHECK(full[0] == doctest::Approx(14.0f));
    CHECK(full[1] == doctest::Approx(6.18f));
    CHECK(full[2] == doctest::Approx(25.98f));
    CHECK(half[0] == doctest::Approx(7.0f));
    CHECK(half[1] == doctest::Approx(3.5f));
    CHECK(half[2] == doctest::Approx(12.99f));
    for (int k = 0; k < 3; ++k) {
        CHECK((full[k] - 0.5f * kSeatFullBody.size[k]) * kSeatFullBody.scale + kSeatFullBody.at[k] == doctest::Approx(kSeat[k]));
        CHECK((half[k] - 0.5f * kSeatHalfBody.size[k]) * kSeatHalfBody.scale + kSeatHalfBody.at[k] == doctest::Approx(kSeat[k]));
    }
}

TEST_CASE("pet: the seat's move is read on the rider's axes, and is zero at rest or for a bad number") {
    const float rest[3] = {10.0f, 20.0f, 30.0f};
    float out[3];
    const float up[3] = {10.0f, 20.0f, 32.0f};
    seat_shift(up, rest, 77.0f, out);   // up is up at any yaw
    CHECK(out[0] == doctest::Approx(0.0f));
    CHECK(out[1] == doctest::Approx(0.0f));
    CHECK(out[2] == doctest::Approx(2.0f));
    const float north[3] = {10.0f, 21.0f, 30.0f};
    seat_shift(north, rest, 0.0f, out);   // facing north, north is forward
    CHECK(out[0] == doctest::Approx(0.0f));
    CHECK(out[1] == doctest::Approx(1.0f));
    const float west[3] = {9.0f, 20.0f, 30.0f};
    seat_shift(west, rest, 90.0f, out);   // yaw is counter-clockwise: at 90 the rider faces west
    CHECK(out[0] == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(out[1] == doctest::Approx(1.0f));
    seat_shift(rest, rest, 33.0f, out);
    CHECK(out[0] == 0.0f);
    CHECK(out[1] == 0.0f);
    CHECK(out[2] == 0.0f);
    const float bad[3] = {std::nanf(""), 20.0f, 30.0f};
    seat_shift(bad, rest, 0.0f, out);
    CHECK(out[0] == 0.0f);
    CHECK(out[1] == 0.0f);
    CHECK(out[2] == 0.0f);
}

TEST_CASE("pet flight camera: rises with the seat, backs off, and returns to exactly nothing after the flight") {
    RideCamera cam;
    const RideCameraTuning t;
    for (int i = 0; i < 600; ++i) ride_camera_step(cam, true, 3.0f, 1.0f / 60.0f, t);
    CHECK(cam.lift == doctest::Approx(3.0f).epsilon(0.001));
    CHECK(cam.zoom == doctest::Approx(t.zoom_out).epsilon(0.001));
    CHECK(ride_camera_distance(14.0f, cam) == doctest::Approx(14.0f + t.zoom_out).epsilon(0.001));
    CHECK(ride_camera_distance(0.0f, cam) == 0.0f);   // first person stays first person

    const float before = cam.lift;
    ride_camera_step(cam, true, 3.0f, 0.0f, t);   // a paused frame moves nothing
    CHECK(cam.lift == before);
    ride_camera_step(cam, true, std::nanf(""), 1.0f / 60.0f, t);   // a bad seat eases down and stays a number
    CHECK(std::isfinite(cam.lift));
    CHECK(cam.lift < before);
    for (int i = 0; i < 600; ++i) ride_camera_step(cam, true, 1000.0f, 1.0f / 60.0f, t);
    CHECK(cam.lift <= t.max_lift);

    for (int i = 0; i < 1200; ++i) ride_camera_step(cam, false, 3.0f, 1.0f / 60.0f, t);
    CHECK(cam.lift == 0.0f);
    CHECK(cam.zoom == 0.0f);
}

TEST_CASE("pet: the rider's seat drop is the pet's voxels in blocks, and none for a bad scale or number") {
    CHECK(ride_seat_drop(0.0421f, 20.0f) == doctest::Approx(0.842f));
    CHECK(ride_seat_drop(0.0842f, 20.0f) == doctest::Approx(2.0f * ride_seat_drop(0.0421f, 20.0f)));
    CHECK(ride_seat_drop(0.0f, 20.0f) == 0.0f);
    CHECK(ride_seat_drop(0.0421f, 0.0f) == 0.0f);
    CHECK(ride_seat_drop(0.0421f, -5.0f) == 0.0f);
}

TEST_CASE("pet: the speed under a rider follows the owner's, and the clip is the stand, walk or gallop it calls for") {
    for (int level : {50, 100}) {
        const float scale = kScale * length_at(level) / 3.0f;
        float v = 0.0f;
        bool fast = false;
        for (int i = 0; i < 100; ++i) v = ride_speed_step(v, 0.0f, 6.0f * kDt, kDt);   // 6 blocks a second north
        CHECK(v == doctest::Approx(6.0f).epsilon(0.01));
        CHECK(ride_pick(v, scale, fast).gait == (6.0f >= kWalkRateMax * foot_speed(move::Gait::Walk, scale) ? move::Gait::Gallop : move::Gait::Walk));
        for (int i = 0; i < 100; ++i) v = ride_speed_step(v, 12.0f * kDt, 0.0f, kDt);   // a sprint
        CHECK(v == doctest::Approx(12.0f).epsilon(0.01));
        const move::Gait sprint = ride_pick(v, scale, fast).gait;
        MESSAGE("level ", level, ": a sprint shows gait ", int(sprint));
        CHECK((sprint == move::Gait::Walk || sprint == move::Gait::Gallop));
        for (int i = 0; i < 100; ++i) v = ride_speed_step(v, 0.0f, 0.0f, kDt);
        CHECK(v < kStopSpeed);
        CHECK(ride_pick(v, scale, fast).gait == move::Gait::Stand);
        CHECK_FALSE(fast);
    }
}

namespace {
constexpr float kFlyDt = 0.02f;

RideFlyInput fly_keys(float stamina = 1.0f) {
    RideFlyInput in;
    in.dt = kFlyDt;
    in.fx = 0.0f;
    in.fy = 1.0f;
    in.stamina = stamina;
    return in;
}

// A flight that has left the ground and passed its lift.
RideFlight flown(float stamina = 1.0f) {
    RideFlight f;
    RideFlyInput in = fly_keys(stamina);
    in.climb = true;
    in.on_ground = true;
    ride_fly_rule(f, in);
    in.climb = false;
    in.on_ground = false;
    in.dt = kFlyLiftS;
    ride_fly_rule(f, in);
    return f;
}

void fly_for(RideFlight& f, const RideFlyInput& in, float seconds) {
    for (int i = 0; i < int(seconds / kFlyDt + 0.5f); ++i) ride_fly_rule(f, in);
}
}  // namespace

TEST_CASE("pet: a take-off in a fall catches it at once") {
    RideFlight f;
    RideFlyInput in = fly_keys();
    in.climb = true;
    in.v[2] = -20.0f;
    const RideFlyOut out = ride_fly_rule(f, in);
    CHECK(out.took_off);
    CHECK(out.flying);
    CHECK(out.v[2] > 0.0f);
}

TEST_CASE("pet: a take-off needs a new Space press and a quarter of the bar") {
    RideFlight f;
    RideFlyInput in = fly_keys(0.24f);
    in.climb = true;
    in.on_ground = true;
    CHECK_FALSE(ride_fly_rule(f, in).took_off);
    in.stamina = 1.0f;
    CHECK_FALSE(ride_fly_rule(f, in).took_off);   // the same press, held
    in.climb = false;
    ride_fly_rule(f, in);
    in.climb = true;
    in.on_ground = true;
    const RideFlyOut out = ride_fly_rule(f, in);
    CHECK(out.took_off);
    CHECK(out.flying);
    CHECK(f.clip == brain::Clip::Climb);
}

TEST_CASE("pet: a tap of Space leaves the ground, and the ground under the lift is no landing") {
    RideFlight f;
    RideFlyInput in = fly_keys();
    in.climb = true;
    in.on_ground = true;
    ride_fly_rule(f, in);
    in.climb = false;
    float rise = 0.0f;
    for (int i = 0; i < 10; ++i) {
        const RideFlyOut o = ride_fly_rule(f, in);
        CHECK_FALSE(o.landed);
        rise += o.v[2] * kFlyDt;
    }
    CHECK(rise > 0.0f);
}

TEST_CASE("pet: forward, the sides and up; S never moves it backwards") {
    RideFlight f = flown();
    RideFlyInput in = fly_keys();
    in.forward = 1.0f;
    fly_for(f, in, 4.0f);
    CHECK(f.v[1] == doctest::Approx(1.2f * kFlyRunSpeed).epsilon(0.01));
    CHECK(f.clip == brain::Clip::Fly);

    f = flown();
    in = fly_keys();
    in.forward = -1.0f;
    for (int i = 0; i < 200; ++i) CHECK(ride_fly_rule(f, in).v[1] >= -0.001f);
    CHECK(f.clip == brain::Clip::Hover);

    f = flown();
    in = fly_keys();
    in.side = 1.0f;
    fly_for(f, in, 4.0f);
    CHECK(f.v[0] == doctest::Approx(-0.7f * 1.2f * kFlyRunSpeed).epsilon(0.01));   // left of north is west

    f = flown();
    in = fly_keys();
    in.climb = true;
    fly_for(f, in, 4.0f);
    CHECK(f.v[2] == doctest::Approx(6.0f).epsilon(0.01));
    CHECK(f.clip == brain::Clip::Climb);
}

TEST_CASE("pet: the riding skill speeds forward, side and climb, not the dive") {
    RideFlight f = flown();
    RideFlyInput in = fly_keys();
    in.boost = 1.5f;
    in.forward = 1.0f;
    in.climb = true;
    fly_for(f, in, 4.0f);
    CHECK(f.v[1] == doctest::Approx(1.5f * 1.2f * kFlyRunSpeed).epsilon(0.01));
    CHECK(f.v[2] == doctest::Approx(9.0f).epsilon(0.01));

    f = flown();
    in = fly_keys();
    in.boost = 1.5f;
    in.dive = true;
    fly_for(f, in, 4.0f);
    CHECK(f.v[2] == doctest::Approx(-10.0f).epsilon(0.01));
}

TEST_CASE("pet: stamina: 40 s of flight, climbing twice as fast, hovering and diving free") {
    RideFlight f = flown();
    const float start = f.stamina;
    RideFlyInput in = fly_keys();
    in.forward = 1.0f;
    fly_for(f, in, 30.0f);
    CHECK(start - f.stamina == doctest::Approx(0.75f).epsilon(0.01));

    f = flown();
    const float s2 = f.stamina;
    in = fly_keys();
    in.climb = true;
    fly_for(f, in, 10.0f);
    CHECK(s2 - f.stamina == doctest::Approx(20.0f / 40.0f).epsilon(0.01));

    f = flown();
    const float s3 = f.stamina;
    in = fly_keys();
    fly_for(f, in, 30.0f);
    CHECK(f.stamina == s3);
    in.dive = true;
    fly_for(f, in, 30.0f);
    CHECK(f.stamina == s3);
}

TEST_CASE("pet: at 0 it keeps flying and steering but is forced down like R: no climb, it lands and needs stamina to rise again") {
    RideFlight f = flown();
    f.stamina = 0.01f;
    RideFlyInput in = fly_keys(0.0f);
    in.forward = 1.0f;
    fly_for(f, in, 2.0f);
    REQUIRE(f.phase == RideFlyPhase::Air);
    CHECK(f.stamina == 0.0f);
    CHECK(f.clip == brain::Clip::Fly);
    CHECK(f.v[1] > 5.0f);   // still flies forward
    CHECK(f.v[2] < -5.0f);  // and goes down

    in.climb = true;   // Space does nothing
    fly_for(f, in, 2.0f);
    CHECK(f.v[2] < -5.0f);
    CHECK(f.stamina == 0.0f);
    in.climb = false;

    in.on_ground = true;
    const RideFlyOut o = ride_fly_rule(f, in);
    CHECK(o.landed);
    CHECK_FALSE(o.flying);
    CHECK(o.v[2] == 0.0f);
    CHECK(f.clip == brain::Clip::Land);

    RideFlyInput again = fly_keys(0.2f);
    again.on_ground = true;
    ride_fly_rule(f, again);
    again.climb = true;
    CHECK_FALSE(ride_fly_rule(f, again).took_off);   // below takeoff_min
    again.climb = false;
    again.stamina = 0.25f;
    ride_fly_rule(f, again);
    again.climb = true;
    CHECK(ride_fly_rule(f, again).took_off);
}

TEST_CASE("pet: flying level over the ground is no landing; a dive, R or water is") {
    RideFlight f = flown();
    RideFlyInput in = fly_keys();
    in.on_ground = true;
    CHECK_FALSE(ride_fly_rule(f, in).landed);
    in.dive = true;
    CHECK(ride_fly_rule(f, in).landed);

    f = flown();
    in = fly_keys();
    in.leave = true;
    fly_for(f, in, 1.0f);
    CHECK(f.v[2] < -5.0f);
    in.on_ground = true;
    CHECK(ride_fly_rule(f, in).landed);

    f = flown();
    in = fly_keys();
    in.in_water = true;
    CHECK(ride_fly_rule(f, in).landed);
}

TEST_CASE("pet: a stunned rider stops steering and spends nothing, and stays in the air") {
    RideFlight f = flown();
    const float s = f.stamina;
    RideFlyInput in = fly_keys();
    in.stunned = true;
    in.forward = 1.0f;
    in.climb = true;
    fly_for(f, in, 3.0f);
    CHECK(f.phase == RideFlyPhase::Air);
    CHECK(f.stamina == s);
    CHECK(std::fabs(f.v[1]) < 0.01f);
    CHECK(std::fabs(f.v[2]) < 0.01f);
}

TEST_CASE("pet: the land clip runs out, and moving cuts it short") {
    RideFlight f = flown();
    RideFlyInput in = fly_keys();
    in.on_ground = true;
    in.dive = true;
    REQUIRE(ride_fly_rule(f, in).landed);
    in.dive = false;
    fly_for(f, in, kLandClipS - 0.1f);
    CHECK(f.clip == brain::Clip::Land);
    fly_for(f, in, 0.2f);
    CHECK(f.clip == brain::Clip::Move);

    f = flown();
    in = fly_keys();
    in.on_ground = true;
    in.dive = true;
    REQUIRE(ride_fly_rule(f, in).landed);
    in.dive = false;
    in.moving = true;
    ride_fly_rule(f, in);
    CHECK(f.clip == brain::Clip::Move);
}

TEST_CASE("pet: only the flight's clips are taken from a client") {
    using brain::Clip;
    for (Clip c : {Clip::Move, Clip::Fly, Clip::Hover, Clip::Climb, Clip::Glide, Clip::Land}) CHECK(ride_clip_ok(uint8_t(c)));
    for (Clip c : {Clip::Bite, Clip::Flame, Clip::Sleep, Clip::LeapJump}) CHECK_FALSE(ride_clip_ok(uint8_t(c)));
    CHECK_FALSE(ride_clip_ok(200));
}

TEST_CASE("pet: a bigger dragon keeps further from its owner") {
    CHECK(follow_extra(1) == doctest::Approx(0.0f));
    CHECK(kGoalShort + follow_extra(50) == doctest::Approx(5.0f));
    CHECK(kGoalShort + follow_extra(100) == doctest::Approx(8.0f));
    const float extra = follow_extra(100), scale = 0.1f;
    Follow near_owner;   // inside its own distance it stands, where a small dragon would set off
    CHECK(follow_step(near_owner, 0.0f, 0.0f, 0.0f, 8.5f, 0.016f, scale, 0.0f, extra).act == Act::Stand);
    Follow small;
    CHECK(follow_step(small, 0.0f, 0.0f, 0.0f, 8.5f, 0.016f, scale).act == Act::Go);
    Follow far_owner;   // past it, it walks to a goal that far short of the owner
    const Decision d = follow_step(far_owner, 0.0f, 0.0f, 0.0f, 20.0f, 0.016f, scale, 0.0f, extra);
    CHECK(d.act == Act::Go);
    CHECK(20.0f - d.order.gy == doctest::Approx(kGoalShort + extra));
}

TEST_CASE("placing: a pet whose scan starts inside terrain, far from its owner, is put beside them") {
    CHECK(open_kind(0));
    CHECK(open_kind(2));
    CHECK(open_kind(8));
    CHECK_FALSE(open_kind(1));
    CHECK_FALSE(open_kind(-1));   // not loaded
    CHECK(own_place_lost(1, 0.0f, 0.0f, -120.0f));   // world entry: the pet at height 0, its owner on the surface
    CHECK_FALSE(own_place_lost(0, 0.0f, 0.0f, -120.0f));   // open over it: the scan finds the real ground
    CHECK_FALSE(own_place_lost(1, 3.0f, 0.0f, 0.0f));   // under a roof beside its owner: it stays where it is

    // a pet the game put in rock, or far above/below its owner (a den's cave under the hill): put beside the owner at once
    CHECK(own_place_buried(1, 0.0f));
    CHECK(own_place_buried(0, 40.0f));
    CHECK(own_place_buried(0, -40.0f));
    CHECK_FALSE(own_place_buried(0, 3.0f));    // open air beside its owner
    CHECK_FALSE(own_place_buried(2, -2.0f));   // water
    CHECK_FALSE(own_place_buried(-1, 0.0f));   // column not loaded: nothing known, it waits for its zone
}

TEST_CASE("placing: in a cave the ground is the floor under the creature, not the roof's top over the scan") {
    // a floor at 38 under a roof whose top is at 74: a scan from over 74 reads the roof, a scan from 3 over the creature the floor
    struct Cave {
        Ground operator()(double, double, float zfrom, int) const {
            Ground g;
            g.ok = true;
            g.top = zfrom > 45.0f ? 74.0f : 38.0f;
            return g;
        }
    } cave;
    const int64_t at[3] = {0, 0, int64_t(39.1 * 65536.0)};
    walk::ServerWalk far;
    far.place(at, 0.0f, true, cave);   // the default scan: 30 over it
    CHECK(far.st.z == doctest::Approx(74.0f));
    walk::ServerWalk near;
    near.place(at, 0.0f, true, cave, 3.0f);
    CHECK(near.st.z == doctest::Approx(38.0f));
    CHECK(near.lift == doctest::Approx(1.1).epsilon(0.01));
}
