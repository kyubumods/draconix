// draconix: the attacks' volumes (src/attacks.hpp), where the mod's own posed body puts them
// (src/pose.hpp, on the mod's rig, clips and effect tables), and the pure parts of the effects (src/fxmath.hpp). No game.
#include "doctest.h"

#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "attacks.hpp"
#include "damage.hpp"
#include "slam_circle.hpp"
#include "brain.hpp"
#include "effects.h"
#include "fxmath.hpp"
#include "ghost.hpp"
#include "pose.hpp"

#ifndef DB_MOD_DIR
#error "DB_MOD_DIR must name mods-gameplay/draconix"
#endif

using namespace dragon;

namespace {

constexpr float kScale = kBossScale;

// The body's two sizes: the boss's and the pet's. Each case that depends on the scale runs at both, with the
// boss's lengths times body_ratio(scale).
constexpr float kScales[2] = {kBossScale, kPetScale};

const pose::Poser& poser(float scale = kBossScale) {
    static std::map<float, pose::Poser> posers;
    auto it = posers.find(scale);
    if (it == posers.end()) {
        it = posers.emplace(scale, pose::Poser()).first;
        const bool ok = it->second.load(DB_MOD_DIR, scale);
        INFO(it->second.error);
        REQUIRE(ok);
    }
    return it->second;
}

}  // namespace

TEST_CASE("attacks: the sphere, the cone and the disc") {
    const float c[3] = {0, 10, 2};
    const float in[3] = {1, 11, 2}, out[3] = {0, 13.1f, 2};
    CHECK(attacks::in_sphere(c, 3.0f, in));
    CHECK_FALSE(attacks::in_sphere(c, 3.0f, out));

    const float apex[3] = {0, 5, 3}, dir[3] = {0, 2, 0};   // any length
    const float ahead[3] = {0, 12, 3}, far[3] = {0, 17.5f, 3}, behind[3] = {0, 4, 3};
    const float edge_in[3] = {2.5f, 15, 3}, edge_out[3] = {3.0f, 15, 3}, above[3] = {0, 15, 6};
    CHECK(attacks::in_cone(apex, dir, 12.0f, 15.0f, 0.0f, ahead));
    CHECK_FALSE(attacks::in_cone(apex, dir, 12.0f, 15.0f, 0.0f, far));
    CHECK_FALSE(attacks::in_cone(apex, dir, 12.0f, 15.0f, 0.0f, behind));
    CHECK(attacks::in_cone(apex, dir, 12.0f, 15.0f, 0.0f, edge_in));       // 10 blocks out the cone is 2.68 wide each way
    CHECK_FALSE(attacks::in_cone(apex, dir, 12.0f, 15.0f, 0.0f, edge_out));
    CHECK(attacks::in_cone(apex, dir, 12.0f, 15.0f, 0.6f, edge_out));      // the target's own width
    CHECK_FALSE(attacks::in_cone(apex, dir, 12.0f, 15.0f, 0.0f, above));

    const float centre[3] = {4, 4, 20};
    const float near[3] = {9, 8, 21}, wide[3] = {12.1f, 4, 20}, high[3] = {4, 4, 25};
    CHECK(attacks::in_disc(centre, 8.0f, 4.0f, near));
    CHECK_FALSE(attacks::in_disc(centre, 8.0f, 4.0f, wide));
    CHECK_FALSE(attacks::in_disc(centre, 8.0f, 4.0f, high));
    float push[3];
    attacks::slam_push(centre, near, 14.0f, push);
    CHECK(std::sqrt(push[0] * push[0] + push[1] * push[1]) == doctest::Approx(14.0f));
    CHECK(push[0] > 0.0f);
    CHECK(push[1] > 0.0f);
    CHECK(push[2] == doctest::Approx(7.0f));
    attacks::slam_push(centre, centre, 14.0f, push);
    CHECK(push[0] == 0.0f);
    CHECK(push[2] == doctest::Approx(7.0f));
}

TEST_CASE("attacks: the clips give the brain its times") {
    const pose::Poser& p = poser();
    const brain::Params d;
    CHECK(p.duration_ms("bite") == doctest::Approx(d.bite_ms));
    CHECK(p.duration_ms("flame") == doctest::Approx(d.flame_ms));
    CHECK(p.duration_ms("sleep_up") == doctest::Approx(d.sleep_up_ms));
    CHECK(p.duration_ms("sleep_down") == doctest::Approx(d.sleep_down_ms));
    CHECK(p.duration_ms("leap_jump") == doctest::Approx(d.leap_jump_ms));
    CHECK(p.duration_ms("leap_land") == doctest::Approx(d.leap_land_ms));
    CHECK(p.marker_ms("leap_jump", "climb") == doctest::Approx(d.leap_climb_ms).epsilon(0.001));
    CHECK(p.marker_ms("leap_jump", "vanish") == doctest::Approx(d.leap_vanish_ms).epsilon(0.001));
    CHECK(p.marker_ms("leap_land", "strike") == doctest::Approx(d.leap_strike_ms).epsilon(0.001));
    CHECK(p.marker_ms("leap_land", "slam") == doctest::Approx(d.leap_slam_ms).epsilon(0.001));
    CHECK(p.marker_ms("bite", "nothing") < 0.0f);
    // the fire: on while the mouth is open, as the preview's clip switches it
    CHECK(attacks::flame_amount(d.flame_on_ms, d.flame_on_ms, d.flame_off_ms) == 0.0f);
    CHECK(attacks::flame_amount(d.flame_on_ms + 40.0f, d.flame_on_ms, d.flame_off_ms) == doctest::Approx(0.5f));
    CHECK(attacks::flame_amount(3000.0f, d.flame_on_ms, d.flame_off_ms) == 1.0f);
    CHECK(attacks::flame_amount(d.flame_off_ms + 50.0f, d.flame_on_ms, d.flame_off_ms) == doctest::Approx(0.5f));
    CHECK(attacks::flame_amount(d.flame_off_ms + 100.0f, d.flame_on_ms, d.flame_off_ms) == 0.0f);
    // the jaw is open through that span and shut before and after it
    float open[3], shut[3], mid[3], head[3];
    const kanimator::Solved s_open = p.solve("flame", d.flame_on_ms + 200.0f, false, nullptr, 0.0f), s_shut = p.solve("flame", 300.0f, false, nullptr, 0.0f);
    REQUIRE(p.piece_centre(s_open, "jaw_m", 0.0f, open));
    REQUIRE(p.piece_centre(s_open, "head_m", 0.0f, head));
    REQUIRE(p.piece_centre(s_shut, "jaw_m", 0.0f, shut));
    REQUIRE(p.piece_centre(s_shut, "head_m", 0.0f, mid));
    const float gap_open = attacks::len3(std::array<float, 3>{open[0] - head[0], open[1] - head[1], open[2] - head[2]}.data());
    const float gap_shut = attacks::len3(std::array<float, 3>{shut[0] - mid[0], shut[1] - mid[1], shut[2] - mid[2]}.data());
    CHECK(gap_open > gap_shut + 0.05f);
}

TEST_CASE("attacks: the bite's sphere is at the jaws, ahead of the body, and turns with the body") {
  for (const float scale : kScales) {
    INFO("body scale " << scale);
    const float k = body_ratio(scale);
    const pose::Poser& p = poser(scale);
    const kanimator::Solved snap = p.solve("bite", 700.0f, false, nullptr, 0.0f);
    float jaw[3], idle_jaw[3];
    REQUIRE(p.piece_centre(snap, "jaw_m", 0.0f, jaw));
    REQUIRE(p.piece_centre(p.solve("idle", 0.0f, true, nullptr, 0.0f), "jaw_m", 0.0f, idle_jaw));
    MESSAGE("jaw at the snap " << jaw[0] << " " << jaw[1] << " " << jaw[2] << ", idle " << idle_jaw[0] << " " << idle_jaw[1] << " " << idle_jaw[2]);
    CHECK(jaw[1] > 4.0f * k);                   // well ahead (yaw 0 faces +y)
    CHECK(jaw[1] > idle_jaw[1] + 0.5f * k);     // the lunge reaches further than the idle
    CHECK(std::fabs(jaw[0]) < 3.0f * k);
    CHECK(jaw[2] > float(-walk::kStandLift * k - 1.42 * k));   // near the ground a player stands on (the creature is kStandLift over it)
    CHECK(jaw[2] < float(5.08 * k - walk::kStandLift * k));
    // a player standing where the brain bites from is in the sphere; one beside the dragon is not
    const attacks::Tuning t = attacks::Tuning{}.at_scale(scale);
    const float target[3] = {0.0f, jaw[1], 0.0f}, beside[3] = {6.0f * k, 0.0f, 0.0f};
    CHECK(attacks::in_sphere(jaw, t.bite_radius + t.target_radius, target));
    CHECK_FALSE(attacks::in_sphere(jaw, t.bite_radius + t.target_radius, beside));
    // a body facing west (yaw 90) has its jaws to the west
    float west[3];
    REQUIRE(p.piece_centre(snap, "jaw_m", 90.0f, west));
    CHECK(west[0] == doctest::Approx(-jaw[1]).epsilon(0.01));
    CHECK(west[1] == doctest::Approx(jaw[0]).epsilon(0.01).scale(1.0));
  }
}

TEST_CASE("attacks: the flame's cone leaves the head forward and follows the look") {
  for (const float scale : kScales) {
    INFO("body scale " << scale);
    const float k = body_ratio(scale);
    const pose::Poser& p = poser(scale);
    REQUIRE(p.has_fx);
    const int e = p.emitter("flame_core");
    REQUIRE(e >= 0);
    const brain::Params d;
    const float mid = 0.5f * (d.flame_on_ms + d.flame_off_ms);
    const kanimator::Solved s = p.solve("flame", mid, false, nullptr, 0.0f);
    const kanimator::Affine f = p.frame(s, p.fx.emitters[size_t(e)].parent, p.fx.emitters[size_t(e)].steps);
    float apex[3];
    p.point(f.t, 0.0f, apex);
    const float way[3] = {f.r[0][1], f.r[1][1], f.r[2][1]};
    MESSAGE("flame from " << apex[0] << " " << apex[1] << " " << apex[2] << " toward " << way[0] << " " << way[1] << " " << way[2]);
    CHECK(apex[1] > 3.0f * k);
    CHECK(way[1] > 0.5f);      // forward
    CHECK(way[2] < 0.3f);      // not up into the sky
    // looking 40 degrees left turns the fire left (toward -x for a body facing +y)
    const look::Offsets left = look::split(40.0f, 0.0f, look::Params{});
    const kanimator::Solved sl = p.solve("flame", mid, false, &left, 1.0f);
    const kanimator::Affine fl = p.frame(sl, p.fx.emitters[size_t(e)].parent, p.fx.emitters[size_t(e)].steps);
    CHECK(fl.r[0][1] < way[0] - 0.3f);
    // a player in the fire's way is in the cone; one behind the dragon is not
    const attacks::Tuning t = attacks::Tuning{}.at_scale(scale);
    const float ahead[3] = {apex[0] + way[0] * 6.0f * k, apex[1] + way[1] * 6.0f * k, apex[2] + way[2] * 6.0f * k}, behind[3] = {0, -8.0f * k, 0};
    CHECK(attacks::in_cone(apex, way, t.flame_length, t.flame_half_angle, t.target_radius, ahead));
    CHECK_FALSE(attacks::in_cone(apex, way, t.flame_length, t.flame_half_angle, t.target_radius, behind));
  }
}

TEST_CASE("attacks: the fire burns a target close to the mouth, back toward the chest") {
    const attacks::Tuning t;
    const float apex[3] = {0, 11, 4}, way[3] = {0, 0.97f, -0.24f};
    const float under_jaw[3] = {1.5f, 9, 0}, at_chest[3] = {0, 5.2f, 0}, past_zone[3] = {0, -3, 0}, wide[3] = {4.5f, 8, 0}, high[3] = {0, 8, 6};
    CHECK_FALSE(attacks::in_cone(apex, way, t.flame_length, t.flame_half_angle, t.target_radius, under_jaw));   // the cone alone misses it
    CHECK(attacks::in_flame(t, apex, way, under_jaw));
    CHECK(attacks::in_flame(t, apex, way, at_chest));
    CHECK_FALSE(attacks::in_flame(t, apex, way, past_zone));
    CHECK_FALSE(attacks::in_flame(t, apex, way, wide));
    CHECK_FALSE(attacks::in_flame(t, apex, way, high));
    // beside the neck and a little up a slope: a smaller close zone misses it
    const float by_neck[3] = {3.0f, 4.0f, 1.5f}, below[3] = {0, 8, -2.4f};
    CHECK(attacks::in_flame(t, apex, way, by_neck));
    CHECK(attacks::in_flame(t, apex, way, below));
}

TEST_CASE("attacks: the effect tables are the previews'") {
  for (const float scale : kScales) {
    INFO("body scale " << scale);
    const pose::Poser& p = poser(scale);
    REQUIRE(p.has_fx);
    std::set<std::string> names;
    for (const auto& e : p.fx.emitters) names.insert(e.name);
    for (const auto& w : p.fx.shockwaves) names.insert(w.name);
    for (const auto& q : p.fx.pillars) names.insert(q.name);
    for (const char* n : {"flame_core", "flame_body", "embers", "debris", "ground_dust", "ring_strike", "ring_slam", "pillars"}) CHECK(names.count(n) == 1);
    CHECK(names.size() == 8);   // no smoke
    CHECK(p.fx.particles.block * scale == doctest::Approx(1.0f).epsilon(0.01));   // the previews' block is the game's at the body's scale
    // every marker an effect waits for is a marker of leap_land
    for (const auto& w : p.fx.shockwaves) CHECK(p.marker_ms("leap_land", w.at.c_str()) >= 0.0f);
    for (const auto& q : p.fx.pillars) CHECK(p.marker_ms("leap_land", q.at.c_str()) >= 0.0f);
    for (const auto& e : p.fx.emitters)
        if (!e.at.empty()) CHECK(p.marker_ms("leap_land", e.at.c_str()) >= 0.0f);
  }
}

TEST_CASE("fxmath: a particle's way stays in the emitter's cone") {
    kanimator::Affine f;   // +y
    fxmath::Rng r(7);
    for (int i = 0; i < 200; ++i) {
        float d[3], across[3];
        fxmath::way(f, 35.0f, 68.0f, r.next(), r.next(), d, across);
        const float angle = std::acos(d[1]) * 180.0f / fxmath::kPi;
        CHECK(angle >= 34.9f);
        CHECK(angle <= 68.1f);
        CHECK(std::fabs(across[1]) < 1e-5f);
    }
}

TEST_CASE("fxmath: a pillar's model stands on EMTweaks' ghost as the Animator draws it") {
    const pose::Poser& p = poser();
    REQUIRE(p.has_fx);
    REQUIRE(p.fx.pillars.size() == 1);
    kanimator::EffectStart st;
    st.frame = p.frame(p.solve("leap_land", 350.0f, false, nullptr, 0.0f), p.fx.pillars[0].parent, p.fx.pillars[0].steps);
    const std::vector<kanimator::PillarStart> starts = kanimator::pillar_starts(p.fx, 0, st);
    CHECK(starts.size() >= 15);
    CHECK(starts.size() <= size_t(p.fx.pillars[0].count));
    int models = 0;
    for (const kanimator::PillarStart& ps : starts) {
        // its foot is on the ground the dragon stands on, 3.5 to 14 blocks from the strike
        float foot[3];
        p.point(ps.pillar.foot, 0.0f, foot);
        CHECK(foot[2] == doctest::Approx(float(-walk::kStandLift) + 0.3f * kScale).epsilon(0.02));
        float centre[3];
        p.point(st.frame.t, 0.0f, centre);
        const float d = std::sqrt((foot[0] - centre[0]) * (foot[0] - centre[0]) + (foot[1] - centre[1]) * (foot[1] - centre[1]));
        CHECK(d >= 3.4f);
        CHECK(d <= 14.1f);
        CHECK(ps.start_ms >= 0.0f);
        CHECK(ps.hold_ms >= 550.0f);
        // its axis points up (leaned 14 degrees at most)
        CHECK(ps.pillar.axes[1][2] > std::cos(15.0f * fxmath::kPi / 180.0f));
        // the ghost's turn gives back the pillar's axes: columns x, -z, up
        float angles[3];
        fxmath::ghost_angles(ps.pillar.axes, angles);
        double m[3][3];
        ghost::rotation(angles, m);
        for (int i = 0; i < 3; ++i) {
            CHECK(m[i][0] == doctest::Approx(ps.pillar.axes[0][i]).epsilon(0.001).scale(1.0));
            CHECK(m[i][1] == doctest::Approx(-ps.pillar.axes[2][i]).epsilon(0.001).scale(1.0));
            CHECK(m[i][2] == doctest::Approx(ps.pillar.axes[1][i]).epsilon(0.001).scale(1.0));
        }
        kanimator::PillarGrid stack, rubble;
        kanimator::pillar_grids(p.fx, ps.pillar, stack, rubble);
        CHECK(stack.rise > 1.0f);
        const std::vector<char> cub = fxmath::grid_cub(stack, 2 * ps.pillar.number + 1);
        REQUIRE(cub.size() == 12 + 3 * size_t(stack.n[0]) * size_t(stack.n[1]) * size_t(stack.n[2]));
        ghost::Model model;
        std::string why;
        const bool parsed = ghost::parse_cub(reinterpret_cast<const uint8_t*>(cub.data()), cub.size(), &model, &why);
        INFO(why);
        REQUIRE(parsed);
        CHECK(model.size[0] == stack.n[0]);
        CHECK(model.size[1] == stack.n[2]);
        CHECK(model.size[2] == stack.n[1]);   // the model's z is the pillar's axis
        size_t solid = 0, in_grid = 0;
        for (size_t i = 0; i < model.rgb.size(); i += 3) solid += model.rgb[i] || model.rgb[i + 1] || model.rgb[i + 2];
        for (uint32_t c : stack.c) in_grid += c != 0;
        CHECK(solid == in_grid);
        CHECK(solid > 50);
        ++models;
    }
    CHECK(models == int(starts.size()));
}

TEST_CASE("attacks: with the look the bite reaches a target off the line, at the old limit and at the new one") {
  for (const float scale : kScales) {
    INFO("body scale " << scale);
    const float k = body_ratio(scale);
    const pose::Poser& p = poser(scale);
    const attacks::Tuning t = attacks::Tuning{}.at_scale(scale);
    const brain::Params b;
    const kanimator::Solved straight = p.solve("bite", 700.0f, false, nullptr, 0.0f);
    float jaw0[3];
    REQUIRE(p.piece_centre(straight, "jaw_m", 0.0f, jaw0));
    const float reach = jaw0[1];
    const float w = look::clip_weight("bite");
    // a target `deg` to the left at the bite's reach, with the neck turned to it as the look does (a body facing +y has its left at -x)
    auto hit = [&](float deg, float radius, float weight) {
        const float r = deg * 0.017453292519943295f, at[3] = {-std::sin(r) * reach, std::cos(r) * reach, 0.0f};
        const look::Offsets o = look::split(deg, 0.0f, look::Params{});
        float jaw[3];
        REQUIRE(p.piece_centre(p.solve("bite", 700.0f, false, &o, weight), "jaw_m", 0.0f, jaw));
        return attacks::in_sphere(jaw, radius + t.target_radius, at);
    };
    CHECK(hit(0.0f, t.bite_radius, w));
    CHECK(hit(18.0f, t.bite_radius, w));            // the old limit
    CHECK(hit(b.bite_angle, t.bite_radius, w));     // at the new one
    CHECK(hit(-b.bite_angle, t.bite_radius, w));
    CHECK_FALSE(hit(b.bite_angle, 3.2f * k - t.target_radius, 0.3f));   // a bite radius of 2.6 and the target's width, scaled, does not reach it
    CHECK_FALSE(hit(150.0f, t.bite_radius, w));     // behind it is still safe from the bite
    CHECK(t.bite_radius + t.target_radius > 3.2f * k);
    CHECK(b.bite_angle > 18.0f);
    // the jaws follow the look to the side
    const look::Offsets left = look::split(b.bite_angle, 0.0f, look::Params{});
    float jl[3];
    REQUIRE(p.piece_centre(p.solve("bite", 700.0f, false, &left, w), "jaw_m", 0.0f, jl));
    MESSAGE("jaw straight " << jaw0[0] << " " << jaw0[1] << ", with the look " << b.bite_angle << " left " << jl[0] << " " << jl[1]);
    CHECK(jl[0] < jaw0[0] - 1.5f * k);
  }
}

TEST_CASE("attacks: the fire's cone and the slam's disc are large") {
  for (const float scale : kScales) {
    INFO("body scale " << scale);
    const float k = body_ratio(scale);
    const attacks::Tuning t = attacks::Tuning{}.at_scale(scale);
    CHECK(t.flame_length >= 16.0f * k);
    CHECK(t.slam_radius >= 10.0f * k);
    const float apex[3] = {0, 0, 0}, way[3] = {0, 1, 0};
    const float far[3] = {0, 16.0f * k, 0}, past[3] = {0, t.flame_length + t.target_radius + 1.4f * k, 0};   // the target's width is not scaled
    CHECK(attacks::in_cone(apex, way, t.flame_length, t.flame_half_angle, t.target_radius, far));
    CHECK_FALSE(attacks::in_cone(apex, way, t.flame_length, t.flame_half_angle, t.target_radius, past));
    const float centre[3] = {0, 0, 0}, edge[3] = {9.5f * k, 0, 0}, out[3] = {t.slam_radius + t.target_radius + 0.9f * k, 0, 0};
    CHECK(attacks::in_disc(centre, t.slam_radius + t.target_radius, t.slam_height, edge));
    CHECK_FALSE(attacks::in_disc(centre, t.slam_radius + t.target_radius, t.slam_height, out));
  }
}

TEST_CASE("attacks: the look aims the fire at the target through the whole sweep of the clip") {
  for (const float scale : kScales) {
    INFO("body scale " << scale);
    const float k = body_ratio(scale);
    const pose::Poser& p = poser(scale);
    REQUIRE(p.has_fx);
    const int e = p.emitter("flame_core");
    REQUIRE(e >= 0);
    const look::Params lp;
    const attacks::Tuning t = attacks::Tuning{}.at_scale(scale);
    const brain::Params b;
    const float reach = 0.85f * t.flame_length;
    // where the fire goes with the look that flame_aim gives: its yaw and pitch from the mouth, and the target's
    struct Got { float yaw_err, fire_pitch, want_pitch; bool hit; };
    auto aim = [&](float ms, float body_yaw, const float target[3]) {
        float yaw = 0, pitch = 0;
        REQUIRE(p.flame_aim(ms, body_yaw, target, reach, lp, yaw, pitch));
        const look::Offsets o = look::split(yaw, pitch, lp);
        const kanimator::Affine f = p.frame(p.solve("flame", ms, false, &o, 1.0f), p.fx.emitters[size_t(e)].parent, p.fx.emitters[size_t(e)].steps);
        const float along[3] = {f.r[0][1], f.r[1][1], f.r[2][1]};
        float mouth[3], way[3];
        p.point(f.t, body_yaw, mouth);
        pose::Poser::dir(along, body_yaw, way);
        const float dx = target[0] - mouth[0], dy = target[1] - mouth[1], dz = target[2] - mouth[2];
        Got g;
        g.yaw_err = wrap180((std::atan2(-dx, dy) - std::atan2(-way[0], way[1])) * 57.29578f);
        g.fire_pitch = std::asin(way[2]) * 57.29578f;
        g.want_pitch = look::fire_pitch(dz, std::sqrt(dx * dx + dy * dy), reach, lp);
        g.hit = attacks::in_cone(mouth, way, t.flame_length, t.flame_half_angle, t.target_radius, target);
        return g;
    };
    float worst_yaw = 0, worst_pitch = 0;
    for (float ms = b.flame_on_ms; ms <= b.flame_off_ms; ms += 100.0f) {
        // a player 14 blocks ahead on the dragon's ground (the creature is kStandLift over it), and one 12 blocks off, 30 degrees left
        const float ground_z = float(0.08 * k - walk::kStandLift * k);
        const float ahead[3] = {0.0f, 14.0f * k, ground_z}, left[3] = {-6.0f * k, 10.4f * k, ground_z};
        for (const float* target : {ahead, left}) {
            const Got g = aim(ms, 0.0f, target);
            worst_yaw = std::fmax(worst_yaw, std::fabs(g.yaw_err));
            worst_pitch = std::fmax(worst_pitch, std::fabs(g.fire_pitch - g.want_pitch));
            CHECK(g.hit);
            CHECK(g.fire_pitch < 0.0f);   // down at a target on its own ground
        }
    }
    MESSAGE("through the sweep the fire is off the target by " << worst_yaw << " degrees of yaw and " << worst_pitch << " of pitch at most");
    CHECK(worst_yaw < 3.0f);
    CHECK(worst_pitch < 3.0f);
    // a target far past the fire's reach, on the same ground and on a hill: the fire comes down or goes level, never up
    const float mid = 0.5f * (b.flame_on_ms + b.flame_off_ms);
    const float gz = float(0.08 * k - walk::kStandLift * k), far[3] = {0.0f, 45.0f * k, gz}, hill[3] = {0.0f, 45.0f * k, 20.0f * k}, near_hill[3] = {0.0f, 12.0f * k, 9.0f * k};
    CHECK(aim(mid, 0.0f, far).fire_pitch < -8.0f);
    CHECK(aim(mid, 0.0f, hill).fire_pitch < lp.fire_up + 3.0f);
    CHECK(aim(mid, 0.0f, near_hill).fire_pitch < lp.fire_up + 3.0f);
    // a body facing west aims as well
    const float west[3] = {-14.0f * k, 0.0f, float(0.08 * k - walk::kStandLift * k)};
    CHECK(std::fabs(aim(mid, 90.0f, west).yaw_err) < 3.0f);
    CHECK(aim(mid, 90.0f, west).hit);
  }
}

TEST_CASE("pose: a call's own scale gives what a body loaded at that scale gives") {
    const pose::Poser& boss = poser(kBossScale);
    const pose::Poser& pet = poser(kPetScale);
    const float vox[3] = {10.0f, 20.0f, 30.0f};
    float a[3], b[3];
    boss.point(vox, 33.0f, a, kPetScale);
    pet.point(vox, 33.0f, b);
    for (int i = 0; i < 3; ++i) CHECK(a[i] == doctest::Approx(b[i]));
    const kanimator::Solved sb = boss.solve("bite", 700.0f, false, nullptr, 0.0f, kPetScale), sp = pet.solve("bite", 700.0f, false, nullptr, 0.0f);
    float ja[3], jb[3];
    REQUIRE(boss.piece_centre(sb, "jaw_m", 20.0f, ja, kPetScale));
    REQUIRE(pet.piece_centre(sp, "jaw_m", 20.0f, jb));
    for (int i = 0; i < 3; ++i) CHECK(ja[i] == doctest::Approx(jb[i]).epsilon(0.001));
    CHECK(boss.scale_at(0.0f) == kBossScale);
    // the feet: the rig was lowered by the same voxels at both sizes, so the ground is kStandLift times the ratio under the creature
    CHECK(boss.lift_at(0.0f) == doctest::Approx(walk::kStandLift));
    CHECK(boss.lift_at(kPetScale) == doctest::Approx(walk::kStandLift * kPetScale / kBossScale));
    CHECK(pet.lift_at(0.0f) == doctest::Approx(boss.lift_at(kPetScale)));
}

TEST_CASE("attacks: a body's attacks are the boss's lengths times its size over the boss's") {
    const attacks::Tuning boss;
    const attacks::Tuning same = boss.at_scale(kBossScale);
    CHECK(same.bite_radius == doctest::Approx(boss.bite_radius));
    CHECK(same.flame_length == doctest::Approx(boss.flame_length));
    const attacks::Tuning pet = boss.at_scale(kPetScale);
    const float k = kPetScale / kBossScale;
    CHECK(body_ratio(kPetScale) == doctest::Approx(k));
    CHECK(pet.bite_radius == doctest::Approx(boss.bite_radius * k));
    CHECK(pet.bite_knock == doctest::Approx(boss.bite_knock * k));
    CHECK(pet.flame_length == doctest::Approx(boss.flame_length * k));
    CHECK(pet.slam_radius == doctest::Approx(boss.slam_radius * k));
    CHECK(pet.slam_height == doctest::Approx(boss.slam_height * k));
    CHECK(pet.slam_knock == doctest::Approx(boss.slam_knock * k));
    // what is not a length of the body stays
    CHECK(pet.bite_damage == boss.bite_damage);
    CHECK(pet.flame_damage == boss.flame_damage);
    CHECK(pet.slam_damage == boss.slam_damage);
    CHECK(pet.bite_stun_ms == boss.bite_stun_ms);
    CHECK(pet.flame_half_angle == boss.flame_half_angle);
    CHECK(pet.target_radius == boss.target_radius);
}

TEST_CASE("attacks: a stun is given only past the game's 3 s recovery") {
    CHECK(attacks::gated_stun(600, -3001) == 600);   // never stunned, or recovered
    CHECK(attacks::gated_stun(600, -3000) == 0);     // a fresh creature starts at -3000, the game's test is below it
    CHECK(attacks::gated_stun(600, -1) == 0);        // 1 ms after a stun ended
    CHECK(attacks::gated_stun(600, 0) == 0);
    CHECK(attacks::gated_stun(600, 900) == 0);       // still stunned
    CHECK(attacks::gated_stun(0, -5000) == 0);       // no stun asked stays none
}

TEST_CASE("pet fire: the cone and the close zone meet the target's hitbox, not only its centre") {
    const attacks::Tuning t;
    // from play: the mouth at 3.7 out and 1.0 up, the fire level along y; the boss's centre 5.66 out and 3.05 up, a box of 10 x 10 x 9
    const float apex[3] = {0.0f, 3.7f, 1.0f}, way[3] = {0.0f, 0.99f, 0.08f}, centre[3] = {0.0f, 5.66f, 3.05f}, boss[3] = {10.0f, 10.0f, 9.0f};
    CHECK_FALSE(attacks::in_flame(t, apex, way, centre));          // the centre alone is out of the cone (the centre alone misses)
    CHECK(attacks::in_flame_box(t, apex, way, centre, boss));
    // a small mob (1.2 blocks) straight ahead inside the cone, one beside it, one behind the fire's end
    const float mob[3] = {1.2f, 1.2f, 1.2f}, ahead[3] = {0.0f, 8.0f, 1.0f}, beside[3] = {9.0f, 8.0f, 1.0f}, far_c[3] = {0.0f, 3.7f + t.flame_length + 5.0f, 1.0f};
    CHECK(attacks::in_flame_box(t, apex, way, ahead, mob));
    CHECK_FALSE(attacks::in_flame_box(t, apex, way, beside, mob));
    CHECK_FALSE(attacks::in_flame_box(t, apex, way, far_c, mob));
    // a box high above the mouth is out
    const float high[3] = {0.0f, 6.0f, 20.0f};
    CHECK_FALSE(attacks::in_flame_box(t, apex, way, high, mob));
}

TEST_CASE("slam circle: it burns who stands in it, once a tick however many overlap, until cleared") {
    namespace sc = dragon::slam_circle;
    sc::Set set;
    CHECK_FALSE(set.burn_due(10.0f));
    sc::Spot a;
    a.pos[2] = 100 * 65536;
    set.add(a);
    set.add(a);
    CHECK_FALSE(set.burn_due(sc::kTickS * 0.9f));
    CHECK(set.burn_due(sc::kTickS * 0.2f));
    CHECK_FALSE(set.burn_due(0.01f));
    int64_t p[3] = {int64_t((sc::kRadius - 0.1f) * 65536.0f), 0, 101 * 65536};
    CHECK(set.holds(p, 0.0f));
    p[0] += 65536;
    CHECK_FALSE(set.holds(p, 0.0f));
    CHECK(set.holds(p, 1.0f));   // the target's own width
    p[0] = 0;
    p[2] = int64_t((100.0f + sc::kAbove + 0.5f) * 65536.0f);
    CHECK_FALSE(set.holds(p, 0.6f));
    set.clear();
    p[2] = 101 * 65536;
    CHECK_FALSE(set.holds(p, 0.6f));
    CHECK_FALSE(set.burn_due(10.0f));
    CHECK(set.first == 2);
}

TEST_CASE("slam circle: eight a dragon, the oldest goes, serials are not used twice, the message round-trips") {
    namespace sc = dragon::slam_circle;
    CHECK(sc::kMost == 8);
    sc::Set set, other;
    for (int i = 0; i < 11; ++i) {
        sc::Spot s;
        s.pos[0] = i;
        set.add(s);
    }
    CHECK(set.spots.size() == 8);
    CHECK(set.first == 3);
    CHECK(set.spots.front().pos[0] == 3);
    CHECK(set.spots.back().pos[0] == 10);
    other.add(sc::Spot());
    CHECK(set.spots.size() == 8);   // each dragon has its own eight
    const std::vector<uint8_t> msg = sc::pack(-7, set);
    sc::Head h = {};
    std::vector<sc::Spot> got;
    REQUIRE(sc::unpack(msg.data(), msg.size(), h, got));
    CHECK(h.id == -7);
    CHECK(h.first == 3);
    REQUIRE(got.size() == 8);
    CHECK(got.back().pos[0] == 10);
    CHECK_FALSE(sc::unpack(msg.data(), msg.size() - 1, h, got));
    set.clear();
    const std::vector<uint8_t> none = sc::pack(-7, set);
    REQUIRE(sc::unpack(none.data(), none.size(), h, got));
    CHECK(got.empty());
}


TEST_CASE("attacks: the damage stat follows the level, not the health") {
    namespace dmg = dragon::damage;
    for (const dmg::Anchor& a : dmg::kStat) CHECK(dmg::stat(a.level, true) == doctest::Approx(a.stat));
    float last = 0.0f;
    for (int level = 1; level <= 100; ++level) {
        CHECK(dmg::stat(level, true) > last);
        last = dmg::stat(level, true);
    }
    CHECK(dmg::stat(0, true) == dmg::stat(1, true));
    CHECK(dmg::stat(500, true) == dmg::stat(100, true));
    CHECK(dmg::level_of_100(21, false) == doctest::Approx(51.0f));   // vanilla level 21 has power 51
    // the black slam on a level 100 warrior with 55.33 armor (armor blocking half at 18), at 1.69 times damage: 1,000 to 1,300
    const float hit = dragon::attacks::Tuning{}.slam_damage * dmg::stat(100, true) * dragon::kBlackDamageMultiplier;
    const float taken = hit * 18.0f / (18.0f + 55.33f) * 1.69f;
    CHECK(taken > 1000.0f);
    CHECK(taken < 1300.0f);
}

namespace {
KyubuResult KYUBU_CALL no_such_file(KyubuModHandle, const char*, void*, uint32_t, uint32_t*) { return KY_E_NOT_FOUND; }
}  // namespace

TEST_CASE("pose: a missing rig leaves the poser not ready, with the cause") {
    // a zip mod whose package has no data/dragon.rig.toml (the 12-01 failure: the file read from a folder that is not there)
    KyubuApi api = {};
    api.read_package_file = &no_such_file;
    dragon::Files files;
    files.api = &api;
    files.dir = "no-such-folder";
    pose::Poser p;
    CHECK_FALSE(p.ready());
    CHECK_FALSE(p.load(files, kBossScale));
    CHECK_FALSE(p.ready());
    CHECK(p.error.find("dragon.rig.toml") != std::string::npos);
    // the same without the API: the module folder only
    pose::Poser q;
    CHECK_FALSE(q.load(std::string("no-such-folder"), kBossScale));
    CHECK_FALSE(q.ready());
    // the real folder builds it
    CHECK(poser().ready());
}
