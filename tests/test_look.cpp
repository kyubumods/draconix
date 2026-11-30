// draconix: the look-at (src/look.hpp): the aim, the limits, the spring, the split, and the split
// on the mod's own rig (the head really turns toward the point, on top of a walk clip's reach). No game.
#include "doctest.h"

#include <cmath>
#include <string>
#include <vector>

#include "creature_body_core.h"
#include "look.hpp"
#include "walk.hpp"

#ifndef DB_MOD_DIR
#error "DB_MOD_DIR must name mods-gameplay/draconix"
#endif

using namespace dragon;
namespace body = kyubu::game::body;
namespace anim = kyubu::game::anim;

namespace {

// The body as the mod defines it: the rig, the 26 pieces and every clip of walk.hpp's table.
std::shared_ptr<const body::BodyDef> full_def() {
    static std::shared_ptr<const body::BodyDef> def;
    if (def) return def;
    const std::string dir = DB_MOD_DIR;
    const std::string rig = walk::slurp(dir + "/data/dragon.rig.toml");
    std::vector<body::PieceSpec> pieces;
    for (const auto& [node, file] : walk::rig_models(rig)) {
        body::PieceSpec ps;
        ps.node = node;
        REQUIRE(walk::cub_size(dir + "/assets/models/db-" + file, ps.size));
        pieces.push_back(ps);
    }
    std::vector<body::ClipSpec> clips;
    for (const char* c : walk::kClips) clips.push_back({c, walk::slurp(dir + "/data/" + c + ".anim.toml")});
    body::DefineResult r = body::define("dragon", rig, clips, pieces);
    INFO(r.error);
    REQUIRE(r.def);
    def = r.def;
    return def;
}

// The way the head piece points (yaw left +, pitch up +, degrees), for a body at the origin facing north.
void head_dir(const body::Instance& in, float& yaw, float& pitch) {
    const body::BodyDef& d = *in.def;
    const int head = d.piece_index("head_m");
    REQUIRE(head >= 0);
    const kanimator::Solved s = in.solve();
    const float c[3] = {0.5f * d.pieces[head].size[0], 0.5f * d.pieces[head].size[1], 0.5f * d.pieces[head].size[2]};
    const float n[3] = {c[0], c[1] + 10.0f, c[2]};
    const float pos[3] = {0, 0, 0};
    float a[3], b[3];
    body::piece_point(d, s, head, c, pos, 0.0f, 1.0f, a);
    body::piece_point(d, s, head, n, pos, 0.0f, 1.0f, b);
    const float dx = b[0] - a[0], dy = b[1] - a[1], dz = b[2] - a[2];
    yaw = std::atan2(-dx, dy) * 57.29578f;
    pitch = std::atan2(dz, std::sqrt(dx * dx + dy * dy)) * 57.29578f;
}

void apply(body::Instance& in, const look::Offsets& o, int group) {
    in.set_offset(anim::Part::Root, anim::Channel::Pos, o.root_pos, group);
    in.set_offset(anim::Part::Head, anim::Channel::Pos, o.head_pos, group);
    in.set_offset(anim::Part::Body, anim::Channel::Rot, o.body_rot, group);
}

}  // namespace

TEST_CASE("look: the aim is in the body's frame and within the limits") {
    look::Params p;
    const double head[3] = {100.0, 200.0, 12.0};
    float yaw = 0, pitch = 0;
    const double west[3] = {90.0, 200.0, 12.0};
    look::aim(head, 0.0f, west, 0.0f, p, yaw, pitch);
    CHECK(yaw == doctest::Approx(90.0f));       // a creature at yaw 0 faces north: west is to its left
    CHECK(pitch == doctest::Approx(0.0f));
    look::aim(head, 90.0f, west, 0.0f, p, yaw, pitch);
    CHECK(yaw == doctest::Approx(0.0f));        // facing west: straight ahead
    const double up_east[3] = {110.0, 200.0, 22.0};
    look::aim(head, 0.0f, up_east, 0.0f, p, yaw, pitch);
    CHECK(yaw == doctest::Approx(-90.0f));
    CHECK(pitch == doctest::Approx(45.0f));
    const double behind_left[3] = {99.0, 190.0, -30.0};
    look::aim(head, 0.0f, behind_left, 0.0f, p, yaw, pitch);
    CHECK(yaw == doctest::Approx(p.yaw_max));   // further round than the neck goes
    CHECK(pitch == doctest::Approx(p.pitch_down));
    // the point crosses straight behind while the head is far round to the left: the head stays left
    const double behind_right[3] = {101.0, 190.0, 12.0};
    look::aim(head, 0.0f, behind_right, 100.0f, p, yaw, pitch);
    CHECK(yaw == doctest::Approx(p.yaw_max));
    look::aim(head, 0.0f, behind_right, 0.0f, p, yaw, pitch);   // from straight ahead it takes the near side
    CHECK(yaw == doctest::Approx(-p.yaw_max));
}

TEST_CASE("look: the spring reaches its target with no overshoot, at any frame time") {
    for (const float dt : {0.004f, 0.016f, 0.1f}) {
        look::Spring s;
        float peak = 0, biggest_step = 0;
        for (float t = 0; t < 3.0f; t += dt) {
            const float before = s.x;
            s.step(60.0f, 5.0f, dt);
            peak = std::fmax(peak, s.x);
            biggest_step = std::fmax(biggest_step, (s.x - before) / dt);
        }
        CHECK(peak <= 60.0f + 1e-3f);
        CHECK(s.x == doctest::Approx(60.0f).epsilon(0.01));
        CHECK(biggest_step < 60.0f * 5.0f * 0.5f);   // it builds up and dies down: never the jump of a plain ease
    }
}

TEST_CASE("look: the split adds up to the whole turn, and the weight eases to the clip's") {
    look::Params p;
    const look::Offsets o = look::split(80.0f, -20.0f, p);
    CHECK(o.root_pos[1] + o.head_pos[0] + o.head_pos[1] + o.head_pos[2] == doctest::Approx(80.0f));
    CHECK(o.root_pos[0] + o.body_rot[0] + o.body_rot[1] + o.body_rot[2] == doctest::Approx(-20.0f));
    CHECK(o.root_pos[2] == 0.0f);   // root.pos.z is the wings' joint
    CHECK(look::clip_weight("sleep") == 0.0f);
    CHECK(look::clip_weight("sleep_up") == 0.0f);
    CHECK(look::clip_weight("walk_left") == 1.0f);
    CHECK(look::clip_weight("flame") == 1.0f);
    CHECK(look::clip_weight("bite") > 0.7f);   // the neck carries the jaws to the target
    CHECK(look::clip_weight("bite") < 1.0f);
    look::State s;
    for (int i = 0; i < 10; ++i) look::frame(s, true, 50.0f, 0.0f, 1.0f, 0.016f, p);
    CHECK(s.weight > 0.0f);
    CHECK(s.weight < 1.0f);         // not at once
    for (int i = 0; i < 200; ++i) look::frame(s, true, 50.0f, 0.0f, 1.0f, 0.016f, p);
    CHECK(s.weight == 1.0f);
    CHECK(s.yaw.x == doctest::Approx(50.0f).epsilon(0.01));
    for (int i = 0; i < 400; ++i) look::frame(s, false, 50.0f, 0.0f, 0.0f, 0.016f, p);
    CHECK(s.weight == 0.0f);
    CHECK(std::fabs(s.yaw.x) < 0.5f);   // no target: back to straight ahead
}

TEST_CASE("look: on the dragon's rig the head turns to the point, on top of the walk clip's reach") {
    body::Instance in;
    in.def = full_def();
    look::Params p;
    for (const char* clip : {"idle", "walk", "gallop"}) {
        INFO(clip);
        REQUIRE(in.play(in.def->clip_index(clip), 200.0f, true, 0));
        in.clear_offsets();
        float y0 = 0, p0 = 0, y1 = 0, p1 = 0;
        head_dir(in, y0, p0);
        CHECK(std::fabs(y0) < 3.0f);   // the clip alone looks ahead
        apply(in, look::split(60.0f, 0.0f, p), 2);
        head_dir(in, y1, p1);
        CHECK(y1 - y0 == doctest::Approx(60.0f).epsilon(0.08));   // to the left
        CHECK(std::fabs(p1 - p0) < 12.0f);                       // and the clip's own pitch (its reach) is kept
        apply(in, look::split(-60.0f, 0.0f, p), 2);
        head_dir(in, y1, p1);
        CHECK(y1 - y0 == doctest::Approx(-60.0f).epsilon(0.08));
        apply(in, look::split(0.0f, 30.0f, p), 2);
        head_dir(in, y1, p1);
        CHECK(p1 - p0 == doctest::Approx(30.0f).epsilon(0.1));    // up
        CHECK(std::fabs(y1 - y0) < 1.0f);
        in.set_group_weight(2, 0.0f);                            // the look's group off: the clip alone again
        head_dir(in, y1, p1);
        CHECK(y1 == doctest::Approx(y0).epsilon(0.001));
        CHECK(p1 == doctest::Approx(p0).epsilon(0.001));
        in.set_group_weight(2, 1.0f);
    }
}

TEST_CASE("look: the fire comes down at the target, at its reach for a far one, never up into the sky") {
    const look::Params p;
    const float reach = 15.0f, mouth = 3.0f;   // the mouth is 3 blocks up
    // a target on the dragon's ground, 8 blocks from the mouth: the fire meets the ground there
    CHECK(look::fire_pitch(-mouth, 8.0f, reach, p) == doctest::Approx(std::atan2(-mouth, 8.0f) * 57.29578f).epsilon(0.01));
    // a target 40 blocks off: as for one at the fire's reach (straight at it the fire went over everything)
    CHECK(look::fire_pitch(-mouth, 40.0f, reach, p) == doctest::Approx(look::fire_pitch(-mouth, reach, reach, p)));
    CHECK(look::fire_pitch(-mouth, 40.0f, reach, p) < -10.0f);
    // a target on a hill above the mouth, near or far: about level, never up
    CHECK(look::fire_pitch(6.0f, 8.0f, reach, p) == doctest::Approx(p.fire_up));
    CHECK(look::fire_pitch(30.0f, 40.0f, reach, p) == doctest::Approx(p.fire_up));
    CHECK(p.fire_up < 10.0f);
    // a target under the mouth: steeply down, within its limit
    CHECK(look::fire_pitch(-mouth, 0.2f, reach, p) == doctest::Approx(p.fire_down));
}
