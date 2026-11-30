// Steering test of draconix. No game needed: src/steer.hpp has no game access.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <cmath>

#include "steer.hpp"

using namespace dragon;

namespace {

struct Flat {   // flat land at z 10, with an optional wall (a rise) and a lake
    float wall_y = 1e9f, wall_h = 0.0f;
    float lake_x0 = 1e9f, lake_x1 = 1e9f, lake_depth = 0.0f;
    bool void_beyond = false;
    float void_y = 1e9f;
    Ground operator()(float x, float y) {
        Ground g;
        if (y > void_y) return g;
        g.ok = true;
        g.top = 10.0f + (y >= wall_y ? wall_h : 0.0f);
        if (x >= lake_x0 && x < lake_x1) g.water = lake_depth;
        return g;
    }
};

struct Hill {   // z rises 0.2 a block in y
    Ground operator()(float, float y) {
        Ground g;
        g.ok = true;
        g.top = 10.0f + 0.2f * y;
        return g;
    }
};

int run(SteerState& s, float gx, float gy, Flat& t, const SteerParams& p, int max_steps, SteerResult* last = nullptr) {
    int n = 0;
    SteerResult r = SteerResult::Moved;
    while (n < max_steps) {
        r = steer_step(s, gx, gy, 0.05f, t, p);
        if (r == SteerResult::Arrived || r == SteerResult::Blocked) break;
        ++n;
    }
    if (last) *last = r;
    return n;
}

}  // namespace

TEST_CASE("yaw_to faces the way a creature faces") {
    CHECK(yaw_to(0, 1) == doctest::Approx(0.0f));      // north
    CHECK(yaw_to(-1, 0) == doctest::Approx(90.0f));    // west
    CHECK(yaw_to(1, 0) == doctest::Approx(-90.0f));    // east
    CHECK(std::fabs(yaw_to(0, -1)) == doctest::Approx(180.0f));
}

TEST_CASE("walks to a goal on flat land and arrives") {
    Flat t;
    SteerParams p;
    SteerState s;
    s.z = 10.0f;
    SteerResult last;
    run(s, 20.0f, 30.0f, t, p, 4000, &last);
    CHECK(last == SteerResult::Arrived);
    CHECK(std::hypot(s.x - 20.0f, s.y - 30.0f) <= p.arrive + 0.1f);
    CHECK(s.z == doctest::Approx(10.0f));
}

TEST_CASE("turns on the spot toward a goal behind it: the turn rate builds up to the turn rate, no walking while far off the heading") {
    Flat t;
    SteerParams p;
    SteerState s;
    s.z = 10.0f;
    SteerResult r = steer_step(s, 0.0f, -30.0f, 0.1f, t, p);   // goal behind (yaw 180)
    CHECK(r == SteerResult::Turning);
    CHECK(s.turn == doctest::Approx(p.turn_accel * 0.1f));   // eased: not the full rate at once
    CHECK(s.yaw == doctest::Approx(p.turn_accel * 0.1f * 0.1f));
    float most = 0.0f;
    for (int i = 0; i < 10; ++i) {   // 1.1 s: the yaw is still more than stop_at off
        const float before = s.yaw;
        r = steer_step(s, 0.0f, -30.0f, 0.1f, t, p);
        most = std::fmax(most, std::fabs(wrap180(s.yaw - before)) / 0.1f);
        if (std::fabs(wrap180(180.0f - s.yaw)) >= p.stop_at) {
            CHECK(r == SteerResult::Turning);
            CHECK(s.speed == 0.0f);
        }
    }
    CHECK(most == doctest::Approx(p.turn_rate).epsilon(0.01));   // never faster than the turn rate
    // turning on the spot swings the centre round the pivot: the point pivot_back behind it (0, -pivot_back at the start) stays put
    const float r0 = s.yaw * 0.017453292519943295f;
    CHECK(s.speed == 0.0f);
    CHECK(std::hypot(s.x + p.pivot_back * std::sin(r0), s.y - p.pivot_back * std::cos(r0) + p.pivot_back) < 1e-3f);
    CHECK(std::hypot(s.x, s.y) > 0.05f);   // while the centre itself moved
}

TEST_CASE("eased: the speed builds up at accel, the turn rate never jumps, and it slows down to stop at the goal") {
    Flat t;
    SteerParams p;
    SteerState s;
    s.z = 10.0f;
    float last_speed = 0.0f, last_turn = 0.0f, top = 0.0f;
    const float dt = 0.02f;
    SteerResult r = SteerResult::Moved;
    for (int i = 0; i < 4000 && r != SteerResult::Arrived; ++i) {
        r = steer_step(s, 6.0f, 20.0f, dt, t, p);   // ahead and a little to the right
        CHECK(s.speed - last_speed <= p.accel * dt + 1e-4f);
        CHECK(std::fabs(s.turn - last_turn) <= p.turn_accel * dt + 1e-3f);
        top = std::fmax(top, s.speed);
        if (r != SteerResult::Arrived) last_speed = s.speed;
        last_turn = s.turn;
    }
    CHECK(r == SteerResult::Arrived);
    CHECK(top == doctest::Approx(p.walk_speed));
    CHECK(last_speed <= 0.5f);   // it came in slowly (the creep at the end is 0.15)
}

TEST_CASE("a goal off to the side is walked in a curve: it never stops to turn") {
    Flat t;
    SteerParams p;
    SteerState s;
    s.z = 10.0f;
    const float dt = 0.02f;
    for (int i = 0; i < 100; ++i) steer_step(s, 0.0f, 100.0f, dt, t, p);   // walking north at full speed
    REQUIRE(s.speed == doctest::Approx(p.walk_speed));
    int stopped = 0;
    SteerResult r = SteerResult::Moved;
    for (int i = 0; i < 4000 && r != SteerResult::Arrived; ++i) {
        r = steer_step(s, -20.0f, s.y + 12.0f, dt, t, p);   // now a goal 59 degrees to the left
        if (s.speed < 0.2f * p.walk_speed && r != SteerResult::Arrived) ++stopped;
        if (i > 400) break;
    }
    CHECK(stopped == 0);
}

TEST_CASE("coasting with no goal: the speed and the turn die down, then it stands") {
    Flat t;
    SteerParams p;
    SteerState s;
    s.z = 10.0f;
    const float dt = 0.02f;
    for (int i = 0; i < 100; ++i) steer_step(s, 30.0f, 60.0f, dt, t, p);
    REQUIRE(s.speed > 1.0f);
    const float v0 = s.speed, x0 = s.x, y0 = s.y;
    SteerResult r = SteerResult::Moved;
    int n = 0;
    while (r != SteerResult::Arrived && n < 1000) {
        r = steer_coast(s, dt, t, p);
        ++n;
    }
    CHECK(r == SteerResult::Arrived);
    CHECK(s.speed == 0.0f);
    CHECK(s.turn == 0.0f);
    CHECK(std::hypot(s.x - x0, s.y - y0) <= v0 * v0 / (2.0f * p.decel) + v0 * dt + 0.05f);   // the stopping distance
}

TEST_CASE("the body follows a hill: z is the ground under it") {
    Hill t;
    SteerParams p;
    SteerState s;
    s.z = 10.0f;
    for (int i = 0; i < 2000; ++i)
        if (steer_step(s, 0.0f, 20.0f, 0.05f, t, p) == SteerResult::Arrived) break;
    CHECK(s.y == doctest::Approx(20.0f).epsilon(0.05));
    CHECK(s.z == doctest::Approx(10.0f + 0.2f * s.y).epsilon(0.02));
}

TEST_CASE("a wall steeper than the slope rule is not climbed") {
    Flat t;
    t.wall_y = 10.0f;
    t.wall_h = 6.0f;   // a 6 block wall: over the limit
    SteerParams p;
    SteerState s;
    s.z = 10.0f;
    SteerResult last;
    run(s, 0.0f, 40.0f, t, p, 4000, &last);
    CHECK(last != SteerResult::Arrived);   // it slides along the wall at best: it never climbs it
    CHECK(s.y < t.wall_y);
    CHECK(s.z == doctest::Approx(10.0f));
}

TEST_CASE("a small step up is walked") {
    Flat t;
    t.wall_y = 10.0f;
    t.wall_h = 1.0f;
    SteerParams p;
    SteerState s;
    s.z = 10.0f;
    SteerResult last;
    run(s, 0.0f, 30.0f, t, p, 4000, &last);
    CHECK(last == SteerResult::Arrived);
    CHECK(s.z == doctest::Approx(11.0f));
}

TEST_CASE("water deeper than the legs blocks, shallower is walked through") {
    SteerParams p;
    {
        Flat t;
        t.lake_x0 = 5.0f; t.lake_x1 = 100.0f; t.lake_depth = 6.0f;   // deep to the east of x 5
        SteerState s;
        s.z = 10.0f;
        SteerResult last;
        run(s, 40.0f, 0.0f, t, p, 4000, &last);
        CHECK(last != SteerResult::Arrived);
        CHECK(s.x < 5.0f);
    }
    {
        Flat t;
        t.lake_x0 = 5.0f; t.lake_x1 = 100.0f; t.lake_depth = 2.0f;   // shallow
        SteerState s;
        s.z = 10.0f;
        SteerResult last;
        run(s, 40.0f, 0.0f, t, p, 8000, &last);
        CHECK(last == SteerResult::Arrived);
    }
}

TEST_CASE("stops at the edge of the loaded ground") {
    Flat t;
    t.void_y = 12.0f;   // no ground beyond y 12 ...
    SteerParams p;
    SteerState s;
    s.z = 10.0f;
    SteerResult last;
    run(s, 0.0f, 40.0f, t, p, 4000, &last);
    CHECK(last != SteerResult::Arrived);   // ... so it never walks off the edge
    CHECK(s.y < 12.0f);
}

namespace {

struct Ledge {   // z 10 before y 5 and `after` from there on
    float after = 11.0f;
    Ground operator()(float, float y) {
        Ground g;
        g.ok = true;
        g.top = y >= 5.0f ? after : 10.0f;
        return g;
    }
};

struct Stairs {   // one block up every two blocks of y
    Ground operator()(float, float y) {
        Ground g;
        g.ok = true;
        g.top = 10.0f + std::floor(y / 2.0f);
        return g;
    }
};

}  // namespace

TEST_CASE("step height: the ground changes at once, the shown height does not") {
    SteerState s;
    stand_on(s, 10.0f);
    CHECK(s.h == doctest::Approx(10.0f));
    CHECK(s.step == doctest::Approx(0.0f));
    stand_on(s, 11.0f);
    CHECK(s.h == doctest::Approx(11.0f));
    CHECK(shown_height(s) == doctest::Approx(10.0f));
    stand_on(s, 10.0f);   // back down before the step has faded: still no jump
    CHECK(s.h == doctest::Approx(10.0f));
    CHECK(shown_height(s) == doctest::Approx(10.0f));
}

TEST_CASE("step height: the step fades at the game's rates, whatever the tick") {
    SteerState up;
    stand_on(up, 10.0f);
    stand_on(up, 11.0f);
    fade_step(up, 0.148f);
    CHECK(up.step == doctest::Approx(std::pow(0.98f, 148.0f)).epsilon(0.01));
    SteerState down;
    stand_on(down, 11.0f);
    stand_on(down, 10.0f);
    fade_step(down, 0.298f);
    CHECK(down.step == doctest::Approx(-std::pow(0.99f, 298.0f)).epsilon(0.01));
    SteerState ticks;
    stand_on(ticks, 10.0f);
    stand_on(ticks, 11.0f);
    for (int i = 0; i < 148; ++i) fade_step(ticks, 0.001f);
    CHECK(ticks.step == doctest::Approx(up.step).epsilon(0.02));
}

TEST_CASE("step height: a body that stopped mid-step still settles on the ground") {
    SteerState s;
    stand_on(s, 10.0f);
    stand_on(s, 11.0f);
    Ledge t;
    SteerParams p;
    CHECK(steer_coast(s, 0.02f, t, p) == SteerResult::Arrived);   // no movement: nothing else runs
    for (int i = 0; i < 40; ++i) fade_step(s, 0.02f);
    CHECK(s.step == 0.0f);
    CHECK(shown_height(s) == doctest::Approx(11.0f));
}

TEST_CASE("step height: the square rises before the centre reaches a step and leaves a ledge after it") {
    SteerParams p;
    Ledge up;
    CHECK(support_height(up, 0.0f, 4.3f, 10.0f, p) == doctest::Approx(10.0f));
    CHECK(support_height(up, 0.0f, 4.5f, 10.0f, p) == doctest::Approx(11.0f));
    struct Down {
        Ground operator()(float, float y) {
            Ground g;
            g.ok = true;
            g.top = y < 5.0f ? 11.0f : 10.0f;
            return g;
        }
    } down;
    CHECK(support_height(down, 0.0f, 5.5f, 10.0f, p) == doctest::Approx(11.0f));
    CHECK(support_height(down, 0.0f, 5.7f, 10.0f, p) == doctest::Approx(10.0f));
}

TEST_CASE("step height: a wall beside the body is not stood on") {
    SteerParams p;
    Ledge wall;
    wall.after = 12.0f;
    CHECK(support_height(wall, 0.0f, 4.5f, 10.0f, p) == doctest::Approx(10.0f));
}

TEST_CASE("step height: walking up stairs at the pet's speed, the body stays close to the ground") {
    Stairs t;
    SteerParams p;
    p.body_length = 3.0f;   // the pet's
    p.walk_speed = 6.0f;
    p.accel = 100.0f;
    SteerState s;
    s.z = 10.0f;
    stand_on(s, 10.0f);
    float sum = 0.0f;
    int n = 0;
    for (int i = 0; i < 150 && s.y < 24.0f; ++i) {
        steer_step(s, 0.0f, 30.0f, 0.02f, t, p);
        fade_step(s, 0.02f);
        if (s.y > 4.0f) {
            sum += std::fabs(shown_height(s) - s.h);
            ++n;
        }
    }
    REQUIRE(n > 20);
    CHECK(s.y >= 17.0f);
    CHECK(sum / float(n) < 0.2f);   // the eased height it replaces was 0.57 blocks off here
}

namespace {

struct Cliff {   // z 10 before y 5 and z 5 from there on
    Ground operator()(float, float y) {
        Ground g;
        g.ok = true;
        g.top = y < 5.0f ? 10.0f : 5.0f;
        return g;
    }
};

}  // namespace

TEST_CASE("fall: a drop of one block is a step, a higher one is a fall") {
    SteerState step;
    stand_on(step, 10.0f);
    stand_on(step, 9.0f);
    CHECK_FALSE(step.falling);
    CHECK(shown_height(step) == doctest::Approx(10.0f));
    SteerState fall;
    stand_on(fall, 10.0f);
    stand_on(fall, 8.0f);
    CHECK(fall.falling);
    CHECK(fall.h == doctest::Approx(8.0f));
    CHECK(shown_height(fall) == doctest::Approx(10.0f));
}

TEST_CASE("fall: a body falls at the game's gravity and lands on its ground") {
    SteerState s;
    stand_on(s, 20.0f);
    stand_on(s, 5.0f);   // more than the 4 blocks that used to be shown at once
    REQUIRE(s.falling);
    CHECK(shown_height(s) == doctest::Approx(20.0f));
    float t = 0.0f, last = shown_height(s);
    while (s.falling && t < 3.0f) {
        fade_step(s, 0.001f);
        t += 0.001f;
        CHECK(shown_height(s) <= last);
        last = shown_height(s);
    }
    CHECK(t == doctest::Approx(1.0f).epsilon(0.01));   // 15 blocks at 30 blocks a second per second
    CHECK_FALSE(s.falling);
    CHECK(shown_height(s) == doctest::Approx(5.0f));
}

TEST_CASE("fall: ground that comes up under a falling body ends the fall without a jump") {
    SteerState s;
    stand_on(s, 10.0f);
    stand_on(s, 5.0f);
    fade_step(s, 0.1f);
    const float at = shown_height(s);
    stand_on(s, 10.0f);
    CHECK_FALSE(s.falling);
    CHECK(s.h == doctest::Approx(10.0f));
    CHECK(shown_height(s) == doctest::Approx(at));
}

TEST_CASE("fall: a high ledge holds the body until its square is clear, and a placement ends a fall") {
    SteerParams p;
    Cliff t;
    CHECK(support_height(t, 0.0f, 5.5f, 5.0f, p, 10.0f) == doctest::Approx(10.0f));
    CHECK(support_height(t, 0.0f, 5.7f, 5.0f, p, 10.0f) == doctest::Approx(5.0f));
    CHECK(support_height(t, 0.0f, 5.5f, 5.0f, p) == doctest::Approx(5.0f));   // not held from below: a wall is not stood on
    SteerState s;
    stand_on(s, 10.0f);
    stand_on(s, 5.0f);
    CHECK(held_by(s) < -1e8f);
    put_on(s, 7.0f);
    CHECK_FALSE(s.falling);
    CHECK(shown_height(s) == doctest::Approx(7.0f));
}

TEST_CASE("fall: walking off a cliff, the body never drops faster than it falls") {
    Cliff t;
    SteerParams p;
    p.body_length = 3.0f;   // the pet's
    p.walk_speed = 6.0f;
    p.accel = 100.0f;
    SteerState s;
    s.z = 10.0f;
    stand_on(s, 10.0f);
    float last = shown_height(s), worst = 0.0f, left_at = -1.0f;
    bool fell = false;
    for (int i = 0; i < 200 && s.y < 15.0f; ++i) {
        steer_step(s, 0.0f, 30.0f, 0.02f, t, p);
        if (s.falling && !fell) {
            fell = true;
            left_at = s.y;
        }
        fade_step(s, 0.02f);
        worst = std::fmax(worst, last - shown_height(s));
        last = shown_height(s);
    }
    REQUIRE(fell);
    CHECK(left_at >= 5.6f);                   // its square had left the ledge
    CHECK(worst <= kGravity * 0.6f * 0.02f);  // 5 blocks are fallen in under 0.6 s
    CHECK_FALSE(s.falling);
    CHECK(shown_height(s) == doctest::Approx(5.0f));
}

TEST_CASE("fall: a body let go in the air falls from there at its rider's speed") {
    SteerState s;
    drop_from(s, 10.0f, 40.0f, 5.0f);
    REQUIRE(s.falling);
    CHECK(shown_height(s) == doctest::Approx(40.0f));
    CHECK(s.h == doctest::Approx(10.0f));
    CHECK(s.fall_v == doctest::Approx(5.0f));
    fade_step(s, 0.1f);
    CHECK(shown_height(s) < 40.0f);
    CHECK(shown_height(s) > 38.0f);
    for (int i = 0; i < 3000 && s.falling; ++i) fade_step(s, 0.001f);
    CHECK_FALSE(s.falling);
    CHECK(shown_height(s) == doctest::Approx(10.0f));
    SteerState up;
    drop_from(up, 10.0f, 40.0f, -6.0f);   // still rising when let go: it starts from rest
    CHECK(up.fall_v == doctest::Approx(0.0f));
    SteerState low;
    drop_from(low, 10.0f, 10.5f, 0.0f);   // about on the ground: no fall, and nothing jumps
    CHECK_FALSE(low.falling);
    CHECK(shown_height(low) == doctest::Approx(10.5f));
}
