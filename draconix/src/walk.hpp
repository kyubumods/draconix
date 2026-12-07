// draconix: one dragon's walk, with no game access: the server side's step each tick (steer.hpp, then the creature's new place) and
// the procedural gait of ClientGait (the velocities from the places the game shows, the sleep-to-idle switch, the fade, the
// planner, the leg solve). The game does not use ClientGait: the dragon walks with baked clips (move.hpp); the tests run it. The
// game parts (the World's blocks, the creature, the body API) come in as values and callables.
// Units: blocks, seconds, degrees, as steer.hpp and gait.hpp.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "gait.hpp"
#include "legs.hpp"
#include "spine.hpp"
#include "steer.hpp"

namespace dragon::walk {

namespace gait = dragon::gait;
namespace legs = dragon::legs;
namespace spine = dragon::spine;

// Where the game's own physics rests a Dragon over the ground: 1.08 blocks. The game lights a creature from the block at its
// position, so a creature kept at the ground's height is lit from inside the ground and drawn black. The server side keeps the
// creature this high and the body is drawn this much lower (lowered_rig), so the feet stand on the ground.
// The game's one box per creature (appearance.size: hit, projectile and push tests, centred on the position), in blocks. The dragon is 24
// long and 10 high; the box covers its chest to its hips, full height . x = y: melee reaches size.x * 0.7 round the centre.
constexpr float kBoxSize[3] = {10.0f, 10.0f, 9.0f};
// The box centre is kept half its height over the ground, so the box stands on the ground, not in it.
constexpr double kStandLift = 0.5 * double(kBoxSize[2]);

// The body's clips, in the order the body is defined with (creature_body_read's clip index). `hatch`, `fly`, `hover`, `climb`, `glide` and `land` are the pet's (its flight).
inline constexpr const char* kClips[] = {"idle", "sleep", "sleep_down", "sleep_up", "bite", "flame", "leap_jump", "leap_land",
                                        "walk", "walk_left", "walk_right", "gallop", "gallop_left", "gallop_right", "walk_back", "hatch", "fly", "hover",
                                        "pet_gallop", "pet_gallop_left", "pet_gallop_right", "climb", "glide", "land"};
constexpr int kClipCount = int(sizeof kClips / sizeof kClips[0]);
constexpr uint32_t kGaitGroup = 1;   // the body's offset group of the gait (the look-at takes another)

// Where the dragon turns about (steer.hpp's pivot_back): the middle of the rig's front (15.5) and back (-21.3) feet, voxels behind the
// centre (times the scale).
constexpr float kPivotVoxels = 2.9f;

// The gait's offsets: legs::offsets' seven values, then the spine's bend (spine.hpp): root.pos (chest_front's yaw on y), head.pos (the
// neck and head yaws) and tail.pos (the tail tip's yaw on z); the tail's yaw rides on legs' tail.rot (z). As KyubuApi parts (0 root,
// 1 body, 2 head, 3 hand_r, 4 hand_l, 5 tail) and channels (0 pos, 1 rot).
constexpr int kGaitValues = legs::kOffsetValues + 3;
inline constexpr uint32_t kOffsetPart[kGaitValues] = {4, 3, 4, 3, 5, 1, 2, 0, 2, 5};
inline constexpr uint32_t kOffsetChan[kGaitValues] = {1, 1, 0, 0, 1, 0, 1, 0, 0, 0};

inline std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// Rig node name -> model file, from the rig text (a node's `name` line, then its `model` line).
inline std::vector<std::pair<std::string, std::string>> rig_models(const std::string& rig) {
    std::vector<std::pair<std::string, std::string>> out;
    std::istringstream in(rig);
    std::string line, name;
    auto quoted = [](const std::string& l) {
        const size_t a = l.find('"'), b = l.rfind('"');
        return a == std::string::npos || b <= a ? std::string() : l.substr(a + 1, b - a - 1);
    };
    while (std::getline(in, line)) {
        if (line.rfind("name", 0) == 0) name = quoted(line);
        else if (line.rfind("model", 0) == 0) out.push_back({name, quoted(line)});
    }
    return out;
}

// The rig text with its root node ("ground") moved down by `voxels`: the whole body is drawn that much under the creature's position.
inline std::string lowered_rig(const std::string& rig, float voxels, bool& ok) {
    const std::string node = "name  = \"ground\"", from = "[\"translate\", 0, 0, 0]";
    const size_t n = rig.find(node);
    const size_t t = n == std::string::npos ? n : rig.find(from, n);
    ok = t != std::string::npos && t - n < 64;
    if (!ok) return rig;
    char to[64];
    std::snprintf(to, sizeof to, "[\"translate\", 0, 0, %.3f]", -double(voxels));
    return rig.substr(0, t) + to + rig.substr(t + from.size());
}

// A .cub model's sizes (its 12-byte header): the mod's own copy of the body needs them for posed points.
inline bool cub_size(const std::string& path, int out[3]) {
    std::ifstream f(path, std::ios::binary);
    unsigned char h[12] = {};
    if (!f.read(reinterpret_cast<char*>(h), 12)) return false;
    for (int i = 0; i < 3; ++i) out[i] = int(h[4 * i] | h[4 * i + 1] << 8 | h[4 * i + 2] << 16 | uint32_t(h[4 * i + 3]) << 24);
    return true;
}

// The ground callables below take absolute blocks: Ground ground(double x, double y, float zfrom, int depth), the top of the first
// solid block going down from zfrom (depth blocks at most) and the water over it (main.cpp's ground_at).

// ---- server, each tick: one dragon's steering

// A tick's dt from the event's milliseconds, clamped to 0.1 s.
inline double tick_dt(double ms) { return ms / 1000.0 > 0.1 ? 0.1 : ms / 1000.0; }

struct ServerWalk {
    bool placed = false;       // origin, lift and state are taken from the first tick in the map
    double lift = 0.0;         // blocks from the feet to the creature's box centre (logged only)
    double ox = 0.0, oy = 0.0; // the steering runs in blocks from this origin: at 8 million blocks out a float cannot hold a 0.06 step
    SteerState st;

    // The first tick the creature is in the map: the creature stands on the ground, its z is the rig's z 0 (a spawn height kept as a
    // lift would float or bury it). have_ground: the World is up (ground may be called).
    template <class GroundAt>
    // `scan_up`: blocks over the creature the ground is looked for from. The default 30 finds the surface for a creature low in the terrain, but
    // under a roof (a den's cave) it takes the roof's top: a creature that stands in the open there asks for less.
    void place(const int64_t pos[3], float yaw, bool have_ground, GroundAt& ground, float scan_up = 30.0f) {
        placed = true;
        ox = double(pos[0]) / 65536.0;
        oy = double(pos[1]) / 65536.0;
        st.x = 0.0f;
        st.y = 0.0f;
        st.yaw = yaw;
        const double cz = double(pos[2]) / 65536.0;
        st.z = float(cz);
        put_on(st, st.z);
        if (have_ground) {
            const Ground g = ground(ox, oy, float(cz) + scan_up, 70);
            lift = g.ok ? cz - double(g.top) : 0.0;
            if (g.ok) st.z = st.h = g.top;
        }
    }

    // One step toward the goal (absolute blocks).
    template <class GroundAt>
    SteerResult step(const double goal[2], float dt, const SteerParams& steer, GroundAt& ground) {
        struct Terrain {
            GroundAt& ground;
            float zfrom;
            double ox, oy;
            Ground operator()(float x, float y) { return ground(ox + double(x), oy + double(y), zfrom, 40); }
        } terrain{ground, st.z + 3.0f, ox, oy};   // a step up is at most half a block (steer.hpp)
        return steer_step(st, float(goal[0] - ox), float(goal[1] - oy), dt, terrain, steer);
    }

    // One step with no goal: the speed and the turn die down (steer_coast). Arrived once it stands.
    template <class GroundAt>
    SteerResult coast(float dt, const SteerParams& steer, GroundAt& ground) {
        struct Terrain {
            GroundAt& ground;
            float zfrom;
            double ox, oy;
            Ground operator()(float x, float y) { return ground(ox + double(x), oy + double(y), zfrom, 40); }
        } terrain{ground, st.z + 3.0f, ox, oy};
        return steer_coast(st, dt, terrain, steer);
    }

    // The creature's place (world units): position set and velocity zeroed every tick, nothing else moves the dragon.
    void creature_pos(int64_t out[3]) const {
        out[0] = int64_t((ox + double(st.x)) * 65536.0);
        out[1] = int64_t((oy + double(st.y)) * 65536.0);
        out[2] = int64_t((double(shown_height(st)) + kStandLift) * 65536.0);
    }
};

// ---- client, each frame: one dragon's gait, from the movement the game shows

// A frame's dt from the event's milliseconds: false when the frame is to be skipped. Clamped to 0.1 s.
inline bool gait_dt(double ms, double& dt) {
    dt = ms / 1000.0;
    if (!(dt > 0.0005)) return false;
    if (dt > 0.1) dt = 0.1;
    return true;
}

struct GaitOut {
    enum class Do { Nothing, PlayIdle, Off, Offsets } what = Do::Nothing;
    // PlayIdle: play "idle" (loop, fade kFadeMs) and nothing more this frame. Off: the gait group's weight to 0.
    // Offsets: set the kGaitValues offsets (kOffsetPart/kOffsetChan) in group kGaitGroup, then the group's weight.
    float v[kGaitValues][3] = {};
    float weight = 0;
    float speed = 0;            // blocks a second, smoothed
    float miss = 0;             // voxels: the leg solve's miss this frame
    int steps = 0;              // all feet's finished steps
    bool log = false;           // a log line is due (main.cpp's every 120 frames, when the steps changed)
    float log_worst_miss = 0;   // voxels, since the last log line
};

struct ClientGait {
    bool seen = false;
    double ox = 0, oy = 0;
    double px = 0, py = 0;          // last frame's position, blocks
    float pyaw = 0;
    float vx = 0, vy = 0, wz = 0;   // smoothed velocities
    gait::Planner planner;
    gait::Fade fade;
    spine::Model spine;             // the body's sideways bend (spine.hpp)
    spine::Out bend;                // this frame's
    float body_ease = 0.15f;        // seconds: the leg solve eases the body's offsets the feet leave free over about this (legs::Rest)
    float air_ease = 0.03f;         // seconds: the same, lighter, for the legs in the air (they follow their arcs)
    float x[legs::kParams] = {};
    unsigned frames = 0;
    float worst_miss = 0;           // voxels, since the last log line
    int logged_steps = -1;

    // pos: the creature's place (world units) and yaw (degrees); clip, time_ms, loop: the body's state (creature_body_read).
    template <class GroundAt>
    GaitOut frame(const legs::Rig& leg_rig, const SteerParams& steer, float sc, double dt, const int64_t pos[3], float yaw, int clip, float time_ms,
                  bool loop, GroundAt& ground) {
        GaitOut o;
        const double cpx = double(pos[0]) / 65536.0, cpy = double(pos[1]) / 65536.0, pz = double(pos[2]) / 65536.0;
        if (!seen) {
            seen = true;
            ox = px = cpx;
            oy = py = cpy;
            pyaw = yaw;
        }
        // velocities from the positions shown, smoothed over about 0.1 s (the server moves it once a tick, the frames come faster)
        const float a = float(1.0 - std::exp(-dt / 0.1));
        vx += (float((cpx - px) / dt) - vx) * a;
        vy += (float((cpy - py) / dt) - vy) * a;
        wz += (wrap180(yaw - pyaw) / float(dt) - wz) * a;
        px = cpx;
        py = cpy;
        pyaw = yaw;
        const float speed = std::sqrt(vx * vx + vy * vy);
        o.speed = speed;
        // a sleeping dragon that moves stands up into the idle
        if (std::strcmp(kClips[clip], "sleep") == 0 && (speed > 0.3f || std::fabs(wz) > 10.0f)) {
            o.what = GaitOut::Do::PlayIdle;
            return o;
        }
        fade.update(!gait::clip_owns_legs(kClips[clip]), float(dt));
        if (fade.weight() <= 0.0f) {
            for (float& v : x) v = 0.0f;
            o.what = GaitOut::Do::Off;
            return o;
        }
        struct Terrain {
            GroundAt& ground;
            float zfrom;
            double ox, oy;
            Ground operator()(float x, float y) const { return ground(ox + double(x), oy + double(y), zfrom, 40); }
        } terrain{ground, float(pz - kStandLift) + 2.0f, ox, oy};   // the ground under the body plus 2: a foot steps up 2 blocks at most
        gait::Body b;
        b.x = float(cpx - ox);
        b.y = float(cpy - oy);
        b.yaw = yaw;
        b.vx = vx;
        b.vy = vy;
        b.wz = wz;
        const float zref = float(pz - kStandLift);   // the rig's z 0 is the creature's z: the body's own height, not a mean of the ground under it
        const float r = b.yaw * 0.017453292519943295f, cs = std::cos(r), sn = std::sin(r);
        kyubu::game::body::Instance in;
        in.def = leg_rig.def;
        const kyubu::game::anim::Pose base = in.pose_of(clip, time_ms, loop);
        if (fade.restarted() || !planner.ready) {   // plant the feet where the clip has them
            for (int f = 0; f < gait::kFeet; ++f) {
                planner.rest[f][0] = leg_rig.rest[f][0] * sc;
                planner.rest[f][1] = leg_rig.rest[f][1] * sc;
                planner.lat_c[f] = leg_rig.lat_c[f];
            }
            float feet[legs::kFeet][3];
            legs::feet(leg_rig, base, feet);
            gait::V3 at[gait::kFeet];
            for (int f = 0; f < gait::kFeet; ++f) {
                at[f].x = b.x + sc * (cs * feet[f][0] - sn * feet[f][1]);
                at[f].y = b.y + sc * (sn * feet[f][0] + cs * feet[f][1]);
            }
            planner.plant_all(at, terrain, zref);
            for (float& v : x) v = 0.0f;
            spine.reset();
        }
        legs_frame(leg_rig, sc, float(dt), b, zref, base, terrain, o);
        worst_miss = std::fmax(worst_miss, o.miss);
        o.weight = fade.weight();
        o.what = GaitOut::Do::Offsets;
        for (const auto& f : planner.feet) o.steps += f.steps;
        if (++frames % 120 == 1 && (o.steps != logged_steps || frames == 1)) {   // standing still, quiet
            logged_steps = o.steps;
            o.log = true;
            o.log_worst_miss = worst_miss;
            worst_miss = 0;
        }
        return o;
    }

    // The legs' part of a frame, once the body's motion (b, blocks from the origin), the ground under it (zref) and the clip's pose are
    // known: the planner, the feet set down where their legs are, the spine's bend, the leg solve. Fills o.miss and o.v. The gait tests
    // call it with a body of their own (planner.rest, lat_c and the planted feet set first).
    template <class Terrain>
    void legs_frame(const legs::Rig& leg_rig, float sc, float dt, const gait::Body& b, float zref, const kyubu::game::anim::Pose& base,
                    Terrain& terrain, GaitOut& o) {
        const float r = b.yaw * 0.017453292519943295f, cs = std::cos(r), sn = std::sin(r);
        // the planner in steps of 1/30 s at most, the body moved along between last frame's place and this one (a slow frame
        // would otherwise leave the feet behind)
        int steps_before[gait::kFeet];
        for (int f = 0; f < gait::kFeet; ++f) steps_before[f] = planner.feet[f].steps;
        const int sub = std::min(8, int(std::ceil(dt * 30.0)));
        for (int k = 1; k <= sub; ++k) {
            const float t = float(k) / float(sub), back = 1.0f - t;
            gait::Body bk = b;
            bk.x = b.x - float(dt) * back * b.vx;
            bk.y = b.y - float(dt) * back * b.vy;
            bk.yaw = b.yaw - float(dt) * back * b.wz;
            planner.update(bk, float(dt) / float(sub), terrain, zref);
        }
        // a foot set down this frame stands where its leg put it (last frame's solve, the body now): nothing snaps sideways
        bool any_landed = false;
        for (int f = 0; f < gait::kFeet; ++f) any_landed = any_landed || planner.feet[f].steps != steps_before[f];
        if (any_landed) {
            float soles[legs::kFeet][3];
            legs::feet(leg_rig, legs::apply(base, x), soles);
            for (int f = 0; f < gait::kFeet; ++f) {
                if (planner.feet[f].steps == steps_before[f] || !planner.feet[f].planted) continue;
                gait::V3 at;
                at.x = b.x + sc * (cs * soles[f][0] - sn * soles[f][1]);
                at.y = b.y + sc * (sn * soles[f][0] + cs * soles[f][1]);
                at.z = zref + sc * (soles[f][2] - leg_rig.rest[f][2]);   // as the planner's points: the ground's height under a sole at rest
                planner.set_down(f, at, terrain, zref);
            }
        }
        float target[legs::kFeet][3];
        bool planted[legs::kFeet];
        float ahead[gait::kFeet];   // blocks each foot stands ahead of its rest point, along the body
        for (int f = 0; f < gait::kFeet; ++f) {
            const float dx = (planner.feet[f].pos.x - b.x) / sc, dy = (planner.feet[f].pos.y - b.y) / sc;
            target[f][0] = cs * dx + sn * dy;
            target[f][1] = -sn * dx + cs * dy;
            target[f][2] = (planner.feet[f].pos.z - zref) / sc + leg_rig.rest[f][2];
            planted[f] = planner.feet[f].planted;
            ahead[f] = sc * (target[f][1] - leg_rig.rest[f][1]);
        }
        // the body's bend: the front leads the turn, the hips and tail follow it, and sway with the feet
        bend = spine.update(dt, b.wz, ahead[gait::FL] - ahead[gait::FR], ahead[gait::BL] - ahead[gait::BR]);
        const float speed_now = std::sqrt(b.vx * b.vx + b.vy * b.vy);
        legs::Rest rest;
        rest.prior[10] = bend.hips;
        rest.prior[12] = -(planner.crouch + planner.dip(speed_now)) / sc;
        legs::body_damping(dt, body_ease, rest.damp);
        legs::body_damping(dt, air_ease, rest.air_damp);
        std::memcpy(rest.before, x, sizeof x);
        for (int f = 0; f < 2; ++f) {   // the front elbows fold back in the first part of a swing, never forward
            const float k = std::fmin(1.0f, std::fmax(0.0f, (0.6f - planner.swing_k(f)) / 0.25f));
            rest.fold_k[f] = planted[f] ? 0.0f : k * k * (3.0f - 2.0f * k);
        }
        o.miss = legs::solve_walk(leg_rig, base, target, planted, x, 3, rest);
        legs::offsets(x, o.v);
        o.v[4][2] = bend.tail_a;   // tail.rot.z: every tail joint
        o.v[7][0] = 0.0f, o.v[7][1] = bend.chest_front, o.v[7][2] = 0.0f;   // root.pos.y: chest_front's yaw
        o.v[8][0] = bend.neck1, o.v[8][1] = bend.neck2, o.v[8][2] = bend.head;
        o.v[9][0] = 0.0f, o.v[9][1] = 0.0f, o.v[9][2] = bend.tail_b;       // tail.pos.z: tail joints 3 to 5 more
    }
};

}  // namespace dragon::walk
