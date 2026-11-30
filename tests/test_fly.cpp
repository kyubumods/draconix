// The pet's flight up a wall and round what is overhead (draconix/src/egg/fly.hpp, air.hpp), its swimming (swim.hpp) and its clips on the clients. No game needed.
#include "doctest.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

#include "egg/fly.hpp"
#include "egg/swim.hpp"
#include "state.hpp"
#include "walk.hpp"

using namespace dragon;
using namespace dragon::pet;

namespace {

using Blocks = bool (*)(int, int, int);

struct World {
    Blocks rock;
    Blocks wet = nullptr;
    Blocks leaves = nullptr;   // the pet collides with them and stands on them (main.cpp ground_at, `leaves`)
};

struct At {
    World w;
    Ground operator()(float x, float y, float zfrom) const {
        const int cx = int(std::floor(x)), cy = int(std::floor(y)), from = int(std::floor(zfrom));
        Ground g;
        float surface = -1e9f;
        for (int z = from; z > from - kFlyScan; --z) {
            if (w.wet && w.wet(cx, cy, z) && surface < -1e8f) surface = float(z + 1);
            if (w.rock(cx, cy, z) || (w.leaves && w.leaves(cx, cy, z))) {
                g.ok = true;
                g.top = float(z + 1);
                if (surface > g.top) g.water = surface - g.top;
                return g;
            }
        }
        return g;
    }
};

struct SolidAt {
    World w;
    bool operator()(int x, int y, int z) const { return w.rock(x, y, z) || (w.wet && w.wet(x, y, z)) || (w.leaves && w.leaves(x, y, z)); }
};

bool flat(int, int, int z) { return z < 0; }
bool lake_rock(int, int y, int z) { return z < (y >= 4 && y < 16 ? -3 : 0); }
bool lake_wet(int, int y, int z) { return y >= 4 && y < 16 && z >= -3 && z < 0; }
bool cliff(int, int y, int z) { return z < (y >= 6 ? 12 : 0); }
bool sealed(int, int, int z) { return z < 0 || z == 4 || z == 5; }                                  // a ceiling everywhere
bool dry_wall(int, int y, int z) { return z < (y >= 5 && y < 7 ? 4 : 0); }
bool walled_in(int x, int y, int z) { return z < 0 || z == 5 || z == 6 || ((x == 6 || x == -6 || y == 6 || y == -6) && z < 8); }   // a closed room
bool over_nose(int, int y, int z) { return z < 0 || (y >= 1 && (z == 5 || z == 6)); }               // a slab from y 1 on, over a nose at y 0.5
bool overhang(int, int y, int z) { return z < 0 || (y >= 0 && y < 8 && (z == 6 || z == 7)) || (y >= 8 && z <= 7); }   // open to the south
bool lower_roof(int, int y, int z) { return z < 0 || (y >= 3 && (z == 2 || z == 3)) || z == 12; }
bool roof_hole(int x, int y, int z) {                                                               // a roof with one hole, 3 x 3, at x 8 to 10
    if (z < 0) return true;
    if (z != 6 && z != 7) return false;
    return !(x >= 8 && x <= 10 && y >= -1 && y <= 1);
}
bool roof_slit(int x, int y, int z) {                                                               // a roof with a slit one block wide
    if (z < 0) return true;
    if (z != 6 && z != 7) return false;
    return !(x == 8 && y == 0);
}
// Two trees, the first with its crown's top at z 16, the second at z 10: a trunk, and a crown 11 x 11 x 4 of leaves.
bool crown(int x, int y, int z, int cx, int top) { return std::abs(x - cx) <= 5 && std::abs(y) <= 5 && z >= top - 4 && z < top; }
bool trees_rock(int x, int y, int z) { return z < 0 || (y == 0 && ((x == 0 && z < 12) || (x == 18 && z < 6))); }
bool trees_leaves(int x, int y, int z) { return crown(x, y, z, 0, 16) || crown(x, y, z, 18, 10); }
bool ledge2(int, int y, int z) { return z < (y >= 5 ? 2 : 0); }
bool low_leaves(int x, int y, int z) { return std::abs(x) <= 5 && std::abs(y) <= 5 && z >= 1 && z < 5; }
bool bumpy_crown(int x, int y, int z) {   // a crown with its top at z 10 and a bump two blocks high
    return std::abs(x) <= 8 && std::abs(y) <= 8 && ((z >= 6 && z < 10) || (y == 5 && std::abs(x) <= 1 && z >= 10 && z < 12));
}

struct Sim {
    SteerState s;
    Flight f;
    World w;
    int worst = 0;      // the most of its body in blocks at any tick in the air
    float south = 1e9f;
    bool climbing = false;   // the game has the owner on a wall
    bool walk_ok = false;    // the flight's search found a walk to the owner

    explicit Sim(World m, float x = 0.5f, float y = 0.5f, float yaw = 0.0f, float z = 0.0f) : w(m) {
        s.x = x;
        s.y = y;
        s.yaw = yaw;
        s.z = z;
        put_on(s, z);
    }

    FlyOut tick(float ox, float oy, float owner_z, bool going, bool no_route = false, float dt = 1.0f / 60.0f) {
        At at{w};
        SolidAt solid{w};
        const Sense se = sense_at(s, at, owner_z, ox, oy, no_route, climbing, walk_ok);
        const FlyOut out = flight_tick(f, s, se, ox, oy, dt, at, solid);
        if (out.flying) worst = std::max(worst, air::body_hits(solid, s.x, s.y, f.z, s.yaw));
        south = std::fmin(south, s.y);
        return out;
    }

    // Flies to an owner who stands still; true when it has landed.
    bool to_owner(float ox, float oy, float oz, float seconds) {
        for (int i = 0; i < int(seconds * 60.0f); ++i) {
            const FlyOut o = tick(ox, oy, oz, true, !f.on);
            if (o.landed) return true;
            if (o.stuck) return false;
        }
        return false;
    }
};

const float kStand = kOwnerHalf;   // a standing owner's place over their ground

}  // namespace

TEST_CASE("fly: on open ground with its owner on the ground it stays on foot") {
    Sim p(World{flat});
    for (int i = 0; i < 120; ++i) CHECK_FALSE(p.tick(0.5f, 12.5f, kStand, true).flying);
    CHECK_FALSE(p.f.on);
}

TEST_CASE("fly: the highest jump of a player does not take it off") {
    Sim p(World{flat});
    for (int i = 0; i < 40; ++i) {   // up 2.67 blocks and down, a second's arc
        const float t = float(i) / 40.0f, jump = 2.67f * 4.0f * t * (1.0f - t);
        CHECK_FALSE(p.tick(0.5f, 3.0f, kStand + jump, false).flying);
    }
}

TEST_CASE("fly: only a real climb counts: the key held, at a wall, off the ground, no glider") {
    CHECK(is_climbing(kToggleClimb, kPhysicsWall));
    CHECK_FALSE(is_climbing(0, kPhysicsWall));                                   // at a wall without the key
    CHECK_FALSE(is_climbing(kToggleClimb, 0));                                   // the key held in the open
    CHECK_FALSE(is_climbing(kToggleClimb, kPhysicsWall | kPhysicsGround));       // the key held, standing by a wall
    CHECK_FALSE(is_climbing(kToggleClimb | kToggleGlide, kPhysicsWall));         // gliding into a wall
}

TEST_CASE("fly: an owner high over the ground who is not climbing does not take it off") {
    Sim p(World{flat});
    for (int i = 0; i < 120; ++i) CHECK_FALSE(p.tick(0.5f, 6.5f, kStand + 6.0f, true).flying);   // gliding, or at the edge of a ledge
    CHECK_FALSE(p.f.on);
}

TEST_CASE("fly: in the air with a walk to its owner, it comes down even across a height difference") {
    Sim p(World{ledge2}, 0.5f, 2.5f);
    p.tick(0.5f, 9.5f, 2.0f + kStand, true, true);
    REQUIRE(p.f.on);
    p.walk_ok = true;
    bool landed = false;
    for (int i = 0; i < 60 * 8 && !landed; ++i) landed = p.tick(0.5f, 9.5f, 2.0f + kStand, true).landed;
    CHECK(landed);
}

TEST_CASE("fly: a rescue flight is not called down by a walk that has just failed") {
    Sim p(World{flat});
    REQUIRE(start_rescue(p.f, p.s));
    p.walk_ok = true;
    for (int i = 0; i < 10; ++i) CHECK_FALSE(p.tick(0.5f, 20.5f, kStand, true).landed);
    CHECK(p.f.on);
}

TEST_CASE("fly: its owner climbs a wall: it goes up slowly with them, then over the edge and lands on top") {
    Sim p(World{cliff}, 0.5f, 2.5f);
    float z = kStand;
    float fastest = 0.0f, last = 0.0f;
    bool landed = false;
    for (int i = 0; i < 60 * 25 && !landed; ++i) {
        const bool on_top = z >= 12.0f + kStand;
        if (!on_top) z += 2.0f / 60.0f;   // climbing at 2 blocks a second
        p.climbing = !on_top;
        const float oy = on_top ? 8.5f : 5.4f;
        const FlyOut o = p.tick(0.5f, oy, z, true);
        if (p.f.on) {
            fastest = std::fmax(fastest, (p.f.z - last) * 60.0f);
            last = p.f.z;
        }
        landed = o.landed;
        CHECK_FALSE(o.stuck);
    }
    CHECK(fastest <= kRiseSpeed + 0.01f);
    REQUIRE(landed);
    CHECK(p.s.y >= 6.0f);
    CHECK(p.s.h == doctest::Approx(12.0f));
    CHECK(p.worst == 0);
}

TEST_CASE("fly: its owner high up with no walk: it flies, with a walk it does not") {
    Sim walks(World{cliff}, 0.5f, 2.5f);
    for (int i = 0; i < 30; ++i) walks.tick(0.5f, 8.5f, 12.0f + kStand, true, false);
    CHECK_FALSE(walks.f.on);
    Sim none(World{cliff}, 0.5f, 2.5f);
    none.tick(0.5f, 8.5f, 12.0f + kStand, true, true);
    CHECK(none.f.on);
}

TEST_CASE("up: under an overhang it goes back, up and over, and lands by its owner") {
    Sim p(World{overhang}, 0.5f, 3.5f);
    REQUIRE(p.to_owner(0.5f, 5.5f, 8.0f + kStand, 20.0f));
    CHECK(p.south < 0.0f);                       // it left from under the roof
    CHECK(p.s.h == doctest::Approx(8.0f));       // on top of it
    CHECK(std::hypot(0.5f - p.s.x, 5.5f - p.s.y) < 4.0f);
    CHECK(p.worst == 0);
}

TEST_CASE("up: from deep under an overhang, facing the cliff") {
    Sim p(World{overhang}, 0.5f, 6.0f, 0.0f);
    REQUIRE(p.to_owner(0.5f, 10.5f, 8.0f + kStand, 25.0f));
    CHECK(p.s.h == doctest::Approx(8.0f));
    CHECK(p.worst == 0);
}

TEST_CASE("up: a ledge over its nose or tail is not risen through") {
    for (const float yaw : {0.0f, 180.0f}) {
        Sim p(World{over_nose}, 0.5f, 0.5f, yaw);
        p.climbing = true;
        CAPTURE(yaw);
        bool stuck = false;
        for (int i = 0; i < 60 * 12; ++i) stuck = p.tick(0.5f, 0.5f, 12.0f, true, true).stuck || stuck;
        CHECK_FALSE(stuck);
        CHECK(p.f.z > 9.0f);
        CHECK(p.worst == 0);
    }
}

TEST_CASE("up: it finds the one hole in a roof, away from its goal") {
    Sim p(World{roof_hole}, 0.5f, 0.5f);
    bool landed = false;
    for (int i = 0; i < 60 * 25 && !landed; ++i) {
        const FlyOut o = p.tick(0.5f, 0.5f, 8.0f + kStand, true, !p.f.on);
        landed = o.landed;
        REQUIRE_FALSE(o.stuck);
    }
    CHECK(landed);
    CHECK(p.s.h == doctest::Approx(8.0f));
    CHECK(p.worst == 0);
}

TEST_CASE("up: a slit too narrow for its body is no way, and it reports stuck") {
    Sim p(World{roof_slit}, 0.5f, 0.5f);
    CHECK_FALSE(p.to_owner(0.5f, 0.5f, 8.0f + kStand, 15.0f));
    CHECK(p.f.on);
    CHECK(p.f.z < 6.0f);
    CHECK(p.worst == 0);
}

TEST_CASE("up: sealed under a ceiling it stops below it and reports stuck") {
    Sim p(World{sealed});
    CHECK_FALSE(p.to_owner(0.5f, 0.5f, 12.0f, 15.0f));
    CHECK(p.f.z < 2.0f);
    CHECK(p.worst == 0);
}

TEST_CASE("up: a lower roof ahead does not take its nose in") {
    Sim p(World{lower_roof});
    p.to_owner(0.5f, 9.5f, 4.0f + kStand, 15.0f);
    CHECK(p.worst == 0);
    CHECK(p.s.y >= 3.0f);
}

TEST_CASE("rescue: a walk that got nowhere flies over the wall and lands by its owner") {
    Sim p(World{dry_wall}, 0.5f, 2.5f);
    REQUIRE(start_rescue(p.f, p.s));
    bool landed = false;
    for (int i = 0; i < 60 * 15 && !landed; ++i) {
        const FlyOut o = p.tick(0.5f, 14.5f, kStand, true);
        landed = o.landed;
        REQUIRE_FALSE(o.stuck);
    }
    REQUIRE(landed);
    CHECK_FALSE(p.f.rescue);
    CHECK(std::hypot(0.5f - p.s.x, 14.5f - p.s.y) <= kFollowStart + 1.0f);
    CHECK(p.worst == 0);
}

TEST_CASE("rescue: when the air leads nowhere it comes down, waits, and does not hop") {
    Sim p(World{walled_in});
    REQUIRE(start_rescue(p.f, p.s));
    bool landed = false;
    for (int i = 0; i < 60 * 12 && !landed; ++i) landed = p.tick(20.5f, 0.5f, kStand, true).landed;
    REQUIRE(landed);
    CHECK(p.s.x < 6.0f);                         // still in the room: it has not gone through the wall
    CHECK(p.f.rescue_wait > 0.0f);
    CHECK_FALSE(start_rescue(p.f, p.s));
    for (int i = 0; i < int(60.0f * kRescueWaitS) + 1; ++i) p.tick(20.5f, 0.5f, kStand, false);
    CHECK(start_rescue(p.f, p.s));
}

TEST_CASE("far: out of a route's range it rises over what blocks it and keeps going") {
    Sim p(World{dry_wall}, 0.5f, 2.5f, 0.0f, 1.5f);
    REQUIRE(start_rescue(p.f, p.s));
    for (int i = 0; i < 60 * 10 && p.s.y < 9.0f; ++i) REQUIRE_FALSE(p.tick(0.5f, 80.5f, kStand, true).stuck);
    CHECK(p.s.y >= 9.0f);
    CHECK(p.worst == 0);
}

TEST_CASE("trees: in the air only air and water let the body through") {
    CHECK(air::blocks_body(8));    // leaves
    CHECK(air::blocks_body(7));    // a trunk
    CHECK_FALSE(air::blocks_body(2));   // water: it swims
    CHECK(air::blocks_body(-1));   // not loaded
    CHECK_FALSE(air::blocks_body(0));
}

TEST_CASE("trees: a landing beside a wall does not sink its body into it") {
    Sim p(World{ledge2}, 0.5f, 4.0f, 0.0f, 2.5f);   // its nose is over a ledge two blocks high
    start_flight(p.f, p.s);
    bool landed = false;
    for (int i = 0; i < 60 * 8 && !landed; ++i) landed = p.tick(0.5f, 1.5f, kStand, false).landed;
    CHECK(landed);
    CHECK(p.worst == 0);
}

TEST_CASE("trees: from a high tree to a lower one it never goes through the leaves") {
    Sim p(World{trees_rock, nullptr, trees_leaves}, 0.5f, 0.5f, 90.0f, 16.0f);
    start_flight(p.f, p.s);
    for (int i = 0; i < 60 * 3; ++i) p.tick(0.5f, 0.5f, 16.0f + kStand, false);
    bool landed = false;
    for (int i = 0; i < 60 * 15 && !landed; ++i) landed = p.tick(18.5f, 0.5f, 10.0f + kStand, true, !p.f.on).landed;   // on foot up there: no walk to its owner
    CHECK(landed);   // on the leaves its owner stands on, not in the air before them
    CHECK(p.worst == 0);
    CHECK(p.s.z == doctest::Approx(10.0f));
    CHECK(std::hypot(p.s.x - 18.5f, p.s.y - 0.5f) < 6.0f);
}

TEST_CASE("trees: a bump under its body does not keep it in the air: it lands beside it") {
    Sim p(World{flat, nullptr, bumpy_crown}, 0.5f, 4.0f, 0.0f, 12.5f);   // its nose is over the bump
    start_flight(p.f, p.s);
    bool landed = false;
    for (int i = 0; i < 60 * 10 && !landed; ++i) landed = p.tick(0.5f, 0.5f, 10.0f + kStand, true).landed;
    CHECK(landed);
    CHECK(p.worst == 0);
    CHECK(p.s.z == doctest::Approx(10.0f));
}

TEST_CASE("fly: its legs come down before it touches the ground") {
    Sim p(World{flat}, 0.5f, 0.5f, 0.0f, 3.0f);
    start_flight(p.f, p.s);
    bool landed = false, early = false;
    float lead = 0.0f;
    for (int i = 0; i < 60 * 6 && !landed; ++i) {
        landed = p.tick(0.5f, 2.5f, kStand, false).landed;
        if (!landed && p.f.legs_down) {
            early = true;
            lead += 1.0f / 60.0f;
        }
        if (!landed && p.f.z > kLegsDownAt + 0.02f) CHECK_FALSE(p.f.legs_down);
    }
    CHECK(landed);
    CHECK(early);
    CHECK(lead * 1000.0f >= state::kFlyFadeMs * 0.8f);   // the standing clip has nearly faded in when it touches down
    CHECK_FALSE(p.f.legs_down);
}

TEST_CASE("fly: landing at speed it stops in the air first, and its legs never slide") {
    Sim p(World{flat}, 0.5f, 0.5f, 0.0f, 3.0f);
    start_flight(p.f, p.s);
    p.s.speed = 9.0f;
    bool landed = false, down = false;
    float dx = 0.0f, dy = 0.0f, yaw = 0.0f;
    for (int i = 0; i < 60 * 8 && !landed; ++i) {
        landed = p.tick(0.5f, 40.5f, kStand, false).landed;
        if (landed) break;
        if (p.f.legs_down && !down) {
            down = true;
            CHECK(std::fabs(p.s.speed) <= kLegsStopSpeed);
            dx = p.s.x;
            dy = p.s.y;
            yaw = p.s.yaw;
        }
        if (!down) CHECK(p.f.z >= kLegsDownAt - 0.001f);   // no lower than this until it has stopped
    }
    REQUIRE(landed);
    REQUIRE(down);
    CHECK(std::hypot(p.s.x - dx, p.s.y - dy) < 0.05f);     // what is left of its speed once the legs are out
    CHECK(std::fabs(wrap180(p.s.yaw - yaw)) < 3.0f);
    CHECK(p.s.speed == 0.0f);
    CHECK(p.s.z == doctest::Approx(0.0f));
}

TEST_CASE("trees: its owner gets down under the crown: it goes round the leaves and lands") {
    Sim p(World{trees_rock, nullptr, trees_leaves}, 0.5f, 0.5f, 90.0f, 16.0f);
    start_flight(p.f, p.s);
    bool landed = false;
    for (int i = 0; i < 60 * 25 && !landed; ++i) landed = p.tick(3.5f, 2.5f, kStand, true).landed;
    CHECK(landed);
    CHECK(p.worst == 0);
    CHECK(p.s.z == doctest::Approx(0.0f));
}

TEST_CASE("trees: taken off inside low leaves it goes back on foot and does not hop") {
    Sim p(World{flat, nullptr, low_leaves});
    p.climbing = true;
    bool landed = false;
    for (int i = 0; i < 60 * 8 && !landed; ++i) landed = p.tick(8.5f, 0.5f, 5.0f + kStand, true).landed;
    REQUIRE(landed);
    CHECK_FALSE(p.f.on);
    CHECK(p.s.z == doctest::Approx(0.0f));
    for (int i = 0; i < 60 * 5; ++i) CHECK_FALSE(p.tick(8.5f, 0.5f, 5.0f + kStand, true).took_off);
}

TEST_CASE("trees: from under the crown it does not rise through it to its owner on top") {
    Sim p(World{trees_rock, nullptr, trees_leaves}, 3.5f, 2.5f, 0.0f, 0.0f);
    bool landed = false;
    for (int i = 0; i < 60 * 25 && !landed; ++i) landed = p.tick(0.5f, 0.5f, 16.0f + kStand, !p.f.on, !p.f.on).landed;
    CHECK(landed);
    CHECK(p.s.z == doctest::Approx(16.0f));   // on the leaves with its owner
    CHECK(p.worst == 0);
}

TEST_CASE("air: a search spreads over ticks, and its route is free") {
    World w{overhang};
    SolidAt solid{w};
    air::Search s;
    s.start({0.5, 3.5, 2.05f}, {0.5, 5.5, 9.0f}, 3.0f, true);
    CHECK(s.run(solid, 1) == air::Search::State::Running);
    int ticks = 0;
    while (s.run(solid, air::kExpandPerTick) == air::Search::State::Running && ticks < 200) ++ticks;
    REQUIRE(s.state() == air::Search::State::Found);
    CHECK(ticks < 60);    // under a second
    REQUIRE_FALSE(s.route().empty());
    bool out = false;
    air::Cache c;
    air::Point last{0.5, 3.5, 2.05f};
    for (const air::Point& p : s.route()) {
        out = out || p.y < 0.0;
        CHECK(air::line_free(c, solid, last, p));
        last = p;
    }
    CHECK(out);
}

TEST_CASE("fly: the clips loop, fade, and are named") {
    CHECK(std::string(brain::clip_name(brain::Clip::Fly)) == "fly");
    CHECK(std::string(brain::clip_name(brain::Clip::Hover)) == "hover");
    bool fly = false, hover = false;
    for (const char* c : walk::kClips) {
        fly = fly || std::strcmp(c, "fly") == 0;
        hover = hover || std::strcmp(c, "hover") == 0;
    }
    CHECK(fly);
    CHECK(hover);
    state::StateMsg m = {};
    m.clip = uint8_t(brain::Clip::Fly);
    CHECK(state::valid(m));
    uint32_t seen = 0;
    state::Start s = state::playback(m, seen, "walk", 100.0f);
    CHECK(s.play);
    CHECK(s.loop);
    CHECK(std::string(s.clip) == "fly");
    CHECK(s.fade_ms == doctest::Approx(state::kFlyFadeMs));
    m.clip = uint8_t(brain::Clip::Move);
    s = state::playback(m, seen, "fly", 100.0f);
    CHECK(s.play);
    CHECK(s.fade_ms == doctest::Approx(state::kFlyFadeMs));
}


// it swims (swim.hpp): in deep water the walk sees a float line instead of the bed
TEST_CASE("swim: deep water floats it under the surface, shallow water is waded on the bed") {
    Ground bed;
    bed.ok = true;
    bed.top = -6.0f;
    bed.water = 6.0f;
    CHECK(swim_floor(bed, 1.0f, kAfloat).top == doctest::Approx(-1.0f));
    CHECK(swim_floor(bed, 1.0f, -4.0f).top == doctest::Approx(-4.0f));   // down to what is under water
    CHECK(swim_floor(bed, 1.0f, -9.0f).top == doctest::Approx(-6.0f));   // never into the bed
    CHECK(swim_floor(bed, 1.0f, kAfloat).water == 0.0f);                 // no deep water for the steering to refuse
    bed.top = -0.5f;
    bed.water = 0.5f;
    CHECK(swim_floor(bed, 1.0f, -4.0f).top == doctest::Approx(-0.5f));
}

TEST_CASE("swim: the depth moves at the dive speed") {
    CHECK(dive_step(0.0f, -10.0f, 0.5f) == doctest::Approx(-0.5f * kDiveSpeed));
    CHECK(dive_step(-3.0f, kAfloat, 0.5f) == doctest::Approx(-3.0f + 0.5f * kDiveSpeed));
    CHECK(dive_step(-3.0f, -3.1f, 0.5f) == doctest::Approx(-3.1f));
}

TEST_CASE("swim: water does not stop the body in the air") {
    CHECK_FALSE(air::blocks_body(0));
    CHECK_FALSE(air::blocks_body(2));
    CHECK(air::blocks_body(1));
}
