// Not used by the game: part of the procedural gait (the dragon walks with baked clips, move.hpp); the tests run it.
// draconix: the body's sideways bend, on top of the gait. No game access and no rig. The chest's yaw is the creature's (the server turns
// it); the rest of the spine is a chain of yaws, each relative to the piece before it:
//   - the front (chest_front, neck1, neck2, head) leads a turn: each joint turns into it by `lead` seconds of the turn rate, eased;
//   - the hips and the five tail pieces follow: each is a damped spring on the yaw of the piece before it, damped against the ground, so
//     on a turn they trail (the body curves round the turn) and when the turn stops they swing back (the tail past and back: a whip);
//   - walking, the hips turn with the back feet (the hip of the foot ahead goes forward) and the front body with the front feet, a
//     lizard's sway; the neck turns the front body's sway back, so the head keeps its course; the sway runs down the tail.
// Units: degrees, seconds, blocks. Positive yaw turns left (counter-clockwise), as the creature's and the rig's rot_z.
//
// The rig's yaws (data/dragon.rig.toml): chest_front root.pos.y; neck1, neck2, head head.pos.x, .y, .z; hips tail.rot.y (the leg solve's
// hips turn: Out::hips is its prior); tail1 to tail5 tail.rot.z each, and tail3 to tail5 tail.pos.z more.
#pragma once
#include <algorithm>
#include <cmath>

namespace dragon::spine {

struct Params {
    float lead = 0.08f;           // seconds: each of the four front joints turns into a turn by this times the turn rate...
    float lead_max = 8.0f;        // ...up to this many degrees
    float lead_hz = 2.0f;         // the lead and the front sway ease in and out (critically damped) at about this rate
    float hips_hz = 1.3f;         // the hips' spring on the chest's yaw
    float hips_damp = 0.8f;       // its damping ratio: 1 does not swing past; it is also the hips' lag on a turn (damp x rate / (pi x hz))
    float tail_hz = 1.1f;         // each tail joint's spring on the piece before it
    float tail_damp = 0.45f;      // under 1: the tail swings past and back when a turn stops
    float sway = 6.0f;            // degrees the hips turn per block one back foot stands ahead of the other (walking)
    float front_sway = 3.0f;      // degrees the front body turns per block one front foot stands ahead of the other
    float neck_hold = 0.8f;       // the part of the front body's sway the neck turns back
    float bend_max = 22.0f;       // degrees: the most a hips or tail joint bends
};

struct Out {
    float chest_front = 0, neck1 = 0, neck2 = 0, head = 0;   // each joint's yaw relative to the piece before it
    float hips = 0;                                          // the hips' yaw relative to the chest
    float tail_a = 0, tail_b = 0;                            // the rig's tail: tail.rot.z (every joint), tail.pos.z (joints 3 to 5 more)
};

struct Model {
    Params p;
    // relative yaws (degrees) and world turn rates (degrees a second) of the hips and the five tail joints
    float r[6] = {}, u[6] = {};
    float lead = 0, lead_v = 0;         // the front's lead a joint, eased, and its rate
    float fsway = 0, fsway_v = 0;       // the front body's sway, eased
    float last_wz = 0;
    bool started = false;

    void reset() { *this = Model{p}; }

    // One frame of dt seconds. wz: the chest's (the creature's) turn rate, degrees a second. stagger_front / stagger_back: how far the
    // left foot stands ahead of the right one, front and back, relative to their rest points (blocks, along the body).
    Out update(float dt, float wz, float stagger_front, float stagger_back) {
        if (!started) {
            started = true;
            last_wz = wz;
            for (float& v : u) v = wz;
        }
        const float tlead = clampf(p.lead * wz, p.lead_max), tsway = -p.front_sway * stagger_front;
        const float thips = clampf(-p.sway * stagger_back, p.bend_max);
        const int sub = std::max(1, int(std::ceil(dt * 240.0f)));   // springs in steps of 1/240 s at most
        const float h = dt / float(sub);
        const float kl = sq(6.2831853f * p.lead_hz), cl = 2.0f * std::sqrt(kl);
        const float kh = sq(6.2831853f * p.hips_hz), ch = 2.0f * p.hips_damp * std::sqrt(kh);
        const float kt = sq(6.2831853f * p.tail_hz), ct = 2.0f * p.tail_damp * std::sqrt(kt);
        for (int s = 0; s < sub; ++s) {
            const float w = last_wz + (wz - last_wz) * float(s + 1) / float(sub);   // the chest's rate through the frame
            lead_v += h * (kl * (tlead - lead) - cl * lead_v);
            lead += h * lead_v;
            fsway_v += h * (kl * (tsway - fsway) - cl * fsway_v);
            fsway += h * fsway_v;
            // u: the joint's world turn rate; r: its yaw relative to the piece before it, which turns at `parent`
            float parent = w;
            for (int j = 0; j < 6; ++j) {
                const float k = j == 0 ? kh : kt, c = j == 0 ? ch : ct, target = j == 0 ? thips : 0.0f;
                u[j] += h * (k * (target - r[j]) - c * u[j]);
                r[j] += h * (u[j] - parent);
                if (std::fabs(r[j]) > p.bend_max) {   // a joint at its limit turns with the piece before it
                    r[j] = clampf(r[j], p.bend_max);
                    u[j] = parent;
                }
                parent = u[j];
            }
        }
        last_wz = wz;
        Out o;
        o.chest_front = lead + fsway;
        o.neck1 = lead - 0.5f * p.neck_hold * fsway;
        o.neck2 = lead - 0.5f * p.neck_hold * fsway;
        o.head = lead;
        o.hips = r[0];
        o.tail_a = 0.5f * (r[1] + r[2]);
        o.tail_b = (r[3] + r[4] + r[5]) / 3.0f - o.tail_a;
        return o;
    }

    static float sq(float v) { return v * v; }
    static float clampf(float v, float lim) { return v > lim ? lim : (v < -lim ? -lim : v); }
};

}  // namespace dragon::spine
