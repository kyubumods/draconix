// Gait test of draconix. No game needed: gait.hpp plans the feet, legs.cpp poses the dragon's
// own rig (data/dragon.rig.toml, the idle clip and the foot models in assets/models) with the loader's rig code. The body is moved
// along a path at 60 frames a second, and each foot's posed sole point is followed while the planner holds it planted: it must not
// slide more than 0.1 block.
#include "doctest.h"

#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "gait.hpp"
#include "legs.hpp"
#include "walk.hpp"

#ifndef DB_MOD_DIR
#error "DB_MOD_DIR must name mods-gameplay/draconix"
#endif

using namespace dragon;
namespace body = kyubu::game::body;
namespace anim = kyubu::game::anim;

namespace {

constexpr float kScale = 0.126f;   // tuning.hpp's default
const int kIters = std::getenv("GAIT_ITERS") ? std::atoi(std::getenv("GAIT_ITERS")) : 3;

std::string slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

int cub_size(const std::string& path, int s[3]) {
    std::ifstream f(path, std::ios::binary);
    unsigned char h[12] = {};
    f.read(reinterpret_cast<char*>(h), 12);
    for (int i = 0; i < 3; ++i) s[i] = h[4 * i] | h[4 * i + 1] << 8 | h[4 * i + 2] << 16 | h[4 * i + 3] << 24;
    return bool(f);
}

// The body as the mod defines it, from the files in the mod folder (rig nodes with a model get the .cub's size).
std::shared_ptr<const body::BodyDef> dragon_def() {
    static std::shared_ptr<const body::BodyDef> def;
    if (def) return def;
    const std::string dir = DB_MOD_DIR;
    const std::string rig = slurp(dir + "/data/dragon.rig.toml");
    std::vector<body::PieceSpec> pieces;
    std::istringstream in(rig);
    std::string line, name;
    while (std::getline(in, line)) {
        const size_t a = line.find('"'), b = line.rfind('"');
        if (a == std::string::npos || b <= a) continue;
        const std::string q = line.substr(a + 1, b - a - 1);
        if (line.rfind("name", 0) == 0) name = q;
        else if (line.rfind("model", 0) == 0) {
            body::PieceSpec ps;
            ps.node = name;
            REQUIRE(cub_size(dir + "/assets/models/db-" + q, ps.size));
            pieces.push_back(ps);
        }
    }
    std::vector<body::ClipSpec> clips = {{"idle", slurp(dir + "/data/idle.anim.toml")}};
    body::DefineResult r = body::define("dragon", rig, clips, pieces);
    INFO(r.error);
    REQUIRE(r.def);
    def = r.def;
    return def;
}

legs::Rig& dragon_legs() {
    static legs::Rig rig;
    static bool done = false;
    if (!done) {
        std::string why;
        const bool ok = rig.init(dragon_def(), std::string(DB_MOD_DIR) + "/assets/models", why);
        INFO(why);
        REQUIRE(ok);
        done = true;
    }
    return rig;
}

struct SlopeGround {   // z 10 at y 0, rising `slope` blocks a block northward
    float z = 10.0f, slope = 0.0f;
    Ground operator()(float, float y) const {
        Ground g;
        g.ok = true;
        g.top = z + slope * y;
        return g;
    }
};

// The world point (blocks) of a rig-frame point (voxels) for the body at (x, y, yaw), the rig's z 0 at zref; and back.
gait::V3 to_world(const float p[3], const gait::Body& b, float zref) {
    const float r = b.yaw * 0.017453292519943295f, c = std::cos(r), s = std::sin(r);
    gait::V3 o;
    o.x = b.x + kScale * (c * p[0] - s * p[1]);
    o.y = b.y + kScale * (s * p[0] + c * p[1]);
    o.z = zref + kScale * p[2];
    return o;
}
void to_rig(const gait::V3& w, const gait::Body& b, float zref, float out[3]) {
    const float r = b.yaw * 0.017453292519943295f, c = std::cos(r), s = std::sin(r);
    const float dx = (w.x - b.x) / kScale, dy = (w.y - b.y) / kScale;
    out[0] = c * dx + s * dy;
    out[1] = -s * dx + c * dy;
    out[2] = (w.z - zref) / kScale;
}

struct Run {
    float worst_slide = 0;     // blocks: the most a posed sole moved while its foot stayed planted
    float worst_miss = 0;      // blocks: the most a posed sole was off its planned point (planted feet)
    int steps[4] = {0, 0, 0, 0};
    int both_pairs_up = 0;     // frames with a foot of each pair in the air
    float step_along[4] = {0, 0, 0, 0};   // the sum of each landing's move along the body's forward axis, blocks
    float step_side[4] = {0, 0, 0, 0};
    float off_ground = 0;      // blocks: the most a planted point is off the ground under it
    int steps_after_stop = 0;  // steps that began more than a second after the body stopped
    float worst_jump = 0;      // blocks: the most a posed sole moved in one frame (a snap shows here)
    float worst_swing_miss = 0;   // blocks: the most a swinging sole was off its arc ahead or up (it slides along the ground at much)
    float lowest_peak = 1e9f;  // blocks: the lowest top of a swing, sole over its planted height (a foot that does not lift shows here)
    float worst_body_move = 0; // degrees or voxels: the most one of the body's offsets (splays, hips turn, shift, height, pitch) moved in
                               // a frame (a body that snaps round as a foot comes down moves 9 degrees)
    int quick_relifts = 0;     // a foot lifting again less than 0.15 s after it landed (a double step)
    float worst_settle = 0;    // blocks: the most a foot moved settling onto its point in the first land_time of a stance (set_down)
    float air_elbow_max = -1e9f;   // degrees: the most a front leg in the air opened its elbow (positive: folded forward, the wrong way)
};

// Moves the body by (fwd, side) blocks a second in its own frame and turns it by wz degrees a second, for `secs` at 60 frames a second
// (standing still from `stop_at` on), on ground rising `slope` northward. The rig's z 0 is the ground under the body as the server
// side takes it (steer.hpp's body_ground).
Run walk_body(float fwd, float side, float wz, float secs, float slope = 0.0f, float stop_at = 1e9f) {
    legs::Rig& lr = dragon_legs();
    body::Instance in;
    in.def = lr.def;
    walk::ClientGait g;   // the mod's own frame for the legs (walk.hpp's legs_frame): planner, feet set down, spine, solve
    gait::Planner& pl = g.planner;
    for (int f = 0; f < 4; ++f) {
        pl.rest[f][0] = lr.rest[f][0] * kScale;
        pl.rest[f][1] = lr.rest[f][1] * kScale;
        pl.lat_c[f] = std::getenv("GAIT_NO_LAT") ? 0.0f : lr.lat_c[f];
    }
    SlopeGround ground;
    ground.slope = slope;
    SteerParams sp;
    sp.body_length = kScale * 190.0f;   // as main.cpp
    float zref = ground.z;
    gait::Body b;
    gait::V3 start[4];
    for (int f = 0; f < 4; ++f) start[f] = to_world(lr.rest[f], b, zref);
    pl.plant_all(start, ground, zref);   // on the ground; the sole's height over it is added for the solver
    const float* x = g.x;
    Run out;
    bool was_planted[4] = {true, true, true, true};
    gait::V3 plant_at[4];
    gait::V3 lift_at[4];
    gait::V3 prev_w[4];
    float peak[4] = {0, 0, 0, 0};
    for (int f = 0; f < 4; ++f) plant_at[f] = to_world(lr.rest[f], b, zref);
    float last_x[legs::kParams] = {};
    float land_t[4] = {-9.0f, -9.0f, -9.0f, -9.0f};
    bool settled[4] = {true, true, true, true};   // the slide is measured from where a foot stands once it settled (land_time)
    gait::V3 settle_from[4];
    const float dt = 1.0f / 60.0f;
    const int frames = int(secs / dt);
    for (int i = 0; i < frames; ++i) {
        const float r = b.yaw * 0.017453292519943295f;
        // forward is (-sin yaw, cos yaw); right is (cos yaw, sin yaw)
        const bool stopped = i * dt >= stop_at;
        b.vx = stopped ? 0.0f : -std::sin(r) * fwd + std::cos(r) * side;
        b.vy = stopped ? 0.0f : std::cos(r) * fwd + std::sin(r) * side;
        b.wz = stopped ? 0.0f : wz;
        b.x += b.vx * dt;
        b.y += b.vy * dt;
        b.yaw += b.wz * dt;
        if (const auto g = body_ground(ground, b.x, b.y, b.yaw, sp)) zref = g->top;
        bool was_up[4];
        for (int f = 0; f < 4; ++f) was_up[f] = !pl.feet[f].planted;
        const anim::Pose base = in.pose_of(lr.idle, i * dt * 1000.0f, true);
        walk::GaitOut o;
        g.legs_frame(lr, kScale, dt, b, zref, base, ground, o);
        for (int f = 0; f < 4; ++f)
            if (!was_up[f] && !pl.feet[f].planted && i * dt > stop_at + 1.0f) ++out.steps_after_stop;
        for (int k = 8; k < legs::kParams && i > 0; ++k) {   // not the first frame: the harness starts the legs at 0 on a slope
            if (std::getenv("GAIT_TRACE") && std::fabs(x[k] - last_x[k]) > 1.5f)
                std::printf("t %.2f body offset %d moved %.2f -> %.2f (zref %.3f)\n", i * dt, k, last_x[k], x[k], zref);
            out.worst_body_move = std::fmax(out.worst_body_move, std::fabs(x[k] - last_x[k]));
        }
        std::copy(x, x + legs::kParams, last_x);
        float posed[4][3];
        legs::feet(lr, legs::apply(base, x), posed);
        bool up[2] = {false, false};
        for (int f = 0; f < 4; ++f) {
            const gait::V3 w = to_world(posed[f], b, zref);
            const bool planted = pl.feet[f].planted;
            if (!planted) up[pl.pair_index(f)] = true;   // the planner's pairs (diagonal, or the sides walking sideways)
            if (planted && i == 0) plant_at[f] = w;   // where it stands at the start
            if (i > 0) {
                const float j = std::sqrt((w.x - prev_w[f].x) * (w.x - prev_w[f].x) + (w.y - prev_w[f].y) * (w.y - prev_w[f].y) +
                                          (w.z - prev_w[f].z) * (w.z - prev_w[f].z));
                out.worst_jump = std::fmax(out.worst_jump, j);
                if (std::getenv("GAIT_TRACE") && j > 0.06f)
                {
                    std::printf("t %.2f foot %d jump %.3f %s k %.2f x", i * dt, f, j, planted ? "planted" : "in the air", pl.swing_k(f));
                    for (int q = 0; q < legs::kParams; ++q) std::printf(" %.1f", x[q]);
                    std::printf("\n");
                }
            }
            prev_w[f] = w;
            if (!planted) {
                gait::V3 want = pl.feet[f].pos;
                want.z += lr.rest[f][2] * kScale;
                const float fx = -std::sin(r), fy = std::cos(r);
                const float along = (w.x - want.x) * fx + (w.y - want.y) * fy;
                out.worst_swing_miss = std::fmax(out.worst_swing_miss, std::sqrt(along * along + (w.z - want.z) * (w.z - want.z)));
                peak[f] = std::fmax(peak[f], w.z - (pl.feet[f].from.z + lr.rest[f][2] * kScale));
            }
            if (planted && !was_planted[f] && i > 0) {
                out.lowest_peak = std::fmin(out.lowest_peak, peak[f]);
                peak[f] = 0;
            }
            if (planted && !was_planted[f]) land_t[f] = i * dt;
            if (!planted && was_planted[f] && i * dt - land_t[f] < 0.15f) ++out.quick_relifts;
            if (!planted && f < 2) out.air_elbow_max = std::fmax(out.air_elbow_max, x[2 * f + 1]);
            if (planted && !was_planted[f]) {
                settled[f] = false;   // landed this frame: it settles first
                settle_from[f] = w;
                const float fx = -std::sin(r), fy = std::cos(r);
                out.step_along[f] += (pl.feet[f].pos.x - lift_at[f].x) * fx + (pl.feet[f].pos.y - lift_at[f].y) * fy;
                out.step_side[f] += (pl.feet[f].pos.x - lift_at[f].x) * fy - (pl.feet[f].pos.y - lift_at[f].y) * fx;
            }
            if (!planted && was_planted[f]) lift_at[f] = pl.feet[f].from;
            if (planted && !settled[f]) {
                out.worst_settle = std::fmax(out.worst_settle, std::sqrt((w.x - settle_from[f].x) * (w.x - settle_from[f].x) +
                                                                         (w.y - settle_from[f].y) * (w.y - settle_from[f].y) +
                                                                         (w.z - settle_from[f].z) * (w.z - settle_from[f].z)));
                if (pl.feet[f].t >= pl.p.land_time) {
                    settled[f] = true;
                    plant_at[f] = w;
                }
            }
            if (planted && settled[f] && was_planted[f] && i > 0) {
                const float d = std::sqrt((w.x - plant_at[f].x) * (w.x - plant_at[f].x) + (w.y - plant_at[f].y) * (w.y - plant_at[f].y) +
                                          (w.z - plant_at[f].z) * (w.z - plant_at[f].z));
                out.worst_slide = std::fmax(out.worst_slide, d);
                if (std::getenv("GAIT_TRACE") && d > 0.07f)
                    std::printf("t %.2f foot %d slid %.3f since landing (planted %.2f s, mode %d)\n", i * dt, f, d, pl.feet[f].t, pl.mode);
                gait::V3 want = pl.feet[f].pos;
                want.z += lr.rest[f][2] * kScale;
                const float m = std::sqrt((w.x - want.x) * (w.x - want.x) + (w.y - want.y) * (w.y - want.y) + (w.z - want.z) * (w.z - want.z));
                out.worst_miss = std::fmax(out.worst_miss, m);
                out.off_ground = std::fmax(out.off_ground, std::fabs(pl.feet[f].pos.z - ground(pl.feet[f].pos.x, pl.feet[f].pos.y).top));
                if (std::getenv("GAIT_TRACE") && m > (std::getenv("GAIT_MISS") ? float(std::atof(std::getenv("GAIT_MISS"))) : 0.08f)) {   // planted misses (voxels), offsets
                    std::printf("t %.2f foot %d miss %.2f (%.1f %.1f %.1f) x", i * dt, f, m, (w.x - want.x) / kScale, (w.y - want.y) / kScale,
                                (w.z - want.z) / kScale);
                    for (int q = 0; q < legs::kParams; ++q) std::printf(" %.1f", x[q]);
                    std::printf("\n");
                }
            }
            was_planted[f] = planted;
        }
        if (up[0] && up[1]) ++out.both_pairs_up;
    }
    for (int f = 0; f < 4; ++f) out.steps[f] = pl.feet[f].steps;
    std::printf("walk fwd %.1f side %.1f turn %.0f: slide %.3f settle %.3f miss %.3f swing miss %.3f lowest peak %.3f jump %.3f body %.2f "
                "steps %d %d %d %d\n", fwd, side, wz, out.worst_slide, out.worst_settle, out.worst_miss, out.worst_swing_miss, out.lowest_peak,
                out.worst_jump, out.worst_body_move, out.steps[0], out.steps[1], out.steps[2], out.steps[3]);
    return out;
}

}  // namespace

TEST_CASE("the sole points sit on the ground in the idle") {
    legs::Rig& lr = dragon_legs();
    for (int f = 0; f < 4; ++f) {
        INFO("foot " << f << " at " << lr.rest[f][0] << " " << lr.rest[f][1] << " " << lr.rest[f][2]);
        CHECK(std::fabs(lr.rest[f][2]) < 2.0f);
    }
    // left feet at -x, right feet at +x, front feet ahead of the back ones
    CHECK(lr.rest[gait::FL][0] < 0);
    CHECK(lr.rest[gait::FR][0] > 0);
    CHECK(lr.rest[gait::BL][0] < 0);
    CHECK(lr.rest[gait::BR][0] > 0);
    CHECK(lr.rest[gait::FL][1] > lr.rest[gait::BL][1] + 10);
}

TEST_CASE("the solver reaches a foot moved forward and up, and zero offsets at rest") {
    legs::Rig& lr = dragon_legs();
    body::Instance in;
    in.def = lr.def;
    const anim::Pose base = in.pose_of(lr.idle, 0, true);
    float target[4][3], x[legs::kParams] = {};
    const float w[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
    for (int f = 0; f < 4; ++f)
        for (int k = 0; k < 3; ++k) target[f][k] = lr.rest[f][k];
    CHECK(legs::solve(lr, base, target, w, x, 6) < 0.05f);
    for (float v : x) CHECK(std::fabs(v) < 0.5f);
    target[gait::FL][1] += 8;
    target[gait::FL][2] += 4;
    target[gait::BR][1] -= 8;
    const float miss = legs::solve(lr, base, target, w, x, 10);
    INFO("miss " << miss << " voxels");
    CHECK(miss < 1.0f);
}

TEST_CASE("walking forward: feet step forward and stay put while planted") {
    const Run r = walk_body(3.0f, 0, 0, 4.0f);
    CHECK(r.worst_slide < 0.1f);
    CHECK(r.both_pairs_up == 0);
    for (int f = 0; f < 4; ++f) {
        CHECK(r.steps[f] >= 4);
        CHECK(r.step_along[f] > 0);
    }
}

TEST_CASE("walking backward: feet step backward") {
    const Run r = walk_body(-2.0f, 0, 0, 4.0f);
    CHECK(r.worst_slide < 0.1f);
    CHECK(r.both_pairs_up == 0);
    for (int f = 0; f < 4; ++f) {
        CHECK(r.steps[f] >= 3);
        CHECK(r.step_along[f] < 0);
    }
}

TEST_CASE("walking sideways: feet step to the side") {
    const Run r = walk_body(0, 1.5f, 0, 4.0f);
    CHECK(r.worst_slide < 0.1f);
    CHECK(r.both_pairs_up == 0);
    for (int f = 0; f < 4; ++f) {
        CHECK(r.steps[f] >= 3);
        CHECK(r.step_side[f] > 0);
    }
}

TEST_CASE("turning on the spot: feet step round and stay put while planted") {
    const Run r = walk_body(0, 0, 60.0f, 3.0f);   // 180 degrees
    CHECK(r.worst_slide < 0.1f);
    CHECK(r.both_pairs_up == 0);
    for (int f = 0; f < 4; ++f) CHECK(r.steps[f] >= 3);
}

TEST_CASE("running: longer, faster steps, still planted") {
    const Run r = walk_body(7.0f, 0, 0, 3.0f);
    CHECK(r.worst_slide < 0.1f);
    CHECK(r.both_pairs_up == 0);
}

TEST_CASE("standing still: no step") {
    const Run r = walk_body(0, 0, 0, 2.0f);
    for (int f = 0; f < 4; ++f) CHECK(r.steps[f] == 0);
    CHECK(r.worst_slide < 0.1f);
}

TEST_CASE("planner: stride, swing and height scale with speed") {
    gait::Planner p;
    CHECK(p.stride(6) > p.stride(3));
    CHECK(p.swing(6) < p.swing(3));
    CHECK(p.height(6) > p.height(3));
    CHECK(p.stride(100) == doctest::Approx(p.p.stride_max));
    CHECK(p.swing(100) == doctest::Approx(p.p.swing_min));
}

TEST_CASE("walking up and down a slope: feet set down on the ground under them") {
    for (const float slope : {0.15f, -0.15f}) {
        const Run r = walk_body(3.0f, 0, 0, 4.0f, slope);
        INFO("slope " << slope);
        CHECK(r.off_ground < 1e-3f);
        CHECK(r.worst_slide < 0.1f);
        for (int f = 0; f < 4; ++f) CHECK(r.steps[f] >= 4);
    }
}

TEST_CASE("walking in a curve") {
    const Run r = walk_body(3.0f, 0, 30.0f, 4.0f);
    CHECK(r.worst_slide < 0.1f);
    CHECK(r.both_pairs_up == 0);
}

TEST_CASE("stopping: the feet settle and then stand") {
    const Run r = walk_body(3.0f, 0, 0, 4.0f, 0.0f, 1.3f);
    CHECK(r.worst_slide < 0.1f);
    CHECK(r.steps_after_stop == 0);
    for (int f = 0; f < 4; ++f) CHECK(r.steps[f] >= 2);
}

TEST_CASE("fade: off for the clips that move the legs, eased in and out") {
    CHECK(gait::clip_owns_legs("sleep"));
    CHECK(gait::clip_owns_legs("sleep_up"));
    CHECK(gait::clip_owns_legs("bite"));
    CHECK(gait::clip_owns_legs("leap_land"));
    CHECK_FALSE(gait::clip_owns_legs("idle"));
    CHECK_FALSE(gait::clip_owns_legs("flame"));
    gait::Fade f;
    CHECK(f.weight() == 0.0f);
    for (int i = 0; i < 9; ++i) f.update(true, 0.02f);
    CHECK(f.weight() > 0.0f);
    CHECK(f.weight() < 1.0f);
    for (int i = 0; i < 20; ++i) f.update(true, 0.02f);
    CHECK(f.weight() == 1.0f);
    f.update(false, 0.02f);
    CHECK(f.weight() < 1.0f);
    CHECK_FALSE(f.restarted());
    for (int i = 0; i < 30; ++i) f.update(false, 0.02f);
    CHECK(f.weight() == 0.0f);
    f.update(true, 0.02f);
    CHECK(f.restarted());   // back from 0: the caller plants the feet where the clip has them
}

TEST_CASE("walking at the default speed (tuning.hpp, 1 block a second): the full stride, feet planted") {
    const Run r = walk_body(1.0f, 0, 0, 6.0f);
    CHECK(r.worst_slide < 0.1f);
    // the feet do not slide forward without lifting, and the legs do not snap on landing
    CHECK(r.lowest_peak > 0.3f);        // every step lifts the sole 0.3 block or more (the arc's top is 0.56)
    CHECK(r.worst_swing_miss < 0.3f);   // a leg in the air follows its arc ahead and up
    CHECK(r.worst_jump < 0.25f);        // no sole moves more than 0.25 block in a frame (a swing's fastest is about 0.2)
    CHECK(r.both_pairs_up == 0);
    for (int f = 0; f < 4; ++f) {
        CHECK(r.steps[f] >= 3);
        CHECK(r.steps[f] <= 7);   // about 1 block a step: 6 blocks in 6 s
    }
}

// What must not happen: the body snaps round as a foot comes down (a body offset moving 9 to 10
// degrees in one frame on a turn, 1 to 2 walking straight), a foot reaches for a point that then moves on, or the body turns as one
// stiff piece.
TEST_CASE("no snap as a foot comes down: the body's offsets move little in a frame, walking, turning and turning on the spot") {
    struct Path { float fwd, side, wz; };
    for (const Path& q : {Path{1.0f, 0, 0}, Path{1.0f, 0, 40.0f}, Path{3.0f, 0, 40.0f}, Path{0, 0, 40.0f}, Path{0, 0, -60.0f}}) {
        const Run r = walk_body(q.fwd, q.side, q.wz, 5.0f);
        INFO("fwd " << q.fwd << " turn " << q.wz);
        CHECK(r.worst_body_move < 1.5f);   // degrees (splays, hips turn, pitch) or voxels (shift, height) in a 60th of a second
        CHECK(r.worst_slide < 0.1f);
        CHECK(r.worst_settle < 0.15f);     // set down where its leg put it, a foot eases onto its point (0.05 sideways at most) and down
        CHECK(r.quick_relifts == 0);
        CHECK(r.air_elbow_max < 15.0f);    // a front leg in the air folds back, never forward
    }
}

TEST_CASE("walking sideways: the sides step in turn (a diagonal pair cannot step sideways on this rig)") {
    const Run r = walk_body(0, 1.5f, 0, 4.0f);
    CHECK(r.worst_slide < 0.1f);
    CHECK(r.worst_miss < 0.05f);
    CHECK(r.quick_relifts == 0);
}

TEST_CASE("the aim of a foot in the air moves at most aim_rate: a change of speed does not throw the foot at a new point") {
    legs::Rig& lr = dragon_legs();
    gait::Planner pl;
    for (int f = 0; f < 4; ++f) {
        pl.rest[f][0] = lr.rest[f][0] * kScale;
        pl.rest[f][1] = lr.rest[f][1] * kScale;
    }
    SlopeGround ground;
    gait::Body b;
    gait::V3 start[4];
    for (int f = 0; f < 4; ++f) start[f] = to_world(lr.rest[f], b, 10.0f);
    pl.plant_all(start, ground, 10.0f);
    const float dt = 1.0f / 60.0f;
    float most = 0;
    gait::V3 last[4];
    bool was_up[4] = {};
    for (int i = 0; i < 360; ++i) {
        b.vy = (i / 30) % 2 ? 3.0f : 0.2f;   // the speed jumps every half second: the worst a server could do
        b.y += b.vy * dt;
        pl.update(b, dt, ground, 10.0f);
        for (int f = 0; f < 4; ++f) {
            const auto& s = pl.feet[f];
            if (!s.planted && was_up[f]) most = std::fmax(most, std::hypot(s.aim.x - last[f].x, s.aim.y - last[f].y) / dt);
            was_up[f] = !s.planted;
            last[f] = s.aim;
        }
    }
    CHECK(most <= pl.p.aim_rate * 1.001f);
}

TEST_CASE("the landing point is half a stance ahead, so a stance is centred: a running front foot is not put out of reach") {
    gait::Planner pl;
    for (const float v : {1.0f, 3.0f, 5.0f}) {
        INFO("speed " << v);
        const float ahead = pl.half_stance(v);
        CHECK(ahead >= pl.lift_limit(v) - 1e-6f);
        CHECK(ahead <= 0.75f);   // the front legs reach about 0.8 ahead with the body lowered
    }
}

TEST_CASE("spine: the front leads a turn, the hips and tail trail it, and the tail swings past when the turn stops") {
    spine::Model m;
    spine::Out o;
    for (int i = 0; i < 120; ++i) o = m.update(1.0f / 60.0f, 40.0f, 0.0f, 0.0f);   // 2 s turning left at 40 deg/s
    CHECK(o.chest_front > 1.0f);
    CHECK(o.head > 1.0f);
    CHECK(o.hips < -2.0f);                  // the hips trail: the body curves round the turn
    CHECK(o.tail_a < -1.0f);
    CHECK(o.chest_front <= m.p.lead_max + 1e-3f);
    float least_tail = 1e9f, most_tail = -1e9f;
    for (int i = 0; i < 180; ++i) {         // the turn stops
        o = m.update(1.0f / 60.0f, 0.0f, 0.0f, 0.0f);
        least_tail = std::fmin(least_tail, o.tail_a);
        most_tail = std::fmax(most_tail, o.tail_a);
    }
    CHECK(most_tail > 0.5f);                // it swung past the middle (a whip)...
    CHECK(std::fabs(o.tail_a) < 0.5f);      // ...and settled
    CHECK(std::fabs(o.hips) < 0.5f);
    CHECK(std::fabs(o.head) < 0.1f);
    (void)least_tail;
}

TEST_CASE("spine: walking, the hips turn with the back feet (the hip of the foot ahead forward), the head keeps its course") {
    spine::Model m;
    spine::Out o;
    for (int i = 0; i < 120; ++i) o = m.update(1.0f / 60.0f, 0.0f, 0.5f, 0.5f);   // the left feet half a block ahead of the right ones
    CHECK(o.hips < -1.0f);                  // turned right: the left hip forward
    CHECK(o.chest_front < -0.5f);
    CHECK(std::fabs(o.chest_front + o.neck1 + o.neck2 + o.head) < std::fabs(o.chest_front));   // the neck turns most of it back
}
