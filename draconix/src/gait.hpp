// Not used by the game: part of the procedural gait (the dragon walks with baked clips, move.hpp); the tests run it.
// draconix: where the four feet go while the body moves. No game access and no rig: the body's motion and the
// terrain come in, a world point per foot (planted or on its way) goes out; legs.hpp poses the legs to reach them. Units are blocks,
// seconds and degrees; yaw is counter-clockwise from north, a creature faces (-sin yaw, cos yaw). The world points are relative to an
// origin per dragon (as steer.hpp's state): at 8 million blocks out a float cannot hold a step.
//
// The rule: each foot has a planted point. Its rest point is where it stands in the idle, carried by the body. While nothing is in
// the air, the diagonal pair (front-left + back-right, front-right + back-left) whose planted points are farthest from their rest points
// lifts once that distance passes half a stride, and steps along an arc to the rest point of the body as it will be a little ahead in
// time (the swing time and half the time a foot stands), so it lands ahead in the direction of travel, whatever it is: forward, back,
// sideways or a turn on the spot. A pair never lifts while the other pair is in the air. Standing still, a side (front and back foot of
// one side) still off its rest points by more than `settle` steps back to them, one side at a time. Each foot is set down on the ground
// height under it. Stride, swing time and step height scale with the speed of the feet's rest points (walk, run).
//
// The landing point is half a stance ahead (the stance a trot really has at speed, so the stance is centred on the rest point and
// the front legs can reach it), so a foot never reaches for a point that then moves on: a swing's aim point moves at most `aim_rate`
// while the foot is in the air, and the caller sets a foot down where its leg really put it (`set_down`; the rig's legs of one side
// share one splay, so a foot in the air cannot always reach its point sideways): the planted point then eases toward the point aimed
// at by at most `land_settle`.
// cannot always reach its point sideways): the planted point then eases toward the point aimed at by at most `land_settle`.
#pragma once
#include <cmath>

#include "steer.hpp"

namespace dragon::gait {

enum Foot { FL = 0, FR = 1, BL = 2, BR = 3 };
constexpr int kFeet = 4;
inline int pair_of(int f) { return (f == FL || f == BR) ? 0 : 1; }   // pair 0: front-left + back-right; pair 1: front-right + back-left
inline int side_of(int f) { return (f == FL || f == BL) ? 0 : 1; }   // side 0: left (one splay for both legs), side 1: right

struct V3 {
    float x = 0, y = 0, z = 0;
};

struct Params {
    float stride_min = 0.85f;         // blocks, the stride at a crawl...
    float stride_per_speed = 0.25f;   // ...plus this per block a second of foot speed...
    float stride_max = 1.8f;          // ...up to this (the legs reach about 0.8 block ahead and behind with the body lowered)
    float swing_max = 0.5f;           // seconds in the air at a crawl...
    float swing_per_speed = 0.045f;    // ...minus this per block a second...
    float swing_min = 0.2f;           // ...down to this
    float height_min = 0.5f;          // blocks, the arc's top at a crawl...
    float height_per_speed = 0.06f;
    float height_max = 0.9f;
    float crouch_per_speed = 0.12f;   // blocks the body sinks per block a second of foot speed (legs.hpp: the walk's stance)...
    float bob = 0.08f;                // blocks the body sinks while a pair is mid-air, walking (two legs carry it), back up as they land
    float lift_lead = 0.15f;          // the part of a swing spent lifting before the foot moves ahead, and setting down after
    float crouch_max = 0.35f;         // ...up to this (lower, a front foot far behind can no longer come up to the ground)
    float reach = 0.95f;              // blocks a planted foot may fall behind its rest point: a pair lifts early enough that the other
                                      // pair is no farther than this when it lands (a start from standing, a run)
    float lateral_slack = 0.03f;      // blocks: lat_c . sideways offsets within this counts as held
    float turn_trot = 8.0f;           // degrees a second: turning faster than this, a pair lifts as soon as the other lands
    float settle = 0.2f;              // blocks: standing, a foot off its rest point by more than this steps back
    float settle_delay = 0.15f;       // seconds standing still before the settling steps
    float still_speed = 0.05f;        // blocks a second: slower than this is standing still
    float max_lead = 0.8f;            // seconds: the most the landing point is predicted ahead
    float side_pace = 0.3f;           // blocks a second sideways (and more than 0.8 x ahead, hardly turning): the sides step in turn
    float aim_rate = 4.0f;            // blocks a second: the most a swing's aim point moves while the foot is in the air
    float land_settle = 0.05f;        // blocks: the most a foot set down off its point eases toward it (the first land_time of the stance)
    float land_time = 0.12f;          // seconds
};

// The body's motion: position (blocks, from the dragon's origin), facing, and velocities (from the positions the game shows).
struct Body {
    float x = 0, y = 0;
    float yaw = 0;        // degrees
    float vx = 0, vy = 0; // blocks a second
    float wz = 0;         // degrees a second, counter-clockwise
};

struct FootState {
    bool planted = true;
    V3 pos;               // planted: the planted point; in the air: where it is now
    V3 from;              // in the air: where it lifted
    V3 aim;               // in the air: the landing point it goes to (eased); planted: the point it was aimed at
    float t = 0, dur = 0; // in the air: seconds since it lifted, swing time; planted: seconds since it landed
    float fix_x = 0, fix_y = 0;   // planted: the move toward the aim still to come in the first land_time (set_down)
    float over = 0;               // planted: blocks it stood over the ground when set down, eased to 0 in the first land_time
    int steps = 0;        // steps finished (for tests and logs)
};

struct Planner {
    Params p;
    float rest[kFeet][2] = {};   // the idle's foot points in the body's frame (blocks; x right, y forward)
    // The rig moves the four feet sideways with fewer values than four (one splay a side, the body's shift; the hips' turn adds
    // nothing new), so four planted feet can be held only where lat_c . (their sideways offsets from rest) is 0 (legs::Rig::lat_c).
    // With diagonal pairs a sideways step or a turn breaks that at every landing, so then the other pair lifts at once (a trot with no
    // time on four feet), and standing still a side steps (both its feet) until it holds again. All 0: no such rule.
    float lat_c[kFeet] = {};
    FootState feet[kFeet];
    float still_for = 0;         // seconds the body has stood still
    float crouch = 0;            // blocks: how low the body would rather be now (eased toward crouch_for(speed))
    int last_pair = 1;           // the pair that stepped last
    int mode = 0;                // the pairs: 0 diagonal (pair_of: walking ahead, back, turning), 1 the sides (side_of: walking sideways)
    int settles = 0;             // side steps since the body stood still (at most 4: two each side)
    bool ready = false;

    int pair_index(int f) const { return mode == 1 ? side_of(f) : pair_of(f); }

    // The rest point of foot f for a body at (x, y) facing yaw.
    V3 rest_at(int f, float x, float y, float yaw) const {
        const float r = yaw * 0.017453292519943295f, c = std::cos(r), s = std::sin(r);
        V3 o;
        o.x = x + c * rest[f][0] - s * rest[f][1];
        o.y = y + s * rest[f][0] + c * rest[f][1];
        return o;
    }

    // Every foot planted on the ground under the point given (the clip's feet when the gait fades in).
    template <class Terrain>
    void plant_all(const V3 at[kFeet], Terrain& ground, float zref) {
        for (int f = 0; f < kFeet; ++f) {
            feet[f] = FootState{};
            feet[f].pos = at[f];
            const Ground g = ground(at[f].x, at[f].y);
            feet[f].pos.z = g.ok ? g.top : zref;
            feet[f].aim = feet[f].pos;
        }
        still_for = 0;
        ready = true;
    }

    // Foot f, set down by update() this frame, is drawn at `at` (blocks; z its sole's height over the planted point's z, as the planner's
    // points carry the ground's height): its leg could not quite reach the aim (sideways the legs of a side share one splay), or not quite
    // down. Plant it there, so nothing snaps; it then eases toward the aim by at most land_settle, and down onto the ground, in the first
    // land_time of the stance. (Put on the ground at once, a foot 0.06 block up pulled the body down 0.07 block in that frame.)
    template <class Terrain>
    void set_down(int f, const V3& at, Terrain& ground, float zref) {
        FootState& s = feet[f];
        if (!s.planted) return;
        s.pos.x = at.x;
        s.pos.y = at.y;
        const Ground g = ground(at.x, at.y);
        const float top = g.ok ? g.top : zref;
        s.over = std::fmin(0.3f, std::fmax(-0.15f, at.z - top));   // a little under the ground too (it eases up)
        s.pos.z = top + s.over;
        float dx = s.aim.x - at.x, dy = s.aim.y - at.y;
        const float d = std::sqrt(dx * dx + dy * dy);
        if (d > p.land_settle) {
            dx *= p.land_settle / d;
            dy *= p.land_settle / d;
        }
        s.fix_x = dx;
        s.fix_y = dy;
        s.t = 0;
    }

    float foot_speed(const Body& b) const {   // the fastest rest point's speed
        float best = 0;
        const float w = b.wz * 0.017453292519943295f;
        const float r = b.yaw * 0.017453292519943295f, c = std::cos(r), s = std::sin(r);
        for (int f = 0; f < kFeet; ++f) {
            const float ox = c * rest[f][0] - s * rest[f][1], oy = s * rest[f][0] + c * rest[f][1];
            const float vx = b.vx - w * oy, vy = b.vy + w * ox;
            best = std::fmax(best, std::sqrt(vx * vx + vy * vy));
        }
        return best;
    }
    float stride(float v) const { return std::fmin(p.stride_max, p.stride_min + p.stride_per_speed * v); }
    float swing(float v) const { return std::fmax(p.swing_min, p.swing_max - p.swing_per_speed * v); }
    float height(float v) const { return std::fmin(p.height_max, p.height_min + p.height_per_speed * v); }
    float crouch_for(float v) const { return std::fmin(p.crouch_max, p.crouch_per_speed * v); }
    // Walking: how far behind its rest point a planted foot may fall before its pair lifts (half a stride, or less when the other pair,
    // planted through this pair's swing, would otherwise end up more than `reach` behind).
    float lift_limit(float v) const { return std::fmax(0.05f, std::fmin(0.5f * stride(v), p.reach - v * swing(v))); }
    // Blocks ahead of its rest point a foot lands: half the stance it will have, so the stance is centred on the rest point. Walking, a
    // foot stands from lift_limit ahead to lift_limit behind; trotting (a run, or a turn: the other pair lifts as soon as this one lands)
    // it stands one swing. (Half a stride ahead put a running foot 0.9 block ahead, out of a front leg's reach.)
    float half_stance(float v) const { return std::fmax(lift_limit(v), 0.5f * v * swing(v)); }

    // Where foot f lands when it has `left` seconds of its swing to go: the rest point of the body that much ahead, and half a stance
    // more (so it stands centred on its rest point), on the ground.
    template <class Terrain>
    V3 landing(int f, const Body& b, float v, float left, Terrain& ground, float zref) const {
        float lead = (left > 0 ? left : 0.0f) + (v > p.still_speed ? half_stance(v) / v : 0.0f);
        if (lead > p.max_lead) lead = p.max_lead;
        V3 o = rest_at(f, b.x + b.vx * lead, b.y + b.vy * lead, b.yaw + b.wz * lead);
        const Ground g = ground(o.x, o.y);
        o.z = g.ok ? g.top : zref;
        return o;
    }

    // lat_c . the sideways offsets of the feet from their rest points (blocks, the body's frame).
    float lateral_sum(const Body& b) const {
        const float yr = b.yaw * 0.017453292519943295f, rx = std::cos(yr), ry = std::sin(yr);   // the body's right
        float sum = 0;
        for (int f = 0; f < kFeet; ++f) {
            const V3 r = rest_at(f, b.x, b.y, b.yaw);
            sum += lat_c[f] * ((feet[f].pos.x - r.x) * rx + (feet[f].pos.y - r.y) * ry);
        }
        return sum;
    }

    // How far through its swing a foot is: 0 planted or just lifted, 1 landing.
    float swing_k(int f) const { return feet[f].planted ? 0.0f : std::fmin(1.0f, feet[f].t / std::fmax(1e-6f, feet[f].dur)); }

    // Blocks the body sinks under the walk's crouch now: down while a pair is mid-air, back up as it lands, none standing still. Not up:
    // a front leg is nearly straight in the idle, so the body rising would lift the planted front feet off the ground.
    float dip(float v) const {
        if (v < p.still_speed) return 0.0f;
        float k = 0.0f;
        for (int f = 0; f < kFeet; ++f) k = std::fmax(k, swing_k(f));
        return p.bob * std::fmin(1.0f, v) * std::sin(3.14159265f * k);
    }

    bool pair_in_air(int pr) const {
        for (int f = 0; f < kFeet; ++f)
            if (pair_of(f) == pr && !feet[f].planted) return true;
        return false;
    }

    // One frame of dt seconds. zref is the ground under the body (where a foot goes when the terrain has no answer).
    template <class Terrain>
    void update(const Body& b, float dt, Terrain& ground, float zref) {
        const float v = foot_speed(b);
        still_for = v < p.still_speed ? still_for + dt : 0.0f;
        crouch += (crouch_for(v) - crouch) * std::fmin(1.0f, dt * 4.0f);
        for (int f = 0; f < kFeet; ++f) {
            FootState& s = feet[f];
            if (s.planted) {
                // the first land_time of a stance: a foot set down off its aim (set_down) eases toward it, by land_settle at most, and
                // down onto the ground
                const float t0 = s.t;
                s.t += dt;
                if (t0 < p.land_time && (s.fix_x != 0.0f || s.fix_y != 0.0f || s.over != 0.0f)) {
                    auto ease = [](float k) { k = std::fmin(1.0f, std::fmax(0.0f, k)); return k * k * (3.0f - 2.0f * k); };
                    const float e1 = ease(s.t / p.land_time), d = e1 - ease(t0 / p.land_time);
                    s.pos.x += s.fix_x * d;
                    s.pos.y += s.fix_y * d;
                    const Ground g = ground(s.pos.x, s.pos.y);
                    s.pos.z = (g.ok ? g.top : s.pos.z - s.over * (1.0f - ease(t0 / p.land_time))) + s.over * (1.0f - e1);
                }
                continue;
            }
            // in the air: on along the arc to the aim, which follows the landing point (the body as it will be) at aim_rate at most, so a
            // change of speed or turn moves it smoothly, not at once
            s.t += dt;
            const V3 fresh = landing(f, b, v, s.dur - s.t, ground, zref);
            const float ax = fresh.x - s.aim.x, ay = fresh.y - s.aim.y, al = std::sqrt(ax * ax + ay * ay), amax = p.aim_rate * dt;
            if (al > amax) {
                s.aim.x += ax * amax / al;
                s.aim.y += ay * amax / al;
                const Ground g = ground(s.aim.x, s.aim.y);
                s.aim.z = g.ok ? g.top : zref;
            } else {
                s.aim = fresh;
            }
            const float k = std::fmin(1.0f, s.t / s.dur);
            // the foot lifts first, then moves ahead (smoothstep), and sets down at the end: not a slide along the ground
            const float q = std::fmin(1.0f, std::fmax(0.0f, (k - p.lift_lead) / (1.0f - 2.0f * p.lift_lead)));
            const float e = q * q * (3.0f - 2.0f * q);
            const float dx = s.aim.x - s.from.x, dy = s.aim.y - s.from.y;
            const float len = std::sqrt(dx * dx + dy * dy);
            const float h = height(v) * std::fmin(1.0f, len / (0.5f * stride(v) + 1e-6f));
            s.pos.x = s.from.x + dx * e;
            s.pos.y = s.from.y + dy * e;
            // the arc eases off the ground and back onto it (no stamp): 16 k^2 (1 - k)^2 is 1 at the middle, flat at both ends
            const float arc = 16.0f * k * k * (1.0f - k) * (1.0f - k);
            s.pos.z = s.from.z + (s.aim.z - s.from.z) * e + h * arc;
            if (k >= 1.0f) {
                s.planted = true;
                s.pos = s.aim;
                s.t = 0;
                s.fix_x = s.fix_y = s.over = 0;
                ++s.steps;
            }
        }
        if (pair_in_air(0) || pair_in_air(1)) return;
        auto lift = [&](int f) {
            FootState& s = feet[f];
            s.planted = false;
            s.from = s.pos;
            s.t = 0;
            s.dur = swing(v);
            s.fix_x = s.fix_y = s.over = 0;
            s.aim = landing(f, b, v, s.dur, ground, zref);
        };
        const bool moving = v >= p.still_speed;
        if (!moving) {
            // standing: a side whose feet are off their rest points by more than `settle` (or four feet the rig cannot hold) steps back
            // to them, both feet of the side at once: then their shared splay is free and they land on their points sideways too (a
            // diagonal pair can only land on the line its side's planted foot holds)
            if (still_for < p.settle_delay || settles >= 4) return;
            float serr[2] = {0, 0};
            for (int f = 0; f < kFeet; ++f) {
                const V3 r = rest_at(f, b.x, b.y, b.yaw);
                serr[side_of(f)] = std::fmax(serr[side_of(f)], std::hypot(feet[f].pos.x - r.x, feet[f].pos.y - r.y));
            }
            const int sd = serr[0] >= serr[1] ? 0 : 1;
            if (serr[sd] <= p.settle && std::fabs(lateral_sum(b)) <= p.lateral_slack) return;
            ++settles;
            for (int f = 0; f < kFeet; ++f)
                if (side_of(f) == sd) lift(f);
            return;
        }
        settles = 0;
        // the pairs: diagonal (a trot), unless the body walks mostly sideways and hardly turns: then the sides in turn (a pace). The legs
        // of a side share one splay, so the foot in the air of a diagonal pair stays on the sideways line its side's planted foot holds and
        // cannot step sideways; a side lifted whole can (and a side planted whole holds while the body only slides past it, not turning)
        {
            const float yr = b.yaw * 0.017453292519943295f;
            const float side = std::fabs(b.vx * std::cos(yr) + b.vy * std::sin(yr)), ahead = std::fabs(-b.vx * std::sin(yr) + b.vy * std::cos(yr));
            const float need = mode == 1 ? 0.7f * p.side_pace : p.side_pace;   // a little stickier once pacing
            mode = side > need && side > 0.8f * ahead && std::fabs(b.wz) < p.turn_trot ? 1 : 0;
        }
        // everything planted: the pair farthest off its rest points may lift. Moving, a foot ahead of its rest point (the way that rest
        // point travels) counts half: it has just landed there, and stepping it again would only shorten the stride.
        float err[2] = {0, 0};
        const float w = b.wz * 0.017453292519943295f;
        for (int f = 0; f < kFeet; ++f) {
            const V3 r = rest_at(f, b.x, b.y, b.yaw);
            const float dx = feet[f].pos.x - r.x, dy = feet[f].pos.y - r.y;
            float e = std::sqrt(dx * dx + dy * dy);
            const float rvx = b.vx - w * (r.y - b.y), rvy = b.vy + w * (r.x - b.x);   // the rest point's velocity
            if (dx * rvx + dy * rvy > 0.0f) e *= 0.5f;
            err[pair_index(f)] = std::fmax(err[pair_index(f)], e);
        }
        // turning, four planted feet would need the hips turned far past their reach (the feet ahead and behind go opposite ways), so
        // a turn too trots with no time on four feet
        const bool turning = std::fabs(b.wz) > p.turn_trot;
        const bool held = !turning && std::fabs(lateral_sum(b)) <= p.lateral_slack;
        const float limit = lift_limit(v);
        int pr = err[0] >= err[1] ? 0 : 1;
        if (!held) {
            pr = 1 - last_pair;   // the pair that did not just land
        } else {
            if (err[pr] <= limit) return;
            if (pr == last_pair && err[1 - pr] > limit) pr = 1 - pr;   // both due: alternate
        }
        last_pair = pr;
        for (int f = 0; f < kFeet; ++f)
            if (pair_index(f) == pr) lift(f);
    }
};

// The clips that move the legs themselves: while one plays the gait is off and the clip's own pinned feet rule. The flame keeps the
// idle's stance, so the gait stays on through it.
inline bool clip_owns_legs(const char* clip) {
    static const char* const kOwn[] = {"sleep", "sleep_down", "sleep_up", "bite", "leap_jump", "leap_land"};
    if (!clip) return true;
    for (const char* c : kOwn) {
        size_t i = 0;
        while (c[i] && c[i] == clip[i]) ++i;
        if (!c[i] && !clip[i]) return true;
    }
    return false;
}

// The gait's weight on top of the clip: eased in when a clip that leaves the legs alone plays, out when one that moves them starts.
struct Fade {
    float ms = 300.0f;   // the fade's length (tuning.hpp's kFadeMs, the clips' cross-fade)
    float k = 0;         // 0..1 along the fade
    bool from_zero = false;
    void update(bool on, float dt) {
        const float before = k;
        k += (on ? 1.0f : -1.0f) * dt * 1000.0f / ms;
        k = k < 0 ? 0 : (k > 1 ? 1 : k);
        from_zero = before == 0.0f && k > 0.0f;
    }
    float weight() const { return k * k * (3.0f - 2.0f * k); }
    bool restarted() const { return from_zero; }   // it left 0 this frame
};

}  // namespace dragon::gait
