// Not used by the game: part of the procedural gait (the dragon walks with baked clips, move.hpp); the tests run it.
// draconix: the legs posed to reach the gait's foot points. No game access: the rig and the clips are the
// loader's own code (creature_body_core, kyubu_rig), so a pose here is the pose the game draws. Units: voxels and degrees in the rig's
// frame (x right, y forward, z up; z 0 is the creature's position).
//
// The solve: 14 offsets on top of the playing clip, found by damped Gauss-Newton so the four sole points meet their targets, each offset
// kept small by a weight of its own (the body moves as little as it can):
//   front legs: shoulder and elbow (the paw keeps the clip's angle to the body: claw = -(shoulder + elbow));
//   back legs: the hip, the foot kept flat (hock = -hip), plus a little hock bend of its own (the heel lifts: a back leg has no knee);
//   the splay of each side (one value turns the front and the back leg of a side out: the rig's), the hips' turn (sway) and the body's
//   shift sideways and down (lean toward a far foot, and the body dipping on a long stance), and its pitch (along a slope).
#pragma once
#include <memory>
#include <string>

#include "creature_body_core.h"

namespace dragon::legs {

namespace body = kyubu::game::body;
namespace anim = kyubu::game::anim;

constexpr int kFeet = 4;      // FL, FR, BL, BR (gait.hpp's order)
constexpr int kParams = 14;

struct Rig {
    std::shared_ptr<const body::BodyDef> def;
    int foot_node[kFeet] = {-1, -1, -1, -1};   // the foot pieces' rig nodes
    float foot_p[kFeet][3] = {};               // the sole point in each foot node's frame (voxels)
    float rest[kFeet][3] = {};                 // the sole points in the idle at 0 ms, rig frame
    int idle = -1;                             // the idle's clip index
    float lat_c[kFeet] = {};                   // the one sideways rule four planted feet must keep (gait::Planner::lat_c)

    // Finds the foot pieces (leg_fl_low_m, ...), reads their voxels from `models_dir`/db-<model> and takes each sole point: the
    // middle of the foot's lowest voxels in the idle at 0 ms. False and `why` when something is missing.
    bool init(std::shared_ptr<const body::BodyDef> d, const std::string& models_dir, std::string& why);
};

// The pose: `base` plus the offsets x (kParams numbers, the order above).
anim::Pose apply(const anim::Pose& base, const float x[kParams]);
// The offsets as the loader's per-value vectors (KyubuApi part numbers: hand_l 4, hand_r 3, tail 5, body 1, head 2): v[0] hand_l.rot,
// v[1] hand_r.rot, v[2] hand_l.pos, v[3] hand_r.pos, v[4] tail.rot, v[5] body.pos, v[6] head.rot.
constexpr int kOffsetValues = 7;
void offsets(const float x[kParams], float v[kOffsetValues][3]);
// The four sole points of a pose (rig frame, voxels).
void feet(const Rig& r, const anim::Pose& pose, float out[kFeet][3]);
// Moves x toward the offsets that put the soles on `target` (rig frame, voxels), `iters` rounds from the x given (the last frame's);
// wfoot weighs each foot's miss per axis, sideways, forward, up (gait::Planner::weights).
// `crouch` (voxels) is how far below the clip's the body would rather be: a front leg is nearly straight in the idle, so it can only
// reach ahead, behind or up with the body lowered and the elbows bent (the walk's stance). Returns the farthest a sole stays from its
// target (voxels), among the feet weighed 0.5 or more on every axis.
// `free`, when given, says which offsets the solve may move (the others stay as they are).
float solve(const Rig& r, const anim::Pose& base, const float target[kFeet][3], const float wfoot[kFeet][3], float x[kParams], int iters,
            float crouch = 0.0f, const bool* free = nullptr);

// What a solve rests on: `prior` is where each offset would be with no foot to reach (the body's designed motion: the
// crouch on x[12], spine.hpp's hips turn on x[10]); `damp` the cost a unit of change from `before` (last frame's offsets) adds, so an
// offset the feet leave free eases instead of jumping when the set of planted feet changes (it jumped 9 degrees in a frame on a turn).
// kParams numbers each; damp 0: none.
struct Rest {
    float prior[kParams] = {};
    float damp[kParams] = {};
    float air_damp[kParams] = {};   // solve_walk: the damping of the offsets that move a leg in the air (its second stage)
    float before[kParams] = {};
    float fold[2] = {-30.0f, -30.0f};   // solve_walk: a front leg in the air (FL, FR) has its elbow drawn toward this (degrees,
    float fold_k[2] = {};               // negative: folding back) by this much (0 to 1; the caller eases it out through a swing)
};
float solve(const Rig& r, const anim::Pose& base, const float target[kFeet][3], const float wfoot[kFeet][3], float x[kParams], int iters,
            const Rest& rest, const bool* free = nullptr);
// Rest::damp for a frame of dt seconds that eases the offsets (the legs' joints and the body's splays, hips turn, shift, height, pitch)
// toward their priors over about tau seconds, at any frame rate, where the feet leave them free (the planted feet still pull them at
// once). solve_walk drops it for the legs in the air, which follow their arcs.
void body_damping(float dt, float tau, float damp[kParams]);

// The walk's solve, in two stages: the planted feet first, with every offset free and the feet in the air let go; then each foot in
// the air alone, with only its own leg's two joints free (shoulder and elbow, or hip and hock), ahead and up. A leg in the air so never
// moves the body or the splay that the planted feet stand on (one solve for all four let a lifting leg raise the body and drag the
// planted feet, and its weight jumping on landing snapped the leg down). A leg in the air cannot move sideways (one splay per side, held
// by the planted leg of that side): the caller sets such a foot down where it is (gait::Planner::set_down). When both feet of a side
// are in the air (the standing side steps), that side's splay is free too and they reach their points sideways. Returns solve's miss
// for the planted feet.
float solve_walk(const Rig& r, const anim::Pose& base, const float target[kFeet][3], const bool planted[kFeet], float x[kParams], int iters,
                 const Rest& rest);
float solve_walk(const Rig& r, const anim::Pose& base, const float target[kFeet][3], const bool planted[kFeet], float x[kParams], int iters,
                 float crouch = 0.0f);


}  // namespace dragon::legs
