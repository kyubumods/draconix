// draconix: the baked gaits' steering and clip pick (src/move.hpp), on scripted paths. No game.
#include "doctest.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "move.hpp"

#ifndef DB_MOD_DIR
#error "DB_MOD_DIR must name mods-gameplay/draconix"
#endif

using namespace dragon;
using namespace dragon::move;

namespace {

constexpr float kScale = 0.126f;
constexpr float kDt = 0.02f;

struct Plain {
    Ground operator()(float, float) {
        Ground g;
        g.ok = true;
        g.top = 10.0f;
        return g;
    }
};

SteerState on_plain() {
    SteerState s;
    s.z = 10.0f;
    return s;
}

struct Trace {
    std::set<std::string> clips;   // every clip picked
    std::vector<Pick> picks;       // each change
    float max_turn = 0, max_curv = 0, max_side = 0, min_x = 0, max_x = 0;
    bool turned_standing = false;
    int steps = 0;
    SteerResult last = SteerResult::Moved;
};

// Runs a Goto until it has arrived and stands (or max_s seconds).
Trace go(SteerState& s, Mover& m, Gait gait, float gx, float gy, float max_s) {
    Plain t;
    SteerParams p;
    Trace tr;
    Order o;
    o.kind = Order::Kind::Goto;
    o.gait = gait;
    o.gx = gx;
    o.gy = gy;
    const float curv = info(gait).turn / (info(gait).speed * kScale);   // degrees a block: the clip's arc
    for (; tr.steps < int(max_s / kDt); ++tr.steps) {
        const float yaw0 = s.yaw, x0 = s.x, y0 = s.y;
        tr.last = move_step(s, m, o, kDt, t, p, kScale);
        if (tr.last == SteerResult::Arrived) o.kind = Order::Kind::None;
        const Pick pk = pick_of(s, m, kScale);
        tr.clips.insert(clip_of(pk));
        if (tr.picks.empty() || !(tr.picks.back() == pk)) tr.picks.push_back(pk);
        const float turned = std::fabs(wrap180(s.yaw - yaw0)), walked = std::sqrt((s.x - x0) * (s.x - x0) + (s.y - y0) * (s.y - y0));
        tr.max_turn = std::fmax(tr.max_turn, turned / kDt);
        if (turned > 1e-5f && s.speed <= 0.0f) tr.turned_standing = true;
        if (s.speed > 0.05f) tr.max_curv = std::fmax(tr.max_curv, std::fabs(s.turn) / s.speed / curv);
        (void)walked;
        tr.min_x = std::fmin(tr.min_x, s.x);
        tr.max_x = std::fmax(tr.max_x, s.x);
        if (m.gait == Gait::Stand) break;
    }
    return tr;
}

float dist_to(const SteerState& s, float gx, float gy) { return std::sqrt((s.x - gx) * (s.x - gx) + (s.y - gy) * (s.y - gy)); }

}  // namespace

TEST_CASE("move: the gaits' numbers are the ones in the clips' headers") {
    for (int g = 1; g < 4; ++g)
        for (int v = 0; v < 3; ++v) {
            const GaitInfo& gi = kGaits[g];
            std::ifstream f(std::string(DB_MOD_DIR) + "/data/" + gi.clip[v] + ".anim.toml", std::ios::binary);
            REQUIRE(f.good());
            std::string line, head;
            float speed = 0, turn = 0, pivot = 0, duration = 0;
            bool got = false;
            for (int n = 0; n < 12 && std::getline(f, line); ++n) {
                if (std::sscanf(line.c_str(), "# the game moves it at %f voxels a second and turns it at %f degrees a second (left +) about the point %f", &speed,
                                &turn, &pivot) == 3)
                    got = true;
                std::sscanf(line.c_str(), "duration = %f", &duration);
            }
            INFO(gi.clip[v]);
            REQUIRE(got);
            CHECK(std::fabs(speed) == doctest::Approx(gi.speed));
            CHECK((speed < 0) == (Gait(g) == Gait::Back));
            CHECK(turn == doctest::Approx(gi.turn * float(v - 1)));
            CHECK(pivot == doctest::Approx(gi.pivot));
            CHECK(duration == doctest::Approx(gi.cycle_ms));
        }
}

TEST_CASE("move: the companion gallops on its own clips, the boss on the old ones") {
    for (int v = 0; v < 3; ++v) {
        std::ifstream f(std::string(DB_MOD_DIR) + "/data/" + kPetGallop.clip[v] + ".anim.toml", std::ios::binary);
        REQUIRE(f.good());
        std::string line;
        float speed = 0, turn = 0, pivot = 0, duration = 0;
        bool got = false;
        for (int n = 0; n < 12 && std::getline(f, line); ++n) {
            if (std::sscanf(line.c_str(), "# the game moves it at %f voxels a second and turns it at %f degrees a second (left +) about the point %f", &speed,
                            &turn, &pivot) == 3)
                got = true;
            std::sscanf(line.c_str(), "duration = %f", &duration);
        }
        INFO(kPetGallop.clip[v]);
        REQUIRE(got);
        CHECK(speed == doctest::Approx(kPetGallop.speed));
        CHECK(turn == doctest::Approx(kPetGallop.turn * float(v - 1)));
        CHECK(pivot == doctest::Approx(kPetGallop.pivot));
        CHECK(duration == doctest::Approx(kPetGallop.cycle_ms));
        CHECK(gait_of_clip(kPetGallop.clip[v]) == Gait::Gallop);
    }
    const Pick left{Gait::Gallop, 1}, walk{Gait::Walk, 0};
    CHECK(std::string(clip_of(left)) == "gallop_left");
    CHECK(std::string(clip_of(left, true)) == "pet_gallop_left");
    CHECK(std::string(clip_of(walk, true)) == "walk");
    const Play turn = switch_clip(left, "pet_gallop", 500.0f, true);   // same gait: the phase is kept
    CHECK(std::string(turn.clip) == "pet_gallop_left");
    CHECK(turn.start_ms == 500.0f);
}

TEST_CASE("move: straight to a goal ahead: the walk clip only, then the idle") {
    SteerState s = on_plain();
    Mover m;
    const Trace tr = go(s, m, Gait::Walk, 0.0f, 12.0f, 60.0f);
    CHECK(m.gait == Gait::Stand);
    CHECK(dist_to(s, 0.0f, 12.0f) < 1.0f);
    CHECK(std::fabs(s.yaw) < 0.01f);
    CHECK(tr.clips == std::set<std::string>{"walk", "idle"});
    REQUIRE(tr.picks.size() == 2);
    CHECK(tr.picks[0].gait == Gait::Walk);
    CHECK(tr.picks[1].gait == Gait::Stand);
    CHECK(s.speed == 0.0f);
}

TEST_CASE("move: a goal 60 degrees to the left is walked on the left clip's arc, then straight") {
    SteerState s = on_plain();
    Mover m;
    const float gx = -std::sin(60.0f * 0.0174533f) * 20.0f, gy = std::cos(60.0f * 0.0174533f) * 20.0f;
    const Trace tr = go(s, m, Gait::Walk, gx, gy, 90.0f);
    CHECK(m.gait == Gait::Stand);
    CHECK(dist_to(s, gx, gy) < 1.0f);
    CHECK(tr.clips.count("walk_left") == 1);
    CHECK(tr.clips.count("walk_right") == 0);   // no hunting past the goal's heading
    CHECK(tr.max_turn <= 25.0f * 1.01f);
    CHECK(tr.max_curv <= 1.001f);               // never tighter than the clip's arc: the feet stay planted
    CHECK_FALSE(tr.turned_standing);
    REQUIRE(tr.picks.size() >= 3);
    CHECK(tr.picks[0].variant == 1);            // it starts into the turn
    CHECK(tr.picks[tr.picks.size() - 2].variant == 0);
}

TEST_CASE("move: a goal behind is reached on a curve, never by turning on the spot") {
    SteerState s = on_plain();
    Mover m;
    const Trace tr = go(s, m, Gait::Walk, 0.0f, -15.0f, 120.0f);
    CHECK(m.gait == Gait::Stand);
    CHECK(dist_to(s, 0.0f, -15.0f) < 1.0f);
    CHECK_FALSE(tr.turned_standing);
    CHECK(tr.max_curv <= 1.001f);
    const float r = turn_radius(Gait::Walk, kScale);
    CHECK(tr.max_x - tr.min_x > 1.5f * r);      // it went round: about one turn circle wide
    CHECK(tr.max_turn <= 25.0f * 1.01f);
}

TEST_CASE("move: a goal inside the turn circle is walked past and come back to") {
    SteerState s = on_plain();
    Mover m;
    const Trace tr = go(s, m, Gait::Walk, -2.0f, 0.5f, 120.0f);   // beside the dragon, nearer than the circle's radius
    CHECK(m.gait == Gait::Stand);
    CHECK(dist_to(s, -2.0f, 0.5f) < 1.0f);
    CHECK(tr.max_curv <= 1.001f);
}

TEST_CASE("move: the gallop keeps its own arc and arrives") {
    SteerState s = on_plain();
    Mover m;
    const Trace tr = go(s, m, Gait::Gallop, 30.0f, -40.0f, 120.0f);
    CHECK(m.gait == Gait::Stand);
    CHECK(dist_to(s, 30.0f, -40.0f) < 2.0f);
    CHECK(tr.clips.count("gallop_right") == 1);
    CHECK(tr.clips.count("walk") == 0);
    CHECK(tr.max_turn <= 35.0f * 1.01f);
    CHECK(tr.max_curv <= 1.001f);
}

TEST_CASE("move: backing off is straight back, no turn, and a change of direction passes through a stop") {
    SteerState s = on_plain();
    Mover m;
    Plain t;
    SteerParams p;
    Order o;
    o.kind = Order::Kind::Back;
    for (int i = 0; i < 200; ++i) move_step(s, m, o, kDt, t, p, kScale);   // 4 s
    CHECK(std::string(clip_of(pick_of(s, m, kScale))) == "walk_back");
    CHECK(s.yaw == 0.0f);
    CHECK(s.x == doctest::Approx(0.0f));
    CHECK(s.speed == doctest::Approx(-8.75f * kScale * kPace));
    CHECK(s.y < -2.0f);
    CHECK(s.y > -4.0f * 8.75f * kScale * kPace - 0.01f);
    // a goal ahead now: it first slows to a stop (still the back clip's gait), then walks
    o.kind = Order::Kind::Goto;
    o.gait = Gait::Walk;
    o.gx = 0.0f;
    o.gy = 10.0f;
    bool stood = false, back_after_forward = false;
    for (int i = 0; i < 400; ++i) {
        const float before = s.speed;
        move_step(s, m, o, kDt, t, p, kScale);
        if (before < 0.0f && s.speed > 0.0f) stood = false, back_after_forward = true;   // it may not jump over the stop
        if (s.speed == 0.0f) stood = true;
        if (s.speed > 0.0f) break;
    }
    CHECK(stood);
    CHECK_FALSE(back_after_forward);
    CHECK(m.gait == Gait::Walk);
}

TEST_CASE("move: clip switches keep the phase within a gait and start afresh between gaits") {
    Pick left{Gait::Walk, 1}, straight{Gait::Walk, 0}, gallop{Gait::Gallop, 0}, stand{};
    Play a = switch_clip(left, "walk", 700.0f);
    CHECK(a.play);
    CHECK(std::string(a.clip) == "walk_left");
    CHECK(a.start_ms == 700.0f);
    CHECK(a.fade_ms == kVariantFadeMs);
    a = switch_clip(straight, "walk_right", 1234.0f);
    CHECK(a.start_ms == 1234.0f);
    a = switch_clip(gallop, "walk", 700.0f);
    CHECK(std::string(a.clip) == "gallop");
    CHECK(a.start_ms == 0.0f);
    CHECK(a.fade_ms == kGaitFadeMs);
    a = switch_clip(Pick{Gait::Back, 0}, "walk", 700.0f);   // the same cycle, but the steps run the other way
    CHECK(a.start_ms == 0.0f);
    CHECK_FALSE(switch_clip(straight, "walk", 10.0f).play);
    a = switch_clip(stand, "gallop_left", 300.0f);
    CHECK(std::string(a.clip) == "idle");
    CHECK_FALSE(switch_clip(stand, "sleep", 0.0f).play);   // the brain's clips are left alone
    CHECK_FALSE(switch_clip(stand, "bite", 0.0f).play);
    CHECK_FALSE(switch_clip(stand, "idle", 0.0f).play);
    a = switch_clip(straight, "sleep", 500.0f);
    CHECK(a.play);
    CHECK(a.start_ms == 0.0f);
}

TEST_CASE("move: the playback rate follows the speed, within its bounds") {
    const float ws = 17.5f * kScale * kPace;   // the walk on the ground (the clip times kPace)
    CHECK(clip_rate(Gait::Walk, ws, kScale) == doctest::Approx(1.0f));
    CHECK(clip_rate(Gait::Walk, 0.8f * ws, kScale) == doctest::Approx(0.8f));
    CHECK(clip_rate(Gait::Walk, 0.1f * ws, kScale) == doctest::Approx(kRateMin));
    CHECK(clip_rate(Gait::Walk, 3.0f * ws, kScale) == doctest::Approx(kRateMax));
    CHECK(clip_rate(Gait::Back, -8.75f * kScale * kPace, kScale) == doctest::Approx(1.0f));
    CHECK(clip_rate(Gait::Stand, 1.0f, kScale) == doctest::Approx(1.0f));
}

// ---- more than the clips hold: Face and the factors

TEST_CASE("move: Face turns the dragon to a point behind it nearly on the spot, eased, on the walk's turn clip") {
    Plain t;
    SteerParams p;
    SteerState s = on_plain();
    Mover m;
    Order o;
    o.kind = Order::Kind::Face;
    o.gx = 3.0f;
    o.gy = -10.0f;   // behind, a little to the right
    o.face_rate = 110.0f;
    std::set<std::string> clips;
    float max_rate = 0, max_jump = 0, last_turn = 0, secs = 0;
    SteerResult r = SteerResult::Moved;
    for (int i = 0; i < 1000 && (i == 0 || m.gait != Gait::Stand); ++i) {
        const float yaw0 = s.yaw;
        r = move_step(s, m, o, kDt, t, p, kScale);
        if (r == SteerResult::Arrived) o.kind = Order::Kind::None;
        clips.insert(clip_of(pick_of(s, m, kScale)));
        const float rate = wrap180(s.yaw - yaw0) / kDt;
        max_rate = std::fmax(max_rate, std::fabs(rate));
        max_jump = std::fmax(max_jump, std::fabs(rate - last_turn));
        last_turn = rate;
        secs += kDt;
    }
    CHECK(m.gait == Gait::Stand);
    CHECK(std::fabs(wrap180(yaw_to(o.gx - s.x, o.gy - s.y) - s.yaw)) < 12.0f);
    CHECK(secs < 3.2f);                              // 163 degrees: the walk's own arc takes 6.5 s
    CHECK(max_rate <= 110.0f * 1.01f);
    CHECK(max_rate > 90.0f);
    CHECK(max_jump < 12.0f);                         // the rate builds up and dies down: no snap (the body's weight)
    CHECK(std::sqrt(s.x * s.x + s.y * s.y) < 2.5f);  // on the spot (the centre swings about the clips' pivot)
    CHECK(clips.count("walk_right") == 1);
    CHECK(clips.count("walk_left") == 0);
    CHECK(clips.count("gallop") == 0);
}

TEST_CASE("move: an order's speed and turn factors make the walk faster and its arc tighter") {
    Plain t;
    SteerParams p;
    float time[2] = {0, 0}, width[2] = {0, 0}, top[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        SteerState s = on_plain();
        Mover m;
        Order o;
        o.kind = Order::Kind::Goto;
        o.gait = Gait::Walk;
        o.gx = 0.0f;
        o.gy = -15.0f;
        if (k == 1) {
            o.speed_mul = 1.7f;
            o.turn_mul = 2.2f;
        }
        float min_x = 0, max_x = 0;
        for (int i = 0; i < 20000; ++i) {
            const SteerResult r = move_step(s, m, o, kDt, t, p, kScale);
            if (r == SteerResult::Arrived) o.kind = Order::Kind::None;
            min_x = std::fmin(min_x, s.x);
            max_x = std::fmax(max_x, s.x);
            top[k] = std::fmax(top[k], s.speed);
            time[k] += kDt;
            if (m.gait == Gait::Stand) break;
        }
        CHECK(dist_to(s, 0.0f, -15.0f) < 1.0f);
        width[k] = max_x - min_x;
    }
    const float ws = 17.5f * kScale * kPace;   // the walk on the ground (the clip times kPace)
    CHECK(top[0] == doctest::Approx(ws).epsilon(0.01));
    CHECK(top[1] == doctest::Approx(1.7f * ws).epsilon(0.01));
    CHECK(time[1] < 0.6f * time[0]);
    CHECK(width[1] < 0.85f * width[0]);   // radius x 1.7 / 2.2
    CHECK(clip_rate(Gait::Walk, 1.7f * ws, kScale) == doctest::Approx(1.7f));   // the clip keeps pace with the feet
}

TEST_CASE("move: face_step turns a standing body to a point at its rate, eased in and out") {
    SteerState s = on_plain();
    float turn = 0, max_rate = 0, secs = 0;
    for (int i = 0; i < 400; ++i) {
        const float yaw0 = s.yaw;
        face_step(s, turn, -10.0f, 0.0f, 60.0f, kDt);   // due west: 90 degrees to the left
        max_rate = std::fmax(max_rate, std::fabs(wrap180(s.yaw - yaw0)) / kDt);
        secs += kDt;
        if (i == 5) CHECK(std::fabs(turn) < 60.0f);     // not at its full rate at once
        if (std::fabs(wrap180(90.0f - s.yaw)) < 1.0f) break;
    }
    CHECK(max_rate <= 60.0f * 1.01f);
    CHECK(secs > 1.5f);
    CHECK(secs < 3.5f);
    CHECK(s.x == 0.0f);
    CHECK(s.y == 0.0f);
}
