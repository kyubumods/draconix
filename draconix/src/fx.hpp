// draconix: the attacks' effects on the client side, as the Animator previews show them. The tables
// are the rig's own (data/dragon.fx.toml, read by pose.hpp): the flame's three emitters, on while the flame clip's mouth is
// open, and the landing's two shockwaves, rock pillars, debris and dust, started by leap_land's markers.
//
//  * An emitter throws the game's own particles, one record a particle so each has its way in the emitter's cone. The record
//    gives its life, its size from `size` to `size_end`, and, with ground = "stop", that it rests where it meets a block. A
//    particle's colour cannot change with its age: color_end is not shown.
//  * A shockwave is EMTweaks' ring with the rig's numbers.
//  * The black dragon's slam circle (slam_circle.hpp) is EMTweaks' magic circle with a six-point star, purple, with the game's
//    particles rising off it.
//  * A pillar is the Animator's own voxel stack (tools/animator/effects.cpp) drawn as two solid EMTweaks ghosts, its stones and its
//    rubble, slid up out of the ground, held and sunk with the Animator's timing.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "effects.h"
#include "emtweaks.h"
#include "fxmath.hpp"
#include "kyubu.hpp"
#include "pose.hpp"
#include "slam_circle.hpp"

namespace dragon::fx {

// Where a dragon is: its creature's position (world units) and body yaw (degrees), and its body: blocks a voxel (0: the poser's, the
// boss's; a pet's body is smaller).
struct Place {
    int64_t pos[3] = {0, 0, 0};
    float yaw = 0;
    float scale = 0;
};

constexpr int kMaxAFrame = 240;             // particles one emitter throws in one frame at most

struct Fx {
    kyubu::Mod& m;
    const pose::Poser& poser;
    EmShockwaveApi* rings = nullptr;
    EmBeamApi* beams = nullptr;
    EmGhostApi* ghosts = nullptr;
    EmCircleApi* circles = nullptr;
    bool asked = false;
    uint64_t thrown = 0;
    uint32_t pillar_sets = 0;
    // The game's fire against the preview's (at the preview's numbers the flame is too short): the emitters with no marker throw
    // this much faster, for this much longer, this many more particles.
    float flame_speed = 2.24f, flame_life = 1.11f, flame_rate = 1.96f;
    float slam_scale = 1.0f;   // the slam's ring grows this much faster than the preview's (main.cpp, with slam_radius)
    // The black dragon's fire : set before each dragon's effects. The
    // flame emitters then take their colours from kPurple: light at the mouth, from lavender to dark purple in the body of the fire.
    bool purple = false;
    struct Tint {
        const char* emitter;
        float color[3], color_random[3];
    };
    static constexpr Tint kPurple[3] = {
        {"flame_core", {1.0f, 0.94f, 1.0f}, {0.84f, 0.66f, 1.0f}},
        {"flame_body", {0.84f, 0.64f, 1.0f}, {0.3f, 0.08f, 0.52f}},
        {"embers", {0.94f, 0.8f, 1.0f}, {0.62f, 0.34f, 0.95f}},
    };

    struct Window {   // an emitter started by a marker: it throws for `left_ms` from the frame it had then
        int emitter = 0;
        float left_ms = 0;
        Place at;
        kanimator::Affine frame;
        double carry = 0;
    };
    std::vector<Window> windows;

    struct Pillar {
        uint32_t ghost = 0;
        double foot[3] = {0, 0, 0};   // blocks, the world
        float axis[3] = {0, 0, 1};    // the way it slides, a unit vector
        float low = 0, rise = 0, half = 0;   // blocks: fxmath / effects.h's PillarGrid, and half the grid's height
        bool rubble = false;
        float start_ms = 0, hold_ms = 0, rise_ms = 0, sink_ms = 0, age_ms = 0;
    };
    std::vector<Pillar> pillars;

    Fx(kyubu::Mod& mod, const pose::Poser& p) : m(mod), poser(p) {}

    // The body's scale and the ratio to the boss's (kBossScale) for a place.
    float scale_of(const Place& at) const { return poser.scale_at(at.scale); }
    float ratio_of(const Place& at) const { return dragon::body_ratio(scale_of(at)); }

    void ask() {
        if (asked) return;
        asked = true;
        uint32_t v = 0;
        if (m.api()->get_interface(EM_SHOCKWAVE_INTERFACE, EM_SHOCKWAVE_VERSION, reinterpret_cast<void**>(&rings), &v) != KY_OK) rings = nullptr;
        if (m.api()->get_interface(EM_BEAM_INTERFACE, EM_BEAM_VERSION, reinterpret_cast<void**>(&beams), &v) != KY_OK) beams = nullptr;
        if (m.api()->get_interface(EM_GHOST_INTERFACE, EM_GHOST_VERSION, reinterpret_cast<void**>(&ghosts), &v) != KY_OK) ghosts = nullptr;
        if (m.api()->get_interface(EM_CIRCLE_INTERFACE, EM_CIRCLE_VERSION, reinterpret_cast<void**>(&circles), &v) != KY_OK) circles = nullptr;
        m.info("draconix: effects: EMTweaks circle %s, shockwave %s, beam %s, ghost %s, %zu emitter(s), %zu shockwave(s), %zu pillar set(s)", circles ? "yes" : "NO", rings ? "yes" : "NO", beams ? "yes" : "NO",
               ghosts ? "yes" : "NO", poser.fx.emitters.size(), poser.fx.shockwaves.size(), poser.fx.pillars.size());
    }

    // A point of the figure's frame (voxels) in the world: blocks.
    void world(const float vox[3], const Place& at, double out[3]) const {
        float b[3];
        poser.point(vox, at.yaw, b, at.scale);
        for (int i = 0; i < 3; ++i) out[i] = double(at.pos[i]) / 65536.0 + double(b[i]);
    }

    // Throws `count` particles of emitter `e` out of `frame` (the figure's, voxels).
    void throw_particles(int e, const kanimator::Affine& frame, const Place& at, int count) {
        const kanimator::Emitter& em = poser.fx.emitters[size_t(e)];
        const float ratio = ratio_of(at);   // a smaller body throws smaller, slower, closer particles
        const float faster = (em.at.empty() ? flame_speed : 1.0f) * ratio;
        const float* c0 = em.color;
        const float* c1 = em.color_random;
        bool mixed = em.has_color_random;
        if (purple)
            for (const Tint& t : kPurple)
                if (em.name == t.emitter) {
                    c0 = t.color, c1 = t.color_random, mixed = true;
                    break;
                }
        double origin[3];
        world(frame.t, at, origin);
        for (int k = 0; k < count; ++k) {
            fxmath::Rng r(uint64_t(em.seed) << 40 ^ uint64_t(e) << 32 ^ ++thrown);
            const float speed = faster * fxmath::lerp(em.speed.lo, em.speed.hi, r.next());
            const float cu = r.next(), cv = r.next(), mix = r.next(), away = ratio * fxmath::lerp(em.offset.lo, em.offset.hi, r.next());
            float d[3], across[3], dw[3], aw[3];
            fxmath::way(frame, em.cone_min, em.cone, cu, cv, d, across);
            pose::Poser::dir(d, at.yaw, dw);
            pose::Poser::dir(across, at.yaw, aw);
            KyubuParticle p = {};
            p.type = em.gravity ? KY_PARTICLE_SOLID : KY_PARTICLE_NO_GRAVITY;
            for (int i = 0; i < 3; ++i) {
                p.pos[i] = int64_t((origin[i] + double(aw[i] * away)) * 65536.0);
                p.accel[i] = dw[i] * speed;   // a record's `accel` is its particles' starting velocity
                p.color[i] = mixed ? fxmath::lerp(c0[i], c1[i], mix) : c0[i];
            }
            p.color[3] = 1.0f;
            p.scale = std::max(0.01f, em.size * ratio);
            if (em.size_end != em.size) p.scale_end = std::max(0.01f, em.size_end * ratio);
            // the life is between the emitter's two, the flame's drawn out
            const float longer = em.at.empty() ? flame_life : 1.0f;
            p.life_ms = uint32_t(std::max(1.0f, em.life.hi * longer));
            p.life_jitter_ms = std::min(p.life_ms, uint32_t(std::max(0.0f, (em.life.hi - em.life.lo) * longer)));
            if (em.ground_stop) p.flags = KY_PARTICLE_COLLIDE;
            p.count = 1;
            p.spreading = em.spreading;
            m.particle_spawn(p);
        }
    }

    // The emitters with no marker (the flame): each throws `rate` x `amount` particles a second from its frame now. The amount is
    // the caller's: the previews switch the fire with a channel of their own clip, which the game's clip does not have.
    // `carry` (one per emitter, kept by the caller for each dragon) holds the fractions.
    void continuous(const kanimator::Solved& s, const Place& at, double* carry, float dt_s, float amount) {
        const size_t n = std::min(poser.fx.emitters.size(), size_t(fxmath::kMaxEmitters));
        for (size_t e = 0; e < n; ++e) {
            const kanimator::Emitter& em = poser.fx.emitters[e];
            if (!em.at.empty()) continue;
            if (!(amount > 0.0f)) {
                carry[e] = 0.0;
                continue;
            }
            carry[e] += double(em.rate) * flame_rate * amount * dt_s;
            const int count = std::min(int(carry[e]), kMaxAFrame);
            carry[e] -= std::floor(carry[e]);
            if (count > 0) throw_particles(int(e), poser.frame(s, em.parent, em.steps), at, count);
        }
    }

    // ---- the wake-up roar: shockwave rings thrown out of the mouth, and action beams: short bright streaks that burst
    // out of the mouth point in all directions of a cone and fly outward, in volleys, to stress the shout. They follow the head.
    float roar_ms = 2000.0f;           // how long it roars (the sound's length)
    float roar_ring_every_ms = 380.0f;
    float roar_ring_ahead = 3.0f;      // blocks in front of the mouth where a ring starts
    float roar_cone_deg = 110.0f;      // half the cone the streaks go out in
    float roar_volley_every_ms = 110.0f;
    int roar_per_volley = 4;              // streaks a volley
    float roar_streak_len = 9.0f;      // blocks
    float roar_streak_speed = 35.0f;   // blocks a second: how fast a streak flies out
    float roar_streak_life_ms = 200.0f;
    float roar_radius_start = 0.04f, roar_radius_end = 0.28f;   // thin at the mouth end, thicker at the tip

    static constexpr int kMaxStreaks = 40;   // EMTweaks keeps 64 beams at most
    struct Streak {
        uint32_t id = 0;
        float a = 0, phi = 0;   // the way, in the mouth's frame: angle off its line, and round it
        float age_ms = 0;
    };
    struct Roar {
        bool on = false;
        float age_ms = 0, next_ring_ms = 0, next_volley_ms = 0;
        uint64_t seq = 0;
        std::vector<Streak> streaks;
    };

    // The mouth: the first emitter's frame (the flame's), forward along its y axis. Returns false with no emitter.
    bool mouth(const kanimator::Solved& s, kanimator::Affine& f) const {
        if (poser.fx.emitters.empty()) return false;
        const kanimator::Emitter& em = poser.fx.emitters[0];
        f = poser.frame(s, em.parent, em.steps);
        return true;
    }

    static void streak_dir(const kanimator::Affine& f, const Place& at, float a, float phi, float out[3]) {
        const float fwd[3] = {f.r[0][1], f.r[1][1], f.r[2][1]};
        const float u[3] = {f.r[0][0], f.r[1][0], f.r[2][0]};
        const float v[3] = {f.r[0][2], f.r[1][2], f.r[2][2]};
        float d[3];
        for (int i = 0; i < 3; ++i) d[i] = std::cos(a) * fwd[i] + std::sin(a) * (std::cos(phi) * u[i] + std::sin(phi) * v[i]);
        pose::Poser::dir(d, at.yaw, out);
    }

    void roar_ring(const kanimator::Affine& f, const Place& at) {
        if (!rings) return;
        double c[3];
        world(f.t, at, c);
        const float fwd[3] = {f.r[0][1], f.r[1][1], f.r[2][1]};
        float w[3];
        pose::Poser::dir(fwd, at.yaw, w);
        EmShockwaveDef d = {};
        d.size = sizeof d;
        for (int i = 0; i < 3; ++i) d.pos[i] = int64_t((c[i] + double(w[i] * roar_ring_ahead)) * 65536.0);
        for (int i = 0; i < 3; ++i) d.facing[i] = w[i];
        d.inner_radius = 0.8f;
        d.thickness = 0.45f;
        d.expansion = 0.18f;
        d.life_ticks = 32;
        d.fade_on_tick = 10;
        d.fade_speed = 0.05f;
        d.color[0] = 1.0f; d.color[1] = 0.82f; d.color[2] = 0.55f; d.color[3] = 0.3f;
        d.pixel_size = 0.25f;
        rings->spawn(&d);
    }

    // Where a streak is: its start (world units) and way.
    void streak_place(const Streak& k, const kanimator::Affine& f, const Place& at, int64_t pos[3], float dir[3]) const {
        double c[3];
        world(f.t, at, c);
        streak_dir(f, at, k.a, k.phi, dir);
        const double out = 0.5 + double(roar_streak_speed) * double(k.age_ms) / 1000.0;
        for (int i = 0; i < 3; ++i) pos[i] = int64_t((c[i] + double(dir[i]) * out) * 65536.0);
    }

    void roar_volley(Roar& r, const kanimator::Affine& f, const Place& at) {
        if (!beams) return;
        for (int n = 0; n < roar_per_volley && int(r.streaks.size()) < kMaxStreaks; ++n) {
            fxmath::Rng rg(0x524F4152ull << 20 ^ ++r.seq);
            Streak k;
            k.a = roar_cone_deg * 0.0174533f * std::sqrt(rg.next());
            k.phi = 6.2831853f * rg.next();
            EmBeamDef d = {};
            d.size = sizeof d;
            int64_t pos[3];
            streak_place(k, f, at, pos, d.dir);
            for (int i = 0; i < 3; ++i) d.pos[i] = pos[i];
            d.length = roar_streak_len * (0.7f + 0.6f * rg.next());
            d.radius_start = roar_radius_start;
            d.radius_end = roar_radius_end;
            d.color[0] = 1.0f; d.color[1] = 0.93f; d.color[2] = 0.72f; d.color[3] = 0.42f;
            d.edge_alpha = 0.22f;
            d.pixel_size = -1.0f;   // a smooth band: a crisp line, not cells
            d.fade_in_ticks = 0;
            d.life_ticks = uint32_t(roar_streak_life_ms / 20.0f);
            d.fade_on_tick = d.life_ticks / 3;
            d.fade_speed = 0.09f;
            d.additive = 1;
            k.id = beams->spawn(&d);
            if (k.id) r.streaks.push_back(k);
        }
    }

    void roar_start(Roar& r, const kanimator::Solved& s, const Place& at) {
        ask();
        if (beams)
            for (const Streak& k : r.streaks) beams->cancel(k.id);
        r = Roar();
        r.on = true;
        kanimator::Affine f;
        if (!mouth(s, f)) { r.on = false; return; }
        roar_ring(f, at);
        r.next_ring_ms = roar_ring_every_ms;
        roar_volley(r, f, at);
        r.next_volley_ms = roar_volley_every_ms;
        m.info("draconix: roar effect started (rings %s, beams %s)", rings ? "yes" : "NO", beams ? "yes" : "NO");
    }

    // One step of a roar: the streaks fly out of the mouth (and follow it), a volley and now and then a ring are thrown.
    void roar_step(Roar& r, const kanimator::Solved& s, const Place& at, float dt_s) {
        if (!r.on && r.streaks.empty()) return;
        const float dt_ms = dt_s * 1000.0f;
        kanimator::Affine f;
        const bool have = mouth(s, f);
        if (r.on) {
            r.age_ms += dt_ms;
            if (r.age_ms >= roar_ms || !have) r.on = false;
            else {
                if (r.age_ms >= r.next_ring_ms) {
                    roar_ring(f, at);
                    r.next_ring_ms += roar_ring_every_ms;
                }
                if (r.age_ms >= r.next_volley_ms) {
                    roar_volley(r, f, at);
                    r.next_volley_ms += roar_volley_every_ms;
                }
            }
        }
        for (size_t i = 0; i < r.streaks.size();) {
            Streak& k = r.streaks[i];
            k.age_ms += dt_ms;
            if (k.age_ms >= roar_streak_life_ms || !have) {
                if (beams) beams->cancel(k.id);
                r.streaks.erase(r.streaks.begin() + long(i));
                continue;
            }
            int64_t pos[3];
            float d[3];
            streak_place(k, f, at, pos, d);
            if (beams) beams->move(k.id, pos, d, -1.0f);
            ++i;
        }
    }

    // A marker of the playing clip passed: the shockwaves, pillars and emitters that start at it.
    void marker(const char* name, const kanimator::Solved& s, const Place& at) {
        ask();
        const kanimator::Rig& rig = poser.fx;
        for (const kanimator::Shockwave& w : rig.shockwaves) {
            if (w.at != name || !rings) continue;
            const kanimator::Affine f = poser.frame(s, w.parent, w.steps);
            double c[3];
            world(f.t, at, c);
            const float up[3] = {f.r[0][1], f.r[1][1], f.r[2][1]};
            EmShockwaveDef d = {};
            d.size = sizeof d;
            for (int i = 0; i < 3; ++i) d.pos[i] = int64_t(c[i] * 65536.0);
            pose::Poser::dir(up, at.yaw, d.facing);
            const float ratio = ratio_of(at);   // the ring's lengths are blocks (the table's), so they follow the body
            d.inner_radius = w.inner_radius * ratio;
            d.thickness = w.thickness * ratio;
            d.expansion = (w.name == "ring_slam" ? w.expansion * slam_scale : w.expansion) * ratio;
            d.life_ticks = w.life_ticks;
            d.fade_on_tick = w.fade_on_tick;
            d.fade_speed = w.fade_speed;
            for (int i = 0; i < 4; ++i) d.color[i] = w.color[i];
            d.pixel_size = w.pixel_size;
            const uint32_t id = rings->spawn(&d);
            m.info("draconix: effect %s at marker %s -> ring %u", w.name.c_str(), name, id);
        }
        for (size_t e = 0; e < rig.emitters.size() && e < size_t(fxmath::kMaxEmitters); ++e) {
            if (rig.emitters[e].at != name) continue;
            Window w;
            w.emitter = int(e);
            w.left_ms = rig.emitters[e].for_ms;
            w.at = at;
            w.frame = poser.frame(s, rig.emitters[e].parent, rig.emitters[e].steps);
            windows.push_back(w);
            m.info("draconix: effect %s at marker %s for %.0f ms", rig.emitters[e].name.c_str(), name, w.left_ms);
        }
        for (size_t e = 0; e < rig.pillars.size(); ++e)
            if (rig.pillars[e].at == name) start_pillars(e, s, at);
    }

    // The top of the ground near z (blocks) at x, y: the first block down from 4 above that is not air, water or leaves. z itself
    // when the zone does not answer.
    double ground_near(double x, double y, double z) const {
        const int32_t bx = int32_t(std::floor(x)), by = int32_t(std::floor(y)), bz = int32_t(std::floor(z));
        for (int dz = 4; dz >= -8; --dz) {
            KyubuBlock b = {};
            if (m.world_block(bx, by, bz + dz, &b) != KY_OK) return z;
            const unsigned kind = b.type & KY_BLOCK_KIND_MASK;
            if (kind != KY_BLOCK_AIR && kind != KY_BLOCK_WATER && kind != 8u) return double(bz + dz + 1);
        }
        return z;
    }

    void start_pillars(size_t e, const kanimator::Solved& s, const Place& at) {
        if (!ghosts) return;
        const kanimator::Rig& rig = poser.fx;
        const kanimator::Pillars& ps = rig.pillars[e];
        kanimator::EffectStart st;
        st.index = pillar_sets++;
        st.frame = poser.frame(s, ps.parent, ps.steps);
        int made = 0;
        for (const kanimator::PillarStart& p : kanimator::pillar_starts(rig, e, st)) {
            kanimator::PillarGrid grids[2];
            kanimator::pillar_grids(rig, p.pillar, grids[0], grids[1]);
            double foot[3];
            world(p.pillar.foot, at, foot);
            foot[2] = ground_near(foot[0], foot[1], foot[2]);
            for (int part = 0; part < 2; ++part) {
                const kanimator::PillarGrid& g = grids[part];
                const std::vector<char> cub = fxmath::grid_cub(g, 2 * p.pillar.number + 1 + uint32_t(part));
                if (cub.empty()) continue;
                const float (*local)[3] = part == 0 ? p.pillar.axes : p.pillar.flat;
                float axes[3][3];
                for (int j = 0; j < 3; ++j) pose::Poser::dir(local[j], at.yaw, axes[j]);
                Pillar q;
                q.rubble = part == 1;
                for (int i = 0; i < 3; ++i) {
                    q.foot[i] = foot[i];
                    q.axis[i] = axes[1][i];
                }
                q.low = g.low;
                q.rise = g.rise;
                q.half = 0.5f * float(g.n[1]) * g.cell;
                q.start_ms = p.start_ms;
                q.hold_ms = p.hold_ms;
                q.rise_ms = ps.rise_ms;
                q.sink_ms = ps.sink_ms;
                EmGhostDef d = {};
                d.size = sizeof d;
                d.flags = EM_GHOST_SOLID;
                d.cub = cub.data();
                d.cub_size = uint32_t(cub.size());
                fxmath::ghost_angles(axes, d.rotation);
                d.voxel_size = g.cell;
                d.alpha = 1.0f;
                place_pillar(q, 0.0f, d.pos);
                q.ghost = ghosts->spawn(&d);
                if (!q.ghost) continue;
                pillars.push_back(q);
                ++made;
            }
        }
        m.info("draconix: effect %s: %d pillar model(s)", ps.name.c_str(), made);
    }

    // The middle of a pillar's model when `out` of it is out of the ground, world units.
    static void place_pillar(const Pillar& q, float out, int64_t pos[3]) {
        const float shown = q.rubble ? std::min(out, 1.0f) : out;
        const double along = double(q.low) + double(shown - 1.0f) * double(q.rise) + double(q.half);
        for (int i = 0; i < 3; ++i) pos[i] = int64_t((q.foot[i] + double(q.axis[i]) * along) * 65536.0);
    }

    // The ring on the ground where the leap will land: it stays until the slam.
    void mark_landing(const int64_t land[3], float radius, float seconds) {
        ask();
        if (!rings) return;
        EmShockwaveDef d = {};
        d.size = sizeof d;
        for (int i = 0; i < 3; ++i) d.pos[i] = land[i];
        d.pos[2] += int64_t(0.15 * 65536.0);
        d.facing[2] = 1.0f;
        d.thickness = 0.9f;
        d.inner_radius = radius - d.thickness;
        d.life_ticks = uint32_t(std::max(1.0f, seconds * 50.0f));
        d.fade_on_tick = d.life_ticks > 8 ? d.life_ticks - 8 : 0;
        d.fade_speed = 0.125f;
        d.color[0] = 1.0f;
        d.color[1] = 0.22f;
        d.color[2] = 0.08f;
        d.color[3] = 0.4f;   // faint
        const uint32_t id = rings->spawn(&d);
        m.info("draconix: landing spot marked for %.1f s -> ring %u", seconds, id);
    }

    // ---- the black dragon's slam circles (slam_circle.hpp): EMTweaks' magic circle in purple, with a six-point star (two
    // triangles). It lives until slam_circle_end. 0 when EMTweaks has no circle or refused it.
    uint32_t slam_circle(const int64_t pos[3]) {
        ask();
        // EMTweaks keeps 16 circles of all mods and builds the models before it refuses one: asked first, so a retry costs nothing
        if (!circles || circles->count() >= 16) return 0;
        EmCircleDef d = {};
        d.size = sizeof d;
        for (int i = 0; i < 3; ++i) d.pos[i] = pos[i];
        d.radius = dragon::slam_circle::kRadius;
        d.voxel_size = 0.1f;
        d.line_width = 3;
        d.flame_height = 8;
        d.star_points = 6;
        d.star_step = 2;
        const float ring[3] = {0.30f, 0.04f, 0.55f}, flame[3] = {0.86f, 0.66f, 1.0f}, star[3] = {0.66f, 0.26f, 1.0f};
        for (int i = 0; i < 3; ++i) d.ring_color[i] = ring[i], d.flame_color[i] = flame[i], d.star_color[i] = star[i];
        d.seed = 0x44524143u;
        d.alpha = 0.75f;
        d.rise_ticks = 20;
        d.star_delay_ticks = 10;
        d.star_in_ticks = 6;
        d.fade_in_ticks = 10;
        d.spin = -3.0f;
        d.pulse = 0.12f;
        d.pulse_hz = 1.5f;
        return circles->spawn(&d);
    }
    void slam_circle_end(uint32_t id) {
        if (circles && id) circles->end(id, 25);   // half a second of fade
    }
    // One purple particle rising from a random spot of a circle.
    void slam_circle_ember(const int64_t pos[3]) {
        fxmath::Rng r(0x454D4252ull << 20 ^ ++thrown);
        const float a = 6.2831853f * r.next(), d = dragon::slam_circle::kRadius * std::sqrt(r.next()), mix = r.next();
        KyubuParticle p = {};
        p.type = KY_PARTICLE_NO_GRAVITY;
        p.pos[0] = pos[0] + int64_t(double(d * std::cos(a)) * 65536.0);
        p.pos[1] = pos[1] + int64_t(double(d * std::sin(a)) * 65536.0);
        p.pos[2] = pos[2] + int64_t(0.1 * 65536.0);
        p.accel[2] = 1.5f;   // the particles' starting velocity: they drift up
        p.color[0] = fxmath::lerp(0.84f, 0.45f, mix);
        p.color[1] = fxmath::lerp(0.64f, 0.12f, mix);
        p.color[2] = 1.0f;
        p.color[3] = 1.0f;
        p.scale = 0.08f;
        p.count = 1;
        p.spreading = 0.3f;
        m.particle_spawn(p);
    }

    // Every frame: the started emitters and the pillars.
    void frame(float dt_s) {
        for (size_t i = 0; i < windows.size();) {
            Window& w = windows[i];
            const kanimator::Emitter& em = poser.fx.emitters[size_t(w.emitter)];
            const float span = std::min(dt_s * 1000.0f, w.left_ms);
            w.carry += double(em.rate) * span / 1000.0;
            const int count = std::min(int(w.carry), kMaxAFrame);
            w.carry -= double(count);
            if (count > 0) throw_particles(w.emitter, w.frame, w.at, count);
            w.left_ms -= dt_s * 1000.0f;
            if (w.left_ms <= 0.0f) windows.erase(windows.begin() + long(i));
            else ++i;
        }
        for (size_t i = 0; i < pillars.size();) {
            Pillar& q = pillars[i];
            q.age_ms += dt_s * 1000.0f;
            const float age = q.age_ms - q.start_ms;
            if (age >= q.rise_ms + q.hold_ms + q.sink_ms) {
                if (ghosts) ghosts->cancel(q.ghost);
                pillars.erase(pillars.begin() + long(i));
                continue;
            }
            int64_t pos[3];
            place_pillar(q, kanimator::pillar_out(q.rise_ms, q.hold_ms, q.sink_ms, age), pos);
            if (ghosts) ghosts->set(q.ghost, pos, nullptr, -1.0f);
            ++i;
        }
    }

    void clear() {
        if (ghosts)
            for (const Pillar& q : pillars) ghosts->cancel(q.ghost);
        pillars.clear();
        windows.clear();
    }
};

}  // namespace dragon::fx
