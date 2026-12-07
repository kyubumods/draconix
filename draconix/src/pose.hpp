// draconix: the mod's own copy of the dragon's body, posed with the loader's rig and clip code (the same
// evaluation the game draws with), so both sides can ask where a piece or an effect's frame is at a clip's time: the server side
// for the attacks' volumes, the client side for the effects. The copy is posed far from the world's large coordinates: its points
// are blocks from the creature's position, turned by the body's yaw. No game access (files only).
#pragma once
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "creature_body_core.h"
#include "files.hpp"
#include "look.hpp"
#include "rig.h"
#include "tuning.hpp"
#include "walk.hpp"

namespace dragon::pose {

namespace kb = kyubu::game::body;
namespace anim = kyubu::game::anim;

struct Poser {
    std::shared_ptr<const kb::BodyDef> def;
    kanimator::Rig fx;          // the body's rig with the previews' effects (data/dragon.fx.toml): emitters, shockwaves, pillars
    bool has_fx = false;
    float scale = kBossScale;   // blocks a voxel of the body it was loaded at; the calls below take another (`at`) for a pet
    std::string rig_text;       // the rig as the body is defined with (its ground lowered by the stand lift)
    std::string clip_pack;      // data/dragon.clips.kbin (`kanim pack`): the clips, parsed; a clip whose text has changed is read from its text
    bool lowered = false;
    std::string error;

    // Reads the rig, the clips and the pieces' sizes from `files` (the package first: a zip mod's data is not on disk).
    // False, with `error`, when the body cannot be built.
    bool load(const Files& files, float scale_) {
        scale = scale_;
        const std::string rig = files.text("data/dragon.rig.toml");
        if (rig.empty()) {
            error = "data/dragon.rig.toml was not read";
            return false;
        }
        rig_text = walk::lowered_rig(rig, float(walk::kStandLift / double(kBossScale)), lowered);   // the same voxels at any scale: the ground is a place of the rig
        std::vector<kb::PieceSpec> ps;
        for (const auto& [node, file] : walk::rig_models(rig_text)) {
            kb::PieceSpec p;
            p.node = node;
            if (!files.cub_size("assets/models/db-" + file, p.size)) {
                error = "cannot read assets/models/db-" + file;
                return false;
            }
            ps.push_back(p);
        }
        std::vector<kb::ClipSpec> cs;
        for (const char* c : walk::kClips) cs.push_back({c, files.text(std::string("data/") + c + ".anim.toml")});
        clip_pack = files.text("data/dragon.clips.kbin");
        kb::DefineResult d = kb::define("dragon", rig_text, cs, ps, clip_pack.data(), clip_pack.size());
        if (!d.def) {
            error = d.error;
            return false;
        }
        def = d.def;
        const std::string fx_text = files.text("data/dragon.fx.toml");
        if (!fx_text.empty()) {
            kanimator::RigLoad r = kanimator::parse_rig(rig_text + "\n" + fx_text, "dragon.fx.toml");
            has_fx = r.ok && r.rig.nodes.size() == def->rig.nodes.size();
            if (has_fx) {
                fx = std::move(r.rig);
                // the table's `block` is the preview's (voxels in a block at the preview's size); in the game a block is 1/scale voxels, so
                // the effects' reaches in blocks (the pillars' ring) hold as the previews' did at the body's own size
                fx.particles.block = 1.0f / scale;
            }
            else error = r.errors.empty() ? "dragon.fx.toml does not fit the rig" : "dragon.fx.toml: " + r.errors[0].message;
        }
        return true;
    }

    // True once load() has built the body. A dragon (boss, den, pet, egg) is made only when this holds: without the body the brain
    // has no hit volumes, so a creature made anyway attacks and hurts nobody.
    bool ready() const { return def != nullptr; }

    // A folder mod, or the unit tests on the source folder: no package.
    bool load(const std::string& folder, float scale_) {
        Files f;
        f.dir = folder;
        return load(f, scale_);
    }

    float duration_ms(const char* clip) const {
        const int i = def ? def->clip_index(clip) : -1;
        return i < 0 ? 0.0f : def->clips[size_t(i)].duration_ms;
    }
    // The time of a clip's marker, ms; below 0 when it has none of that name.
    float marker_ms(const char* clip, const char* name) const {
        const int i = def ? def->clip_index(clip) : -1;
        if (i < 0) return -1.0f;
        for (const anim::Marker& m : def->clips[size_t(i)].clip.markers)
            if (m.name == name) return m.t * def->clips[size_t(i)].duration_ms;
        return -1.0f;
    }

    // The body in a clip at a time, with the look's offsets (null: none) at weight `w`, as creature_body_offset adds them.
    kanimator::Solved solve(const char* clip, float t_ms, bool loop, const look::Offsets* o, float w, float at = 0.0f) const {
        kb::Instance in;
        in.def = def;
        in.scale = scale_at(at);
        in.play(def->clip_index(clip), t_ms, loop, 0.0f);
        if (o && w > 0.0f) {
            in.set_offset(anim::Part::Root, anim::Channel::Pos, o->root_pos, 2);
            in.set_offset(anim::Part::Head, anim::Channel::Pos, o->head_pos, 2);
            in.set_offset(anim::Part::Body, anim::Channel::Rot, o->body_rot, 2);
            in.set_group_weight(2, w > 1.0f ? 1.0f : w);
        }
        return in.solve();
    }

    // The scale a call uses: `at` blocks a voxel, or the body's own for 0 (the boss's).
    float scale_at(float at) const { return at > 0.0f ? at : scale; }
    // Blocks a creature of that body stands above its ground: the boss's (walk::kStandLift, half its box) times the body's size over the
    // boss's. The rig was lowered by that many voxels at any scale, so the feet are on the ground whatever the body's size.
    double lift_at(float at) const { return walk::kStandLift * double(body_ratio(scale_at(at))); }

    // A point of the figure's frame (voxels) as blocks from the creature's position, for a body yaw in degrees.
    void point(const float vox[3], float yaw, float out[3], float at = 0.0f) const {
        const float sc = scale_at(at), r = yaw * 0.017453292519943295f, c = std::cos(r), s = std::sin(r);
        out[0] = sc * (c * vox[0] - s * vox[1]);
        out[1] = sc * (s * vox[0] + c * vox[1]);
        out[2] = sc * vox[2];
    }
    // A direction of the figure's frame turned by the body's yaw.
    static void dir(const float v[3], float yaw, float out[3]) {
        const float r = yaw * 0.017453292519943295f, c = std::cos(r), s = std::sin(r);
        out[0] = c * v[0] - s * v[1];
        out[1] = s * v[0] + c * v[1];
        out[2] = v[2];
    }

    // The centre of a piece's model, blocks from the creature's position. False for no such piece.
    bool piece_centre(const kanimator::Solved& s, const char* piece, float yaw, float out[3], float at = 0.0f) const {
        const int i = def->piece_index(piece);
        if (i < 0) return false;
        const kb::BodyDef::Piece& pc = def->pieces[size_t(i)];
        const float centre[3] = {0.5f * float(pc.size[0]), 0.5f * float(pc.size[1]), 0.5f * float(pc.size[2])}, zero[3] = {0, 0, 0};
        kb::piece_point(*def, s, i, centre, zero, yaw * 0.017453292519943295f, scale_at(at), out);
        return true;
    }

    // The frame of an effect of the fx rig (its parent node's matrix times its own steps), in the figure's frame, voxels.
    kanimator::Affine frame(const kanimator::Solved& s, int parent, const std::vector<kanimator::Step>& steps) const {
        const kanimator::Affine own = kanimator::steps_matrix(steps, s.pose);
        return parent >= 0 && size_t(parent) < s.world.size() ? s.world[size_t(parent)] * own : own;
    }

    int emitter(const char* name) const {
        for (size_t i = 0; i < fx.emitters.size(); ++i)
            if (fx.emitters[i].name == name) return int(i);
        return -1;
    }

    // The look (yaw left +, pitch up +, degrees) that points the fire of the flame clip at `clip_ms` at `target` (blocks from the
    // creature's position) for a body facing `body_yaw`. The clip points the open mouth down and sweeps it left and
    // right (its script's stand-in for the tracking), and the look's turn is split over four joints along the bent neck, so the
    // turn that is missing is not the turn to ask for: the fire's way is measured on the posed body and the look corrected, three
    // times. The pitch is look::fire_pitch's (down at the target, at the fire's `reach` for a far one, never skyward).
    // `flat_out`: the target's distance from the mouth on the ground. False when the rig has no flame emitter.
    bool flame_aim(float clip_ms, float body_yaw, const float target[3], float reach, const look::Params& lp, float& yaw, float& pitch,
                   float* flat_out = nullptr, float at = 0.0f) const {
        const int e = has_fx ? emitter("flame_core") : -1;
        yaw = 0.0f;
        pitch = 0.0f;
        if (e < 0) return false;
        const kanimator::Emitter& em = fx.emitters[size_t(e)];
        for (int it = 0; it < 8; ++it) {
            const look::Offsets o = look::split(yaw, pitch, lp);
            const kanimator::Affine f = frame(solve("flame", clip_ms, false, &o, it == 0 ? 0.0f : 1.0f, at), em.parent, em.steps);
            const float along[3] = {f.r[0][1], f.r[1][1], f.r[2][1]};
            float mouth[3], way[3];
            point(f.t, body_yaw, mouth, at);
            dir(along, body_yaw, way);
            const float dx = target[0] - mouth[0], dy = target[1] - mouth[1], dz = target[2] - mouth[2];
            const float flat = std::sqrt(dx * dx + dy * dy);
            if (flat_out) *flat_out = flat;
            float turn = (std::atan2(-dx, dy) - std::atan2(-way[0], way[1])) * 57.29577951308232f;
            while (turn > 180.0f) turn -= 360.0f;
            while (turn <= -180.0f) turn += 360.0f;
            const float now = std::asin(way[2] > 1.0f ? 1.0f : (way[2] < -1.0f ? -1.0f : way[2])) * 57.29577951308232f;
            yaw += turn;
            pitch += look::fire_pitch(dz, flat, reach, lp) - now;
            yaw = yaw > lp.yaw_max ? lp.yaw_max : (yaw < -lp.yaw_max ? -lp.yaw_max : yaw);
            pitch = pitch > lp.pitch_up ? lp.pitch_up : (pitch < lp.pitch_down ? lp.pitch_down : pitch);
        }
        return true;
    }
};

}  // namespace dragon::pose
