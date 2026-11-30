// The pet's route over the blocks, and the turn of a blocked body (draconix/src/path.hpp, move.hpp). No game needed.
#include "doctest.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "egg/pet.hpp"
#include "path.hpp"

using namespace dragon;

namespace {

// Heights by block: a notch with a back wall, a tall pillar on the goal's side and a ledge on the other.
float notch_height(int x, int y) {
    if (y >= 3) return 8.0f;
    if (x >= -4 && x <= -2 && y >= -2) return 8.0f;
    if (x >= 2 && y >= -2) return 2.0f;
    return 0.0f;
}

// A slot one block wide, closed at its north end: a body in it can neither walk on nor sidestep.
float slot_height(int x, int y) { return y >= 3 || (y >= 0 && x != 0) ? 8.0f : 0.0f; }

// A cup: walls all round, nothing leads out.
float cup_height(int x, int y) { return std::abs(x) >= 5 || std::abs(y) >= 5 ? 8.0f : 0.0f; }

// A pocket open only to the south, its goal just behind its closed north end: leaving means walking away from the goal first.
float pocket_height(int x, int y) {
    if (y >= -6 && y <= 4 && std::abs(x) >= 4 && std::abs(x) <= 5) return 8.0f;
    if (y >= 3 && y <= 4 && std::abs(x) <= 5) return 8.0f;
    return 0.0f;
}

// A stair of one-block steps going up north.
float stair_height(int, int y) { return y < 2 ? 0.0f : y >= 8 ? 6.0f : float(y - 2); }

using Height = float (*)(int, int);

Ground read(Height h, int x, int y, float zfrom) {
    Ground g;
    float top = h(x, y);
    if (top > zfrom + 1.0f) top = std::floor(zfrom) + 1.0f;   // the scan starts inside the wall
    g.ok = true;
    g.top = top;
    return g;
}

struct Column {
    Height h;
    int calls = 0;
    Ground operator()(int x, int y, float zfrom) {
        ++calls;
        return read(h, x, y, zfrom);
    }
};

struct Terrain {
    Height h;
    float zfrom;
    Ground operator()(float x, float y) { return read(h, int(std::floor(x)), int(std::floor(y)), zfrom); }
};

const float kScale = 0.0158f;

SteerParams pet_params() {
    SteerParams p;
    p.body_length = kScale * 190.0f;
    p.leg_height = 0.25f * p.body_length;
    return p;
}

struct Walk {
    SteerState s;
    move::Mover m;
    path::Nav nav;
    SteerParams p = pet_params();
    bool routed = false;
    float highest = -1e9f;   // the highest ground it stood on
    float x0, y0;

    Walk(float x, float y, float yaw, float z = 0.0f) : x0(x), y0(y) {
        s.x = x;
        s.y = y;
        s.yaw = yaw;
        s.z = z;
        put_on(s, z);
    }

    // Walks toward (gx, gy) until within `reach`, or `seconds` have passed; the seconds taken, or -1.
    float go(Height h, float gx, float gy, float gz, float reach, float seconds, bool use_route = true) {
        const float dt = 1.0f / 60.0f;
        Column c{h};
        for (int i = 0; i < int(seconds * 60.0f); ++i) {
            if (std::hypot(gx - s.x, gy - s.y) <= reach) return float(i) * dt;
            double tx = gx, ty = gy;
            if (use_route) routed = path::nav_step(nav, s.x, s.y, s.h, gx, gy, gz, reach, dt, c, path::Rules{p.leg_height}, tx, ty) || routed;
            const move::Order o = pet::goto_order(false, float(tx), float(ty), kScale);
            Terrain t{h, s.z + 3.0f};
            const SteerResult r = move::move_step(s, m, o, dt, t, p, kScale);
            if (use_route) path::nav_after(nav, r == SteerResult::Blocked, dt);
            fade_step(s, dt);
            highest = std::fmax(highest, s.h);
        }
        return -1.0f;
    }
};

}  // namespace

TEST_CASE("path: a route goes round the pillar without cutting a corner") {
    Column c{notch_height};
    path::Search s;
    s.start({0, 0, 0.0f}, -9, 1, 0.0f, 1.5f, path::Rules{});
    int ticks = 0;
    while (s.run(c, path::kExpandPerTick) == path::Search::State::Running && ticks < 200) ++ticks;
    REQUIRE(s.state() == path::Search::State::Found);
    int px = 0, py = 0, south = 0;
    float pz = 0.0f;
    for (const path::Cell& p : s.cells()) {
        south = std::min(south, p.y);
        CHECK(p.z <= pz + 1.0f);
        CHECK(notch_height(p.x, p.y) == doctest::Approx(p.z));
        if (p.x != px && p.y != py) {   // a diagonal passes between two open cells
            CHECK(notch_height(px, p.y) <= pz + 1.0f);
            CHECK(notch_height(p.x, py) <= pz + 1.0f);
        }
        px = p.x;
        py = p.y;
        pz = p.z;
    }
    CHECK(south < -2);   // it went round the south end of the pillar
}

TEST_CASE("path: a search spreads over ticks and ends with nothing when no way leads out") {
    Column c{cup_height};
    path::Search s;
    s.start({0, 0, 0.0f}, 12, 0, 0.0f, 1.5f, path::Rules{});
    CHECK(s.run(c, 3) == path::Search::State::Running);
    int ticks = 0;
    while (s.run(c, path::kExpandPerTick) == path::Search::State::Running && ticks < 400) ++ticks;
    CHECK(s.state() == path::Search::State::None);
}

TEST_CASE("path: stairs of one block are walked, a wall of two is not") {
    Column c{stair_height};
    path::Search s;
    s.start({0, 0, 0.0f}, 0, 10, 6.0f, 1.5f, path::Rules{});
    int ticks = 0;
    while (s.run(c, path::kExpandPerTick) == path::Search::State::Running && ticks < 200) ++ticks;
    CHECK(s.state() == path::Search::State::Found);
    float out = 0.0f;
    Column wall{notch_height};
    CHECK_FALSE(path::step_to(wall, 0.0f, -2, 0, path::Rules{}, out));
    CHECK_FALSE(path::line_clear(wall, 0.5, 0.5, 0.0f, -9.5, 1.5, path::Rules{}));
    CHECK(path::line_clear(wall, 0.5, -3.5, 0.0f, -9.5, -3.5, path::Rules{}));
}

TEST_CASE("path: running out of cells is not reported as no way") {
    Column open{[](int, int) { return 0.0f; }};
    path::Search s;
    s.start({0, 0, 0.0f}, 2000, 0, 50.0f, 1.5f, path::Rules{});   // open land, and a goal at a height it never reaches
    int ticks = 0;
    while (s.run(open, path::kExpandPerTick) == path::Search::State::Running && ticks < 2000) ++ticks;
    CHECK(s.state() == path::Search::State::Limit);
}

TEST_CASE("path: a flying pet's walk check finds a walk, and says so only then") {
    Column open{[](int, int) { return 0.0f; }};
    path::WalkCheck yes;
    bool ok = false;
    for (int i = 0; i < 30 && !ok; ++i) ok = path::walk_check(yes, {0, 0, 0.0f}, 12, 0, 0.0f, 3.0f, 1.0f / 60.0f, open, path::Rules{});
    CHECK(ok);
    Column cup{cup_height};
    path::WalkCheck no;
    for (int i = 0; i < 400; ++i) ok = path::walk_check(no, {0, 0, 0.0f}, 12, 0, 0.0f, 1.5f, 1.0f / 60.0f, cup, path::Rules{});
    CHECK_FALSE(ok);
}

TEST_CASE("stairs: an 8 block body walks straight up stairs, and a wall of two still stops it") {
    auto run = [](float (*height)(int, int), bool stairs) {
        struct T {
            float (*h)(int, int);
            Ground operator()(float x, float y) const {
                Ground g;
                g.ok = true;
                g.top = h(int(std::floor(x)), int(std::floor(y)));
                return g;
            }
        } t{height};
        SteerParams p;
        p.body_length = 8.0f;
        p.stairs = stairs;
        SteerState s;
        s.x = 0.5f;
        s.y = 0.5f;
        s.yaw = 0.0f;
        s.z = 0.0f;
        put_on(s, 0.0f);
        s.speed = 3.0f;
        for (int i = 0; i < 300; ++i) {
            const float old = s.yaw;
            if (steer_move(s, old, 0.05f, 1.0f, 1.0f / 60.0f, t, p) == SteerResult::Blocked) break;
            s.speed = 3.0f;
        }
        return s.y;
    };
    // one block wide, so the 45 degree sidestep that gets it up open stairs has nowhere to go
    auto stair = [](int x, int y) { return x != 0 ? 40.0f : y <= 0 ? 0.0f : float(y); };
    auto wall = [](int x, int y) { return x != 0 ? 40.0f : y >= 3 ? 2.0f : 0.0f; };
    CHECK(run(stair, false) < 3.0f);    // the mean rule alone refuses it
    CHECK(run(stair, true) > 10.0f);
    CHECK(run(wall, true) < 3.0f);
}

TEST_CASE("pinned: a blocked body turns toward its goal at a real rate") {
    Walk w(0.5f, 2.5f, 0.0f);   // nose to the end of the slot, its goal behind it
    const float dt = 1.0f / 60.0f;
    const move::Order o = pet::goto_order(false, 0.5f, -8.0f, kScale);
    int blocked = 0;
    for (int i = 0; i < 90; ++i) {
        Terrain t{slot_height, w.s.z + 3.0f};
        if (move::move_step(w.s, w.m, o, dt, t, w.p, kScale) == SteerResult::Blocked) ++blocked;
    }
    CHECK(blocked > 0);
    CHECK(std::fabs(wrap180(w.s.yaw - 180.0f)) < 60.0f);   // 5 degrees a second would have left it at most 8 degrees round
}

TEST_CASE("way out: a body with its hips over a wall can walk away from it") {
    SteerParams p = pet_params();
    SteerState s;
    s.x = 0.5f;
    s.y = 2.5f;
    s.yaw = 180.0f;   // facing south, the back wall at y 3 is under its hips
    s.z = 0.0f;
    put_on(s, 0.0f);
    Terrain t{notch_height, 3.0f};
    const SteerResult r = steer_move(s, 180.0f, 0.1f, 1.0f, 0.016f, t, p);
    CHECK(r != SteerResult::Blocked);
    CHECK(s.y < 2.5f);
    CHECK(s.z == doctest::Approx(0.0f));   // the wall is not taken for its ground
}

TEST_CASE("way out: a body cannot walk on into the wall its chest is over") {
    SteerParams p = pet_params();
    SteerState s;
    s.x = 0.5f;
    s.y = 2.5f;
    s.yaw = 0.0f;   // facing north, the wall under its chest
    s.z = 0.0f;
    put_on(s, 0.0f);
    Terrain t{notch_height, 3.0f};
    steer_move(s, 0.0f, 0.1f, 1.0f, 0.016f, t, p);   // it may sidestep along the wall
    CHECK(s.y <= 2.5f + 1e-4f);
}

TEST_CASE("nav: the pet walks out of the notch and round the pillar") {
    for (const float yaw : {0.0f, 90.0f, -90.0f, 160.0f}) {
        Walk w(0.5f, 1.2f, yaw);
        const float took = w.go(notch_height, -8.5f, 1.5f, 0.0f, 3.0f, 12.0f);
        CAPTURE(yaw);
        CHECK(took >= 0.0f);
        CHECK(took < 6.0f);
        CHECK(w.highest <= 0.0f);   // never up on the pillar or the two-block ledge
    }
}

TEST_CASE("nav: out of a deep pocket, away from the goal first, which turning alone cannot do") {
    Walk alone(0.5f, 1.0f, 0.0f);
    CHECK(alone.go(pocket_height, 0.5f, 9.5f, 0.0f, 3.0f, 15.0f, false) < 0.0f);
    Walk w(0.5f, 1.0f, 0.0f);
    const float took = w.go(pocket_height, 0.5f, 9.5f, 0.0f, 3.0f, 15.0f);
    CHECK(took >= 0.0f);
    CHECK(w.routed);
    CHECK(w.highest <= 0.0f);
}

TEST_CASE("nav: a clear line needs no route") {
    auto flat = +[](int, int) { return 0.0f; };
    Walk w(0.5f, 0.5f, 0.0f);
    CHECK(w.go(flat, 0.5f, 14.5f, 0.0f, 3.0f, 6.0f) >= 0.0f);
    CHECK_FALSE(w.routed);
}

TEST_CASE("nav: no way out leaves the goal as it is, for the stuck rule") {
    Walk w(0.5f, 0.5f, 0.0f);
    CHECK(w.go(cup_height, 12.5f, 0.5f, 0.0f, 3.0f, 5.0f) < 0.0f);
    CHECK_FALSE(w.nav.on_route());
}
