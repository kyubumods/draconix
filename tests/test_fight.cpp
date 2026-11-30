// draconix: how the pet fights (src/egg/fight.hpp): which attack it starts against its target, where it walks
// when none fits, the moments of the clips and the cooldowns. No game.
#include "doctest.h"

#include <cmath>

#include "egg/fight.hpp"
#include "egg/growth.hpp"
#include "tuning.hpp"

using namespace dragon;
using namespace dragon::pet;

namespace {

constexpr float kScale = 0.0158f;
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
    return p;
}

// A pet at the origin facing north (+y, yaw 0): a target `d` blocks away at `deg` degrees to the left.
Choice at(const FightParams& p, const Cooldowns& cd, int level, float d, float deg = 0.0f, float speed = 0.0f) {
    const float r = deg * 0.017453292519943295f;
    return choose(p, cd, level, 0, 0, 0.0f, speed, -std::sin(r) * d, std::cos(r) * d);
}

}  // namespace

TEST_CASE("pet: a target in the bite's reach is bitten, one past the range is not fought") {
    FightParams p;
    Cooldowns cd;
    CHECK(at(p, cd, 1, 1.0f).what == Do::Bite);
    CHECK(at(p, cd, 1, p.bite_reach + p.bite_slack - 0.05f).what == Do::Bite);
    CHECK(at(p, cd, 1, p.range + 0.5f).what == Do::Follow);
    CHECK(at(p, cd, 1, p.range - 0.5f).what == Do::Approach);
}

TEST_CASE("pet: a target in reach but off the line, or with the bite cooling, is faced and not bitten") {
    FightParams p;
    Cooldowns cd;
    Choice c = at(p, cd, 1, 1.0f, 80.0f);   // 80 degrees to the left: past the bite's 55
    CHECK(c.what == Do::Face);
    CHECK(at(p, cd, 1, 1.0f, 40.0f).what == Do::Bite);
    CHECK(at(p, cd, 1, 1.0f, -40.0f).what == Do::Bite);
    cd.bite = 0.5f;
    c = at(p, cd, 1, 1.0f);
    CHECK(c.what == Do::Face);
    CHECK(c.gy == doctest::Approx(1.0f));   // it turns to the target
    cd.bite = 0.0f;
    CHECK(at(p, cd, 1, 1.0f, 0.0f, 9.0f).what == Do::Face);   // still galloping: no attack starts until it has slowed to a walk
    CHECK(at(p, cd, 1, 1.0f, 0.0f, 6.0f).what == Do::Bite);   // a walk is slow enough
}

TEST_CASE("pet: the flame only from level 30, inside its band and in front") {
    FightParams p;
    Cooldowns cd;
    const float d = 0.5f * (p.bite_reach + p.bite_slack + p.flame_max);   // past the bite's reach, inside the band
    REQUIRE(d > p.bite_reach + p.bite_slack);
    REQUIRE(d < p.flame_max);
    CHECK(at(p, cd, 29, d).what == Do::Approach);   // level 29: no fire, it walks in to bite
    CHECK(at(p, cd, 30, d).what == Do::Flame);
    CHECK(at(p, cd, 100, d).what == Do::Flame);
    CHECK(at(p, cd, 30, d, 70.0f).what == Do::Approach);   // not in front of it
    CHECK(at(p, cd, 30, p.flame_max + 0.3f).what == Do::Approach);   // past the band
    cd.flame = 2.0f;
    CHECK(at(p, cd, 30, d).what == Do::Approach);   // cooling
    cd.flame = 0.0f;
    CHECK(at(p, cd, 30, 1.0f).what == Do::Flame);   // inside the bite's reach the ready fire comes first
    CHECK(at(p, cd, 29, 1.0f).what == Do::Bite);    // no fire yet at this level
    cd.flame = 2.0f;
    CHECK(at(p, cd, 30, 1.0f).what == Do::Bite);    // the bite fills the fire's cooldown
}

TEST_CASE("pet: the walk to a target ends just inside the distance a bite starts at, on the line") {
    FightParams p;
    Cooldowns cd;
    const Choice c = choose(p, cd, 1, 1.0f, 2.0f, 0.0f, 0.0f, 1.0f, 12.0f);   // the target 10 blocks north
    REQUIRE(c.what == Do::Approach);
    CHECK(c.gx == doctest::Approx(1.0f));
    CHECK(c.gy == doctest::Approx(12.0f - (p.bite_reach + p.bite_slack - p.approach_stop)));
    CHECK(p.approach_stop > SteerParams{}.arrive);   // arrived at the goal, it is inside the bite's start distance
}

TEST_CASE("pet: the bite's snap comes once, at the clip's marker, and the clip ends at its length") {
    Clips c;
    Attack a;
    start(a, Kind::Bite);
    int hits = 0;
    float hit_ms = -1.0f;
    bool done = false;
    int ticks = 0;
    while (a.kind != Kind::None && ticks++ < 1000) {
        const Moment m = advance(a, kDt, c);
        if (m.bite_hit) {
            ++hits;
            hit_ms = a.ms;
        }
        if (m.done) done = true;
        if (m.flame_tick) FAIL("a bite has no fire");
    }
    CHECK(hits == 1);
    CHECK(hit_ms >= c.bite_hit_ms);
    CHECK(hit_ms < c.bite_hit_ms + 25.0f);
    CHECK(done);
    CHECK(float(ticks) * kDt * 1000.0f == doctest::Approx(c.bite_ms).epsilon(0.02));
}

TEST_CASE("pet: the bite turns to its target up to the snap, the flame while the fire is on or coming") {
    Clips c;
    Attack a;
    start(a, Kind::Bite);
    CHECK(advance(a, 0.1f, c).turning);
    advance(a, 0.7f, c);   // past the snap
    CHECK_FALSE(advance(a, kDt, c).turning);
    start(a, Kind::Flame);
    CHECK(advance(a, 0.1f, c).turning);
    advance(a, 4.7f, c);   // past the fire's off time
    CHECK_FALSE(advance(a, kDt, c).turning);
}

TEST_CASE("pet: the fire ticks every 0.25 s between its on and off times") {
    Clips c;
    Attack a;
    start(a, Kind::Flame);
    int ticks = 0, on = 0;
    float first = -1.0f, last = -1.0f;
    int n = 0;
    while (a.kind != Kind::None && n++ < 1000) {
        const Moment m = advance(a, kDt, c);
        if (m.flame_on) ++on;
        if (m.flame_tick) {
            ++ticks;
            if (first < 0.0f) first = a.ms;
            last = a.ms;
        }
    }
    CHECK(first >= c.flame_on_ms);
    CHECK(last < c.flame_off_ms);
    CHECK(ticks == doctest::Approx((c.flame_off_ms - c.flame_on_ms) / 250.0f).epsilon(0.08));
    CHECK(float(on) * kDt * 1000.0f == doctest::Approx(c.flame_off_ms - c.flame_on_ms).epsilon(0.02));
}

TEST_CASE("pet: an attack's cooldown, set when its clip ends, runs down") {
    FightParams p;
    Cooldowns cd;
    cool(cd, Kind::Bite, p);
    CHECK(cd.bite == doctest::Approx(p.bite_cd_s));
    CHECK(cd.flame == 0.0f);
    cool(cd, Kind::Flame, p);
    CHECK(cd.flame == doctest::Approx(p.flame_cd_s));
    for (int i = 0; i < 100; ++i) cd.tick(kDt);   // 2 s
    CHECK(cd.bite == 0.0f);
    CHECK(cd.flame == doctest::Approx(p.flame_cd_s - 2.0f).epsilon(0.01));
}

TEST_CASE("pet: turn_to keeps to the rate and takes the short way round") {
    CHECK(turn_to(0.0f, 90.0f, 180.0f, 0.25f) == doctest::Approx(45.0f));
    CHECK(turn_to(0.0f, 10.0f, 180.0f, 0.25f) == doctest::Approx(10.0f));
    CHECK(std::fabs(turn_to(170.0f, -170.0f, 180.0f, 0.05f)) == doctest::Approx(179.0f));   // 9 degrees of the 20 across 180
    CHECK(turn_to(170.0f, -170.0f, 90.0f, 0.1f) == doctest::Approx(179.0f));   // across 180, not back through 0
}

TEST_CASE("pet: the shares: a bite is twice the damage stat, a second of fire is one bite") {
    CHECK(kDamageMultiplier == doctest::Approx(2.0f));
    CHECK(kBiteShare == doctest::Approx(1.0f));
    CHECK(kFlameTickShare * 4.0f == doctest::Approx(kBiteShare));   // four ticks of 0.25 s
    CHECK(kSoundPitch == doctest::Approx(1.0f));   // the boss's own chomp and flame, unpitched
}

// A fight in the small: the pet walks to a still target, and bites and breathes fire by the rules.
namespace {

struct Fight {
    SteerState s;
    move::Mover mv;
    FightParams p;
    Cooldowns cd;
    Attack atk;
    Clips clips;
    int level = 1;
    float tx = 0, ty = 0, t = 0;
    int bites = 0, flames = 0, flame_ticks = 0, bite_hits = 0;
    float first_bite_t = -1.0f, first_flame_t = -1.0f;
    bool moved_during_attack = false;

    Fight() {
        s.z = 10.0f;
        p.bite_reach = 9.0f * body_ratio(kScale);
        p.flame_min = 5.0f * body_ratio(kScale);
        p.flame_max = 19.0f * body_ratio(kScale);
    }

    void step() {
        Plain terrain;
        cd.tick(kDt);
        t += kDt;
        if (atk.kind != Kind::None) {
            const float x0 = s.x, y0 = s.y;
            const Kind k = atk.kind;
            const Moment m = advance(atk, kDt, clips);
            if (m.turning) s.yaw = turn_to(s.yaw, yaw_to(tx - s.x, ty - s.y), k == Kind::Bite ? p.bite_turn : p.flame_turn, kDt);
            if (m.bite_hit) ++bite_hits;
            if (m.flame_tick) ++flame_ticks;
            if (m.done) cool(cd, k, p);
            if (std::fabs(s.x - x0) + std::fabs(s.y - y0) > 1e-4f) moved_during_attack = true;
            return;
        }
        const Choice c = choose(p, cd, level, s.x, s.y, s.yaw, s.speed, tx, ty);
        if (c.what == Do::Bite || c.what == Do::Flame) {
            const Kind k = c.what == Do::Bite ? Kind::Bite : Kind::Flame;
            start(atk, k);
            s.speed = 0.0f;
            mv = move::Mover{};
            if (k == Kind::Bite) {
                ++bites;
                if (first_bite_t < 0.0f) first_bite_t = t;
            } else {
                ++flames;
                if (first_flame_t < 0.0f) first_flame_t = t;
            }
        } else if (c.what == Do::Approach) {
            const float gd = std::sqrt((c.gx - s.x) * (c.gx - s.x) + (c.gy - s.y) * (c.gy - s.y));
            move::move_step(s, mv, goto_order(gd > kGallopBeyond, c.gx, c.gy, kScale), kDt, terrain, pet_params(), kScale);
        } else if (c.what == Do::Face) {
            move::Order o;
            o.kind = move::Order::Kind::Face;
            o.gx = c.gx;
            o.gy = c.gy;
            o.face_rate = p.bite_turn;
            move::move_step(s, mv, o, kDt, terrain, pet_params(), kScale);
        }
    }
};

}  // namespace

TEST_CASE("pet: a level 1 pet walks to a target 8 blocks off and bites it, over and over, never moving during a bite") {
    Fight f;
    f.tx = 3.0f;
    f.ty = 8.0f;
    for (int i = 0; i < 2000 && f.t < 20.0f; ++i) f.step();
    CHECK(f.bites >= 4);   // a bite clip of 1.7 s and a cooldown of 1.2 s that runs during it: one about every 1.7 s
    CHECK(f.bites - f.bite_hits >= 0);   // a bite in progress has not snapped yet, or has
    CHECK(f.bites - f.bite_hits <= 1);
    CHECK(f.flames == 0);   // level 1: no fire
    CHECK_FALSE(f.moved_during_attack);
    CHECK(f.first_bite_t > 0.5f);   // it had to walk there
    CHECK(f.first_bite_t < 8.0f);
    CHECK(std::sqrt((f.tx - f.s.x) * (f.tx - f.s.x) + (f.ty - f.s.y) * (f.ty - f.s.y)) < f.p.bite_reach + f.p.bite_slack);
}

TEST_CASE("pet: a level 29 pet never breathes fire, a level 30 pet breathes it when the target comes into its band") {
    Fight a;
    a.level = 29;
    a.tx = 0.0f;
    a.ty = 9.0f;
    for (int i = 0; i < 3000 && a.t < 30.0f; ++i) a.step();
    CHECK(a.flames == 0);
    CHECK(a.bites >= 4);
    Fight b;
    b.level = 30;
    b.tx = 0.0f;
    b.ty = 9.0f;
    for (int i = 0; i < 3000 && b.t < 30.0f; ++i) b.step();
    CHECK(b.flames >= 1);
    CHECK(b.first_flame_t > 0.3f);
    CHECK(b.first_flame_t <= b.first_bite_t);   // it breathes fire first, coming in; then it bites
    CHECK(b.bites >= 3);
    CHECK_FALSE(b.moved_during_attack);
}

TEST_CASE("pet: the fire's cooldown keeps a level 30 pet from flaming again at once, and a flame is about 3 s of ticks") {
    Fight f;
    f.level = 30;
    f.tx = 0.0f;
    f.ty = 9.0f;
    for (int i = 0; i < 6000 && f.t < 60.0f; ++i) f.step();
    CHECK(f.flames <= 1 + int(60.0f / f.p.flame_cd_s));
    CHECK(f.flame_ticks >= 10 * f.flames);
}

TEST_CASE("pet play: the smaller the dragon the faster and farther it bites, and a started bite can land") {
    constexpr float kLevel100 = 13.0f / 190.0f;
    CHECK(smallness(kScale) == doctest::Approx(1.0f).epsilon(0.01));
    CHECK(smallness(kLevel100) == doctest::Approx(0.0f).epsilon(0.001));
    CHECK(bite_rate_at(kScale) == doctest::Approx(kBiteRateSmall).epsilon(0.01));
    CHECK(bite_rate_at(kLevel100) == doctest::Approx(1.0f).epsilon(0.001));
    CHECK(bite_rate_at(0.03f) > bite_rate_at(0.05f));
    const float jaw = 3.6f * body_ratio(kScale), r = bite_hit_radius(jaw, kScale);
    CHECK(r == doctest::Approx(jaw + kTargetHalf + kBiteExtra).epsilon(0.01));
    CHECK(bite_hit_radius(1.0f, kLevel100) == doctest::Approx(1.0f + kTargetHalf).epsilon(0.001));
    // a target at the farthest distance a bite starts at, straight ahead, is inside the sphere at the jaw, by the margin
    const float reach = 0.96f, start_d = reach + bite_slack_at(r);
    CHECK(start_d - reach == doctest::Approx(r - kBiteMargin));
    CHECK(start_d > 2.0f);
}

TEST_CASE("pet play: at twice the rate the bite snaps and ends in half the time, its cooldown is halved") {
    Clips c;
    Attack a;
    start(a, Kind::Bite);
    float t = 0.0f, snap = -1.0f;
    for (int i = 0; i < 1000 && a.kind != Kind::None; ++i) {
        const Moment m = advance(a, kDt, c, 2.0f);
        t += kDt;
        if (m.bite_hit) snap = t;
    }
    CHECK(snap == doctest::Approx(c.bite_hit_ms * 0.0005f).epsilon(0.06));
    CHECK(t == doctest::Approx(c.bite_ms * 0.0005f).epsilon(0.03));
    FightParams p;
    p.bite_rate = 2.0f;
    Cooldowns cd;
    cool(cd, Kind::Bite, p);
    CHECK(cd.bite == doctest::Approx(p.bite_cd_s * 0.5f));
    Attack f;
    start(f, Kind::Flame);
    advance(f, 1.0f, c, 2.0f);
    CHECK(f.ms == doctest::Approx(1000.0f));   // the flame keeps its own time
}

TEST_CASE("pet: the tier steps up every 10 levels and stops at 100") {
    CHECK(tier_of(1) == 0);
    CHECK(tier_of(9) == 0);
    CHECK(tier_of(10) == 1);
    CHECK(tier_of(49) == 4);
    CHECK(tier_of(50) == 5);
    CHECK(tier_of(100) == 10);
    CHECK(tier_of(120) == 10);   // never above level 100
    CHECK(tier_of(0) == 0);      // a level below 1 is level 1
    CHECK(tier_of(-5) == 0);
}

TEST_CASE("pet: the detailed body comes at level 80, not before, and the size does not jump with it") {
    CHECK_FALSE(detailed(1));
    CHECK_FALSE(detailed(79));
    CHECK(detailed(80));
    CHECK(detailed(100));
    CHECK(tier_of(79) + 1 == tier_of(80));   // level 80 is a tier boundary, so the body goes on again once there
    CHECK(length_at(80) == doctest::Approx(11.0f));
}

TEST_CASE("pet: the length is 3 blocks at level 1, 8 at 50 and 13 at 100, and the scale and the box follow it") {
    CHECK(length_at(1) == doctest::Approx(3.0f));
    CHECK(length_at(9) == doctest::Approx(3.0f));
    CHECK(length_at(10) == doctest::Approx(4.0f));
    CHECK(length_at(50) == doctest::Approx(8.0f));
    CHECK(length_at(100) == doctest::Approx(13.0f));
    CHECK(length_at(120) == doctest::Approx(13.0f));
    CHECK(scale_at(1, kScale) == doctest::Approx(kScale));   // level 1 is today's body
    CHECK(scale_at(50, kScale) == doctest::Approx(kScale * 8.0f / 3.0f));
    CHECK(scale_at(100, kScale) == doctest::Approx(kScale * 13.0f / 3.0f));
    CHECK(box_width_at(1) == doctest::Approx(1.2f));
    CHECK(box_width_at(100) == doctest::Approx(1.2f * 13.0f / 3.0f));
    for (int l = 2; l <= 120; ++l) CHECK(scale_at(l, kScale) >= scale_at(l - 1, kScale));   // it never shrinks
}

TEST_CASE("pet: the bite's help for a small body fades out over the tiers, and the speed limit and the arcs follow the scale") {
    CHECK(smallness(scale_at(1, kScale)) == doctest::Approx(1.0f).epsilon(0.01));
    CHECK(smallness(scale_at(100, kScale)) == doctest::Approx(0.0f).epsilon(0.01));
    CHECK(smallness(scale_at(50, kScale)) == doctest::Approx(0.5f).epsilon(0.02));
    CHECK(bite_rate_at(scale_at(100, kScale)) == doctest::Approx(1.0f).epsilon(0.01));
    CHECK(top_speed(scale_at(100, kScale)) == doctest::Approx(kSprintSpeed));   // from level 30 the limit is a player's sprint
    CHECK(top_speed(scale_at(50, kScale)) == doctest::Approx(kSprintSpeed));
    CHECK(top_speed(scale_at(20, kScale)) > top_speed(scale_at(1, kScale)));
    CHECK(top_speed(scale_at(20, kScale)) < kSprintSpeed);
    // the order's own speed at a tier is never above that tier's limit
    const move::Order o = goto_order(true, 10.0f, 0.0f, scale_at(1, kScale));
    CHECK(o.speed_abs <= top_speed(scale_at(1, kScale)) + 0.001f);
}

TEST_CASE("pet bite: the sphere at the jaw meets the target's hitbox, not only its centre") {
    // from play: jaw 4.27 out, 0.15 down; the boss's centre 5.68 out and 3.05 up, a box of about 8 x 24 x 12, sphere 2.0 without the target's width
    const float jaw[3] = {0.0f, 4.27f, -0.15f}, centre[3] = {0.0f, 5.68f, 3.05f}, boss[3] = {8.0f, 24.0f, 12.0f};
    CHECK(bite_touches(jaw, 2.0f, centre, boss));
    // a point-sized target at that spot is out of reach (what the old test did to the boss)
    const float point[3] = {0.0f, 0.0f, 0.0f};
    CHECK_FALSE(bite_touches(jaw, 2.0f, centre, point));
    // a small mob (1.2 blocks) straight ahead inside the sphere, and one past it
    const float mob[3] = {1.2f, 1.2f, 1.2f}, near_c[3] = {0.0f, 5.7f, 0.0f}, far_c[3] = {0.0f, 9.0f, 0.0f};
    CHECK(bite_touches(jaw, 2.0f, near_c, mob));
    CHECK_FALSE(bite_touches(jaw, 2.0f, far_c, mob));
    // inside the box: distance 0
    CHECK(bite_box_distance(jaw, centre, boss) == doctest::Approx(0.0f));
    // the larger horizontal side counts
    const float wide[3] = {1.0f, 10.0f, 2.0f}, side_c[3] = {0.0f, 9.0f, -0.15f};
    CHECK(bite_touches(jaw, 0.1f, side_c, wide));
}
