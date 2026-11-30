// draconix: the brain (src/brain.hpp) on scripted positions, moved by the real steering
// (src/move.hpp) over flat ground. No game.
#include "doctest.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <vector>

#include "brain.hpp"
#include "move.hpp"

using namespace dragon;
using namespace dragon::brain;

namespace {

constexpr float kScale = 0.126f;
constexpr float kDt = 0.02f;

struct Flat {
    Ground operator()(float, float) {
        Ground g;
        g.ok = true;
        g.top = 10.0f;
        return g;
    }
};

// A dragon at its home (0, 0) facing north, the players where the test puts them.
struct Sim {
    Brain b;
    Params p;
    SteerState s;
    move::Mover mv;
    std::vector<Player> players;
    bool blocked = false;
    float face_turn = 0;
    float t = 0;
    int bites = 0, ticks = 0, slams = 0, marks = 0, places = 0;
    float max_lift = 0;
    std::set<std::string> clips;
    Out last;

    Sim() { s.z = 10.0f; }

    Out step() {
        In in;
        in.dt = kDt;
        in.x = s.x;
        in.y = s.y;
        in.yaw = s.yaw;
        in.standing = mv.gait == move::Gait::Stand;
        in.blocked = blocked;
        in.players = players.data();
        in.count = int(players.size());
        Out o = b.step(in, p);
        if (o.place) {
            s.x = o.place_x;
            s.y = o.place_y;
            s.yaw = o.place_yaw;
            s.speed = 0;
            s.turn = 0;
            mv = move::Mover{};
            ++places;
        }
        Flat ground;
        SteerParams base;
        const SteerResult r = o.air ? SteerResult::Arrived : move::move_step(s, mv, o.order, kDt, ground, base, kScale);
        blocked = r == SteerResult::Blocked;
        if (o.face && !o.air) move::face_step(s, face_turn, o.face_x, o.face_y, o.face_rate, kDt);
        else face_turn = 0;
        bites += o.bite_hit;
        ticks += o.flame_tick;
        slams += o.slam;
        marks += o.mark;
        max_lift = std::fmax(max_lift, o.lift_vox);
        clips.insert(clip_name(o.clip));
        t += kDt;
        last = o;
        return o;
    }
    // Steps until `done(out)` or `seconds` pass; true when it was done.
    template <class Fn>
    bool until(float seconds, Fn done) {
        for (int i = 0; i < int(seconds / kDt); ++i)
            if (done(step())) return true;
        return false;
    }
    void run(float seconds) {
        until(seconds, [](const Out&) { return false; });
    }
    float dist_to(float x, float y) const { return std::sqrt((s.x - x) * (s.x - x) + (s.y - y) * (s.y - y)); }
    void wake() {
        REQUIRE(until(30.0f, [](const Out& o) { return o.state == State::Engaged; }));
    }
};

Player at(int64_t id, float x, float y, float threat = 0) {
    Player p;
    p.id = id;
    p.x = x;
    p.y = y;
    p.threat = threat;
    return p;
}

}  // namespace

TEST_CASE("brain: asleep until a player has been within the wake radius for a second") {
    Sim sim;
    sim.players = {at(1, 0, 30)};
    sim.run(5.0f);
    CHECK(sim.last.state == State::Sleeping);
    CHECK(sim.last.clip == Clip::Sleep);
    CHECK(sim.last.invulnerable);
    CHECK(sim.last.refill);
    CHECK(sim.last.target == 0);
    sim.players = {at(1, 0, 23)};
    sim.run(0.9f);
    CHECK(sim.last.state == State::Sleeping);
    sim.run(0.2f);
    CHECK(sim.last.state == State::Waking);
    CHECK(sim.last.clip == Clip::SleepUp);
    CHECK(sim.last.seq == 1);
    CHECK(sim.last.clip_ms < 250.0f);
}

TEST_CASE("brain: a player who only passes through does not wake it") {
    Sim sim;
    sim.players = {at(1, 0, 20)};
    sim.run(0.8f);
    sim.players = {at(1, 0, 40)};
    sim.run(0.5f);
    sim.players = {at(1, 0, 20)};
    sim.run(0.8f);
    CHECK(sim.last.state == State::Sleeping);
}

TEST_CASE("brain: the black dragon needs its count of players at once") {
    Sim sim;
    sim.p.wake_players = 3;
    sim.players = {at(1, 0, 10), at(2, 5, 10)};
    sim.run(5.0f);
    CHECK(sim.last.state == State::Sleeping);
    sim.players.push_back(at(3, -5, 10));
    sim.run(1.2f);
    CHECK(sim.last.state == State::Waking);
}

TEST_CASE("brain: invulnerable through the wake-up, vulnerable once it has ended") {
    Sim sim;
    sim.players = {at(1, 0, 20)};
    REQUIRE(sim.until(3.0f, [](const Out& o) { return o.state == State::Waking; }));
    const float started = sim.t;
    bool vulnerable_early = false, moved = false;
    REQUIRE(sim.until(10.0f, [&](const Out& o) {
        if (o.state == State::Waking && !o.invulnerable) vulnerable_early = true;
        if (o.state == State::Waking && o.order.kind != move::Order::Kind::None) moved = true;
        return o.state == State::Engaged;
    }));
    CHECK_FALSE(vulnerable_early);
    CHECK_FALSE(moved);
    CHECK(sim.t - started == doctest::Approx(sim.p.sleep_up_ms / 1000.0f).epsilon(0.02));
    CHECK_FALSE(sim.last.invulnerable);
    CHECK_FALSE(sim.last.refill);
    CHECK(sim.last.target == 1);   // nobody has hit it: the nearest player is its target
}

TEST_CASE("brain: it charges a player and bites once per bite, standing still through the strike") {
    Sim sim;
    sim.p.only = Attack::Bite;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    bool galloped = false, steered_in_attack = false;
    REQUIRE(sim.until(40.0f, [&](const Out& o) {
        if (o.order.kind == move::Order::Kind::Goto && o.order.gait == move::Gait::Gallop) galloped = true;
        if (o.sub == Sub::Attacking && o.order.kind != move::Order::Kind::None) steered_in_attack = true;
        return o.bite_hit;
    }));
    CHECK(galloped);
    CHECK_FALSE(steered_in_attack);
    CHECK(sim.last.clip == Clip::Bite);
    CHECK(sim.last.clip_ms == doctest::Approx(sim.p.bite_hit_ms).epsilon(0.05));
    // the jaws are in reach of the player, and it faces the player
    const float d = sim.dist_to(0, 22);
    CHECK(d > sim.p.bite_reach - sim.p.bite_slack - 0.5f);
    CHECK(d < sim.p.bite_reach + sim.p.bite_slack + 0.5f);
    CHECK(std::fabs(wrap180(yaw_to(0 - sim.s.x, 22 - sim.s.y) - sim.s.yaw)) < sim.p.bite_angle + 1.0f);
    // the bite ends, then the cooldown: one hit so far, a second bite only after it
    const float hit_at = sim.t;
    REQUIRE(sim.until(5.0f, [](const Out& o) { return o.sub != Sub::Attacking; }));
    CHECK(sim.bites == 1);
    REQUIRE(sim.until(20.0f, [](const Out& o) { return o.bite_hit; }));
    CHECK(sim.bites == 2);
    CHECK(sim.t - hit_at >= sim.p.bite_cd_s);
}

TEST_CASE("brain: a faster attack clip brings the bite's snap sooner") {
    float snap[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        Sim sim;
        sim.p.only = Attack::Bite;
        sim.p.attack_speed = k == 0 ? 1.0f : 1.15f;
        sim.players = {at(1, 0, 22)};
        sim.wake();
        float began = -1;
        REQUIRE(sim.until(40.0f, [&](const Out& o) {
            if (began < 0 && o.clip == Clip::Bite) began = sim.t;
            return o.bite_hit;
        }));
        snap[k] = sim.t - began;
        CHECK(sim.last.rate == doctest::Approx(sim.p.attack_speed));   // from the snap on; up to it bite_windup_rate faster
    }
    const float windup = Params{}.bite_windup_rate;
    CHECK(windup > 1.2f);
    CHECK(snap[0] == doctest::Approx(0.7f / windup).epsilon(0.06));
    CHECK(snap[1] == doctest::Approx(0.7f / windup / 1.15f).epsilon(0.06));
}

TEST_CASE("brain: the windup factor changes the bite and the flame only up to the hit, the take-off factor the leap's jump") {
    for (const Attack a : {Attack::Bite, Attack::Flame, Attack::Leap}) {
        Sim sim;
        sim.p.only = a;
        sim.p.attack_speed = 1.2f;
        sim.p.windup_mul = 1.1f;
        sim.p.takeoff_mul = 0.8f;
        sim.players = {at(1, 0, 22)};
        sim.wake();
        if (a == Attack::Leap) sim.players = {at(1, 0, 30)};   // the leap is for a far target
        const Clip clip = a == Attack::Bite ? Clip::Bite : a == Attack::Flame ? Clip::Flame : Clip::LeapJump;
        REQUIRE(sim.until(40.0f, [&](const Out& o) { return o.clip == clip && o.clip_ms > 100.0f; }));
        if (a == Attack::Leap) {
            CHECK(sim.last.rate == doctest::Approx(1.2f * 0.8f));
            continue;
        }
        CHECK(sim.last.rate == doctest::Approx(1.2f * 1.1f * (a == Attack::Bite ? sim.p.bite_windup_rate : 1.0f)));
        const float hit_ms = a == Attack::Bite ? sim.p.bite_hit_ms : sim.p.flame_on_ms;
        REQUIRE(sim.until(10.0f, [&](const Out& o) { return o.clip_ms >= hit_ms; }));
        CHECK(sim.last.rate == doctest::Approx(1.2f));
    }
}

TEST_CASE("brain: haste speeds every walk and turn order, not the wake-up") {
    float woke[2] = {0, 0}, speed[2] = {0, 0}, turn[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        Sim sim;
        sim.p.haste = k == 0 ? 1.0f : 1.3f;
        sim.players = {at(1, 0, 20)};
        sim.wake();
        woke[k] = sim.t;
        sim.players = {at(1, 0, 60)};   // far off: it charges
        REQUIRE(sim.until(5.0f, [](const Out& o) { return o.order.kind == dragon::move::Order::Kind::Goto; }));
        speed[k] = sim.last.order.speed_mul;
        turn[k] = sim.last.order.turn_mul;
    }
    CHECK(woke[1] == doctest::Approx(woke[0]));
    CHECK(speed[1] == doctest::Approx(1.3f * speed[0]));
    CHECK(turn[1] == doctest::Approx(1.3f * turn[0]));
}

TEST_CASE("brain: keeping its distance it breathes fire in ticks while the clip's fire is on") {
    Sim sim;
    sim.p.only = Attack::Flame;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    REQUIRE(sim.until(40.0f, [](const Out& o) { return o.clip == Clip::Flame; }));
    const float d = sim.dist_to(0, 22);
    CHECK(d >= sim.p.flame_min - 0.5f);
    CHECK(d <= sim.p.flame_max + 0.5f);
    bool tick_off = false;
    REQUIRE(sim.until(10.0f, [&](const Out& o) {
        if (o.flame_tick && !o.flame_on) tick_off = true;
        return o.clip != Clip::Flame;
    }));
    CHECK_FALSE(tick_off);
    const int want = int((sim.p.flame_off_ms - sim.p.flame_on_ms) / 1000.0f / sim.p.flame_tick_s);
    CHECK(sim.ticks >= want - 1);
    CHECK(sim.ticks <= want + 1);
    CHECK(sim.bites == 0);
}

TEST_CASE("brain: a player too close in front is backed away from before the fire") {
    Sim sim;
    sim.p.only = Attack::Flame;
    sim.players = {at(1, 0, 3)};
    sim.wake();
    bool backed = false;
    REQUIRE(sim.until(40.0f, [&](const Out& o) {
        if (o.order.kind == move::Order::Kind::Back) backed = true;
        return o.clip == Clip::Flame;
    }));
    CHECK(backed);
    CHECK(sim.s.y < -1.0f);   // it went back, away from the player in front
}

TEST_CASE("brain: the leap marks the target's spot, comes down on it and slams once") {
    Sim sim;
    sim.p.only = Attack::Leap;
    sim.players = {at(1, 6, 23)};
    sim.wake();
    sim.players = {at(1, 10, 30)};
    REQUIRE(sim.until(20.0f, [](const Out& o) { return o.clip == Clip::LeapJump; }));
    REQUIRE(sim.until(5.0f, [&](const Out& o) { return o.clip_ms >= sim.p.leap_climb_ms; }));
    const float from_x = sim.s.x, from_y = sim.s.y;   // it turns to the target up to the climb, not after
    // out of sight it follows the target: the spot is fixed and marked only leap_mark_s before the slam
    REQUIRE(sim.until(5.0f, [&](const Out& o) { return o.clip_ms >= sim.p.leap_vanish_ms; }));
    const float vanished_at = sim.t;
    CHECK_FALSE(sim.last.marked);
    sim.players = {at(1, 14, 26)};   // the player runs on while the dragon is out of sight
    REQUIRE(sim.until(5.0f, [](const Out& o) { return o.mark; }));
    CHECK(sim.last.marked);
    CHECK(sim.last.land_x == doctest::Approx(14.0f));
    CHECK(sim.last.land_y == doctest::Approx(26.0f));
    CHECK(sim.last.air);
    CHECK(sim.t - vanished_at == doctest::Approx(sim.p.leap_hang_s + sim.p.leap_slam_ms / 1000.0f / sim.p.leap_fall_rate -
                                                 sim.p.leap_mark_s).epsilon(0.08));
    const float marked_at = sim.t;
    // the player leaves the marked spot: the dragon still lands on it
    sim.players = {at(1, 30, 30)};
    REQUIRE(sim.until(5.0f, [](const Out& o) { return o.place; }));
    const float placed_at = sim.t;
    CHECK(sim.s.x == doctest::Approx(14.0f));
    CHECK(sim.s.y == doctest::Approx(26.0f));
    CHECK(sim.s.yaw == doctest::Approx(yaw_to(14.0f - from_x, 26.0f - from_y)));
    CHECK(sim.last.clip == Clip::LeapLand);
    CHECK(sim.last.lift_vox == doctest::Approx(300.0f));
    CHECK(sim.last.back_vox == doctest::Approx(160.0f));
    REQUIRE(sim.until(3.0f, [](const Out& o) { return o.slam; }));
    CHECK(sim.t - marked_at == doctest::Approx(sim.p.leap_mark_s).epsilon(0.08));
    // the fall plays leap_fall_rate times faster up to the slam
    CHECK(sim.t - placed_at == doctest::Approx(sim.p.leap_slam_ms / 1000.0f / sim.p.leap_fall_rate).epsilon(0.08));
    CHECK_FALSE(sim.last.air);        // it stands on the ground from the strike on
    CHECK_FALSE(sim.last.marked);
    CHECK(sim.last.clip_ms >= sim.p.leap_slam_ms);
    REQUIRE(sim.until(5.0f, [](const Out& o) { return o.sub != Sub::Attacking; }));
    CHECK(sim.slams == 1);
    CHECK(sim.marks == 1);
    CHECK(sim.places == 1);
    CHECK(sim.clips.count("leap_jump") == 1);
    CHECK(sim.clips.count("leap_land") == 1);
}

TEST_CASE("brain: a close target is leapt at too, the cooldown running slower the closer it is") {
    Sim sim;
    sim.p.only = Attack::Leap;
    sim.players = {at(1, 0, 5)};
    sim.b.cd_leap = 1000.0f;   // none while it wakes
    sim.wake();
    REQUIRE(sim.last.clip != Clip::LeapJump);
    sim.b.cd_leap = sim.p.leap_cd_s;
    const float d = 5.0f;   // a quarter of leap_min: the cooldown runs at 0.35 + 0.65 x 0.25 of the clock
    const float rate = sim.p.leap_close_rate + (1.0f - sim.p.leap_close_rate) * d / sim.p.leap_min;
    const float t0 = sim.t;
    sim.players = {at(1, sim.s.x, sim.s.y + d)};
    REQUIRE(sim.until(60.0f, [&](const Out& o) {
        sim.players = {at(1, sim.s.x, sim.s.y + d)};   // the target stays 5 blocks off wherever it goes
        return o.clip == Clip::LeapJump;
    }));
    CHECK(sim.t - t0 >= sim.p.leap_cd_s / rate - 0.1f);
    CHECK(sim.t - t0 <= sim.p.leap_cd_s / rate + sim.p.decide_s + 0.1f);
}

TEST_CASE("brain: the leap's lift and fall are the clips' own") {
    CHECK(leap_lift(-1.0f) == 0.0f);
    CHECK(leap_lift(0.23f) == doctest::Approx(0.5f * 260.0f * 0.23f));
    CHECK(leap_lift(1.23f) == doctest::Approx(0.5f * 260.0f * 0.23f + 260.0f + 280.0f));
    float up = 0, back = 0;
    land_offsets(0.0f, up, back);
    CHECK(up == doctest::Approx(300.0f));
    CHECK(back == doctest::Approx(160.0f));
    land_offsets(1.0f, up, back);
    CHECK(up == doctest::Approx(0.0f).epsilon(0.01));
    CHECK(back == doctest::Approx(0.0f));
    land_offsets(0.5f, up, back);
    CHECK(up == doctest::Approx(300.0f * (1.0f - 0.3337f - 0.08315f)));
}

TEST_CASE("brain: the target is the top of the threat among the players within the leash") {
    Sim sim;
    sim.players = {at(1, 0, 15), at(2, 20, 40, 50.0f), at(3, 0, 170, 500.0f)};
    sim.wake();
    sim.run(0.5f);
    CHECK(sim.last.target == 2);    // far but hit it hardest; 3 is past the leash
    sim.players[0].threat = 80.0f;
    sim.run(0.2f);
    CHECK(sim.last.target == 1);    // a taunt writes the same map
    sim.players[0].threat = 0.0f;
    sim.players[1].threat = 0.0f;
    sim.run(3.0f);
    CHECK(sim.last.target != 3);
    CHECK(sim.last.target != 0);    // without hits, the nearest gathers threat by being near
}

TEST_CASE("brain: left alone it walks home, lies down and sleeps with its hp refilled") {
    Sim sim;
    sim.p.only = Attack::Bite;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    sim.players = {at(1, 0, 45)};
    sim.run(6.0f);                   // it follows
    CHECK(sim.last.state == State::Engaged);
    CHECK(sim.dist_to(0, 0) > 5.0f);
    sim.players = {at(1, 0, 200)};   // the player runs out of the leash
    const float left_at = sim.t;
    REQUIRE(sim.until(20.0f, [](const Out& o) { return o.state == State::Returning; }));
    CHECK(sim.t - left_at == doctest::Approx(sim.p.disengage_s).epsilon(0.1));
    CHECK(sim.last.invulnerable);
    REQUIRE(sim.until(120.0f, [](const Out& o) { return o.state == State::LyingDown; }));
    CHECK(sim.dist_to(0, 0) <= sim.p.home_reach + 0.5f);
    CHECK(sim.last.clip == Clip::SleepDown);
    CHECK(sim.last.invulnerable);
    REQUIRE(sim.until(10.0f, [](const Out& o) { return o.state == State::Sleeping; }));
    CHECK(sim.last.refill);
    CHECK(sim.last.clip == Clip::Sleep);
    CHECK(sim.clips.count("sleep_down") == 1);
}

TEST_CASE("brain: a player who comes near while it walks home is fought again with no second wake-up") {
    Sim sim;
    sim.p.only = Attack::Bite;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    sim.players = {at(1, 0, 45)};
    sim.run(8.0f);
    sim.players = {at(1, 0, 200)};
    REQUIRE(sim.until(20.0f, [](const Out& o) { return o.state == State::Returning; }));
    sim.clips.clear();
    sim.players = {at(1, sim.s.x + 5.0f, sim.s.y + 10.0f)};
    sim.run(0.1f);
    CHECK(sim.last.state == State::Engaged);
    CHECK_FALSE(sim.last.invulnerable);
    CHECK(sim.clips.count("sleep_up") == 0);
}

TEST_CASE("brain: past the far limit it gives up at once") {
    Sim sim;
    sim.players = {at(1, 0, 20)};
    sim.wake();
    sim.s.y = sim.p.far_limit + 1.0f;   // dragged out (it cannot be, but the rule is the brain's)
    sim.players = {at(1, 0, sim.p.far_limit + 10.0f)};
    sim.run(0.1f);
    CHECK(sim.last.state == State::Returning);
}

TEST_CASE("brain: after a bite it more often backs off than bites again at once") {
    int keeping = 0, runs = 0;
    for (uint32_t seed = 1; seed <= 40; ++seed) {
        Sim sim;
        sim.b.rng = seed * 2654435761u;
        sim.p.w_leap = 0.0f;
        sim.players = {at(1, 0, 22)};
        sim.wake();
        if (!sim.until(60.0f, [](const Out& o) { return o.bite_hit; })) continue;
        if (!sim.until(5.0f, [](const Out& o) { return o.clip != Clip::Bite; })) continue;   // the bite has ended
        // what it does next: it keeps its distance (or breathes fire at once, which only a dragon keeping its distance does)
        if (!sim.until(5.0f, [](const Out& o) { return o.sub != Sub::None; })) continue;
        ++runs;
        keeping += sim.last.sub == Sub::Keeping || (sim.last.sub == Sub::Attacking && sim.last.attack == Attack::Flame);
    }
    REQUIRE(runs >= 20);
    CHECK(keeping * 2 > runs);
}

TEST_CASE("brain: a far target is charged or leapt at, never waited for") {
    for (uint32_t seed = 1; seed <= 20; ++seed) {
        Sim sim;
        sim.b.rng = seed * 40503u;
        sim.players = {at(1, 0, 22)};
        sim.wake();
        sim.players = {at(1, 0, 35)};
        bool acted = false;
        sim.until(3.0f, [&](const Out& o) {
            acted = acted || o.attack == Attack::Leap || (o.sub == Sub::Charging && o.order.kind == move::Order::Kind::Goto);
            return acted;
        });
        CHECK(acted);
    }
}

// ---- turning, reach and the pace of a fight

TEST_CASE("brain: a player who gets behind it is turned to on the spot and bitten") {
    Sim sim;
    sim.p.only = Attack::Bite;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    REQUIRE(sim.until(40.0f, [](const Out& o) { return o.bite_hit; }));
    REQUIRE(sim.until(5.0f, [](const Out& o) { return o.sub != Sub::Attacking; }));
    // straight behind it, at the bite's reach
    const float r = sim.s.yaw * 0.017453292519943295f;
    sim.players = {at(1, sim.s.x + std::sin(r) * sim.p.bite_reach, sim.s.y - std::cos(r) * sim.p.bite_reach)};
    const float x0 = sim.s.x, y0 = sim.s.y, t0 = sim.t;
    bool faced = false;
    REQUIRE(sim.until(8.0f, [&](const Out& o) {
        faced = faced || o.order.kind == move::Order::Kind::Face;
        return o.bite_hit;
    }));
    CHECK(faced);
    CHECK(sim.t - t0 < 5.0f);                    // half a turn and a bite (the walk's own arc took 7 s for the turn alone)
    CHECK(sim.dist_to(x0, y0) < 4.0f);           // on the spot: no walk round on the clip's circle
}

TEST_CASE("brain: a player circling it does not stay behind it") {
    Sim sim;
    sim.p.only = Attack::Bite;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    REQUIRE(sim.until(40.0f, [](const Out& o) { return o.bite_hit; }));
    // the player runs round the dragon, 7 blocks from it, 6 blocks a second (49 degrees a second)
    float ang = 0.0f, behind_s = 0.0f, worst = 0.0f;
    const int bites0 = sim.bites;
    for (int i = 0; i < int(30.0f / kDt); ++i) {
        ang += 6.0f / 7.0f * kDt;
        sim.players = {at(1, sim.s.x + 7.0f * std::sin(ang), sim.s.y + 7.0f * std::cos(ang))};
        sim.step();
        const float a = std::fabs(wrap180(yaw_to(sim.players[0].x - sim.s.x, sim.players[0].y - sim.s.y) - sim.s.yaw));
        behind_s = a > 100.0f ? behind_s + kDt : 0.0f;
        worst = std::fmax(worst, behind_s);
    }
    MESSAGE("longest time behind it " << worst << " s, bites started " << sim.bites - bites0);
    CHECK(worst < 2.5f);
    CHECK(sim.bites - bites0 >= 3);   // it gets its bites in
}

TEST_CASE("brain: a player circling at the gallop's distance does not flip its charge between walk and gallop") {
    Sim sim;
    sim.p.only = Attack::Bite;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    const float radius = sim.p.bite_reach + sim.p.bite_slack + sim.p.gallop_past;   // right on the gallop's threshold
    float ang = 0.0f, since = 10.0f, min_gap = 10.0f;
    int changes = 0;
    move::Gait prev = move::Gait::Stand;
    for (int i = 0; i < int(30.0f / kDt); ++i) {
        ang += 6.0f / radius * kDt;
        sim.players = {at(1, sim.s.x + radius * std::sin(ang), sim.s.y + radius * std::cos(ang))};
        const Out o = sim.step();
        since += kDt;
        if (o.order.kind != move::Order::Kind::Goto) continue;
        if (prev != move::Gait::Stand && o.order.gait != prev) {
            ++changes;
            min_gap = std::fmin(min_gap, since);
            since = 0.0f;
        }
        prev = o.order.gait;
    }
    MESSAGE("charge gait changes " << changes << ", shortest gap " << min_gap << " s");
    CHECK(min_gap >= 0.69f);
}

TEST_CASE("brain: through a bite's wind-up it keeps turning to the target, and not after the snap") {
    Sim sim;
    sim.p.only = Attack::Bite;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    REQUIRE(sim.until(40.0f, [](const Out& o) { return o.clip == Clip::Bite; }));
    // the player steps to the side as the bite starts
    const float r = sim.s.yaw * 0.017453292519943295f;
    sim.players = {at(1, sim.players[0].x + std::cos(r) * 3.0f, sim.players[0].y + std::sin(r) * 3.0f)};
    const float yaw0 = sim.s.yaw;
    REQUIRE(sim.until(3.0f, [](const Out& o) { return o.bite_hit; }));
    const float turned = std::fabs(wrap180(sim.s.yaw - yaw0));
    CHECK(turned > 5.0f);
    CHECK(turned < sim.p.bite_turn * sim.p.bite_hit_ms / 1000.0f);
    const float yaw1 = sim.s.yaw;
    sim.run(0.5f);
    CHECK(std::fabs(wrap180(sim.s.yaw - yaw1)) < 6.0f);   // only what was left of the turn dies down
}

TEST_CASE("brain: it bites from where its jaws reach, soon after it has woken") {
    Sim sim;
    sim.p.only = Attack::Bite;
    sim.players = {at(1, 4, 20)};
    sim.wake();
    const float t0 = sim.t;
    REQUIRE(sim.until(20.0f, [](const Out& o) { return o.bite_hit; }));
    MESSAGE("first bite " << sim.t - t0 << " s after the wake-up, from " << sim.dist_to(4, 20) << " blocks");
    CHECK(sim.t - t0 < 5.0f);
    CHECK(sim.dist_to(4, 20) > sim.p.bite_reach - sim.p.bite_slack - 0.5f);   // not from on top of the player
    // a target that stands in reach is bitten again as soon as the bite is ready
    const float hit_at = sim.t;
    REQUIRE(sim.until(10.0f, [&](const Out& o) { return o.bite_hit && sim.t > hit_at + 0.1f; }));
    CHECK(sim.t - hit_at < sim.p.bite_cd_s + 2.5f);
}

TEST_CASE("brain: keeping its distance with no fire to breathe, it still bites a player in reach") {
    Sim sim;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    sim.b.sub = Sub::Keeping;
    sim.b.dwell_left = 100.0f;
    sim.b.cd_flame = 100.0f;
    sim.b.cd_leap = 100.0f;
    sim.players = {at(1, sim.s.x, sim.s.y + sim.p.bite_reach)};
    sim.s.yaw = 0.0f;
    REQUIRE(sim.until(3.0f, [](const Out& o) { return o.bite_hit; }));
}

TEST_CASE("brain: a target in the bite's reach gets the fire when it is ready") {
    Sim sim;
    sim.p.flame_min = 3.0f;
    sim.players = {at(1, 0, sim.p.bite_reach)};
    sim.wake();
    Clip first = Clip::Move;
    REQUIRE(sim.until(20.0f, [&](const Out& o) {
        if (o.clip == Clip::Bite || o.clip == Clip::Flame) first = o.clip;
        return first != Clip::Move;
    }));
    CHECK(first == Clip::Flame);
}

TEST_CASE("brain: the fire starts only for a target its cone reaches") {
    Sim sim;
    sim.p.only = Attack::Flame;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    float started_at = -1.0f;
    REQUIRE(sim.until(40.0f, [&](const Out& o) {
        if (o.clip == Clip::Flame && started_at < 0.0f) started_at = sim.dist_to(sim.players[0].x, sim.players[0].y);
        return o.flame_tick;
    }));
    CHECK(started_at <= sim.p.flame_max + 0.2f);
    CHECK(started_at >= sim.p.flame_min - 0.2f);
    // a player who stays far out is walked up to, not breathed at from out of range
    Sim far;
    far.p.only = Attack::Flame;
    far.players = {at(1, 0, 22)};
    far.wake();
    far.players = {at(1, 0, 60)};
    bool fire_far = false;
    far.until(2.0f, [&](const Out& o) {
        fire_far = fire_far || (o.clip == Clip::Flame && far.dist_to(0, 60) > far.p.flame_max + 0.5f);
        return false;
    });
    CHECK_FALSE(fire_far);
}

TEST_CASE("brain: a player 70 blocks from its home is still fought") {
    Sim sim;
    sim.p.only = Attack::Bite;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    sim.players = {at(1, 0, 70)};
    sim.run(4.0f);
    CHECK(sim.last.state == State::Engaged);
    CHECK(sim.last.target == 1);
    REQUIRE(sim.until(40.0f, [](const Out& o) { return o.bite_hit; }));
    CHECK(sim.dist_to(0, 0) > 55.0f);
}

TEST_CASE("brain: with nobody to fight it heads home at once, then gives up and comes all the way") {
    Sim sim;
    sim.p.only = Attack::Bite;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    sim.players = {at(1, 0, 60)};
    REQUIRE(sim.until(40.0f, [&](const Out&) { return sim.dist_to(0, 0) > 40.0f; }));
    sim.players = {at(1, 0, 400)};   // gone
    const float left_at = sim.t, far = sim.dist_to(0, 0);
    sim.run(1.0f);
    CHECK(sim.last.state == State::Engaged);
    CHECK(sim.last.order.kind == move::Order::Kind::Goto);   // on its way home already
    CHECK(sim.last.order.gx == doctest::Approx(0.0f));
    CHECK(sim.last.order.gy == doctest::Approx(0.0f));
    REQUIRE(sim.until(10.0f, [](const Out& o) { return o.state == State::Returning; }));
    CHECK(sim.t - left_at == doctest::Approx(sim.p.disengage_s).epsilon(0.1));
    bool galloped = false, stood = false;
    REQUIRE(sim.until(60.0f, [&](const Out& o) {
        galloped = galloped || o.order.gait == move::Gait::Gallop;
        stood = stood || (o.state == State::Returning && sim.mv.gait == move::Gait::Stand && sim.dist_to(0, 0) > sim.p.home_reach + 1.0f && sim.t > left_at + sim.p.disengage_s + 0.5f);
        return o.state == State::LyingDown;
    }));
    CHECK(galloped);          // a long way home is not walked at 1.5 blocks a second
    CHECK_FALSE(stood);
    CHECK(far > 30.0f);
    CHECK(sim.dist_to(0, 0) <= sim.p.home_reach + 0.5f);
    CHECK(sim.t - left_at < 35.0f);
}

TEST_CASE("brain: each dragon wakes by its own players, and a hit on a sleeper does not wake it") {
    // two dragons, 100 blocks apart, each with its own brain; one player, seen by each from its own home
    Sim first, second;
    auto put = [&](float x, float y, float threat) {
        first.players = {at(1, x, y, threat)};
        second.players = {at(1, x, y - 100.0f, threat)};   // the second one's home is 100 blocks north of the first's
    };
    put(0, 120, 0);    // 20 from the second, 120 from the first
    for (int i = 0; i < 100; ++i) first.step(), second.step();
    CHECK(second.last.state == State::Waking);
    CHECK(first.last.state == State::Sleeping);
    for (int i = 0; i < 400; ++i) first.step(), second.step();
    CHECK(second.last.state == State::Engaged);
    CHECK(second.last.target == 1);
    CHECK(first.last.state == State::Sleeping);
    put(0, 15, 0);     // over to the first
    for (int i = 0; i < 400; ++i) first.step(), second.step();
    CHECK(first.last.state == State::Engaged);
    CHECK(first.last.target == 1);
    // a hit on a sleeping dragon (threat on it from out of its wake radius) does not wake it
    Sim asleep;
    asleep.players = {at(1, 0, 45, 0.0f)};
    asleep.run(2.0f);
    asleep.players[0].threat = 50.0f;
    asleep.run(5.0f);
    CHECK(asleep.last.state == State::Sleeping);
    CHECK(asleep.last.invulnerable);
}

// A pet (Player::pet) is a target by the threat it earns, or alone; it never wakes the dragon.
TEST_CASE("brain: a pet alone does not wake it, but an engaged dragon with only a pet in reach fights it") {
    Sim sim;
    Player pet = at(7, 0, 10);
    pet.pet = true;
    sim.players = {pet};
    sim.run(5.0f);
    CHECK(sim.last.state == State::Sleeping);
    sim.players = {at(1, 0, 20)};
    sim.wake();
    sim.players = {pet};   // the owner is out of reach, the pet is within the leash
    REQUIRE(sim.until(5.0f, [](const Out& o) { return o.target == 7; }));
    CHECK(sim.last.state == State::Engaged);
}

TEST_CASE("brain: a player stays the target over a pet with no threat, the pet with the top threat is the target") {
    Sim sim;
    sim.players = {at(1, 0, 20)};
    sim.wake();
    Player pet = at(7, 0, 8);   // nearer than the player
    pet.pet = true;
    sim.players = {at(1, 0, 20), pet};
    sim.run(3.0f);
    CHECK(sim.last.target == 1);
    sim.players[1].threat = 40.0f;   // the pet hurt it
    sim.run(0.5f);
    CHECK(sim.last.target == 7);
}

// ---- no clip twitch, no waiting after a bite

TEST_CASE("brain: a player moving around it never makes the body flip clips tick after tick") {
    for (uint32_t seed = 1; seed <= 12; ++seed) {
        Sim sim;
        sim.b.rng = seed * 2654435761u;
        sim.p.w_leap = 0.0f;
        sim.players = {at(1, 0, 22)};
        sim.wake();
        const float radius = 7.0f + float(seed);
        float ang = float(seed);
        move::Pick prev = move::pick_of(sim.s, sim.mv, kScale);
        std::vector<float> changes;
        size_t worst = 0;
        for (int i = 0; i < int(40.0f / kDt); ++i) {
            ang += 5.0f / radius * kDt;
            sim.players = {at(1, sim.s.x + radius * std::sin(ang), sim.s.y + radius * std::cos(ang))};
            const Out o = sim.step();
            const move::Pick pk = move::pick_of(sim.s, sim.mv, kScale);
            if (o.clip == Clip::Move && !(pk == prev)) changes.push_back(sim.t);
            prev = pk;
            while (!changes.empty() && sim.t - changes.front() > 1.0f) changes.erase(changes.begin());
            worst = std::max(worst, changes.size());
        }
        CHECK(worst <= 5);
    }
}

TEST_CASE("brain: with the fire cooling and the bite ready it goes in, it does not stand and wait") {
    Sim sim;
    sim.p.w_leap = 0.0f;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    sim.players = {at(1, sim.s.x, sim.s.y + 14.0f)};
    sim.b.sub = Sub::Keeping;
    sim.b.dwell_left = 100.0f;
    sim.b.cd_bite = 0.0f;
    sim.b.cd_flame = 8.0f;
    CHECK(sim.until(4.0f, [](const Out& o) { return o.bite_hit; }));
    CHECK(sim.b.cd_flame > 0.0f);
}

// ---- a den's dragon: it stays in its room, gives up when everyone in it has left or died, and is whole again
// as soon as it gives up.
namespace {
void den_room(Sim& sim) {
    sim.p.room = true;
    sim.p.room_cx = 0.0f, sim.p.room_cy = 0.0f;
    sim.p.room_ax = 80.0f, sim.p.room_ay = 60.0f;
}
}  // namespace

TEST_CASE("brain den: a player out of the room is no target, so it gives up, though the leash would hold them") {
    Sim sim;
    den_room(sim);
    sim.p.only = Attack::Bite;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    sim.players = {at(1, 0, 75)};   // past the room's 60 north, well within the 100 leash
    const float left_at = sim.t;
    REQUIRE(sim.until(10.0f, [](const Out& o) { return o.state == State::Returning; }));
    CHECK(sim.t - left_at == doctest::Approx(sim.p.disengage_s).epsilon(0.1));
}

TEST_CASE("brain den: a player who dies (gone from the living) ends the fight, its hp refilled at once") {
    Sim sim;
    den_room(sim);
    sim.p.only = Attack::Bite;
    sim.players = {at(1, 0, 22)};
    sim.wake();
    sim.run(2.0f);
    CHECK_FALSE(sim.last.refill);
    sim.players.clear();
    REQUIRE(sim.until(10.0f, [](const Out& o) { return o.state == State::Returning; }));
    CHECK(sim.last.refill);   // whole again as it turns home, not only once asleep
    CHECK(sim.last.invulnerable);
    sim.players = {at(2, sim.s.x, sim.s.y + 12.0f)};   // woken again on its way home: it fights, whole
    sim.run(0.1f);
    CHECK(sim.last.state == State::Engaged);
}

TEST_CASE("brain den: chasing a player at the room's edge it never walks out of the room, nor leaps out") {
    for (int only = 0; only < 2; ++only) {
        Sim sim;
        den_room(sim);
        sim.p.only = only ? Attack::Leap : Attack::Bite;
        sim.players = {at(1, 0, 22)};
        sim.wake();
        float worst = 0.0f;
        for (int k = 0; k < 600; ++k) {   // the player walks round the room's edge, just inside it
            const float a = float(k) * 0.01f;
            sim.players = {at(1, 80.0f * 1.05f * std::sin(a), 60.0f * 1.05f * std::cos(a))};
            for (int i = 0; i < 5; ++i) sim.step();
            const float u = sim.s.x / 80.0f, v = sim.s.y / 60.0f;
            worst = std::fmax(worst, std::sqrt(u * u + v * v));
        }
        MESSAGE("attack ", only ? "leap" : "bite", ": furthest out ", worst, " of the room's ellipse");
        CHECK(sim.last.state == State::Engaged);
        CHECK(worst <= sim.p.room_keep + 0.1f);
    }
}

TEST_CASE("brain den: a player above the room's ends (the cave, its mouth) does not wake it") {
    Sim sim;
    den_room(sim);
    sim.p.wake_radius = 100.0f;
    sim.players = {at(1, 0, 70)};
    sim.run(3.0f);
    CHECK(sim.last.state == State::Sleeping);
}
