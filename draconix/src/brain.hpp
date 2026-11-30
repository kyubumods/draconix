// draconix: the dragon's brain, server side. One step takes where the dragon and the players are and
// gives the order for the steering (move.hpp), the clip the body plays, the target, and the moments of the attacks (the bite's snap,
// a tick of the flame, the leap's landing mark and slam). No game access: the caller reads the players and the threat map, moves
// the creature and makes the hits.
//
// Sleeping -> Waking (the wake-up clip, its roar in it) -> Engaged -> Returning -> LyingDown -> Sleeping. Engaged charges (gallops
// at the target and bites), keeps its distance (backs off or closes in to mid range and breathes fire) or plays one attack to its
// end. In a fight it moves and turns faster than the walk clips were baked (move.hpp's speed_mul and turn_mul), turns on the spot to
// a target at its side or behind it (Order::Kind::Face), and through an attack's wind-up it keeps turning to the target at that
// attack's own rate (Out::face), slowly enough that a strike can still be sidestepped.
#pragma once
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "move.hpp"

namespace dragon::brain {

enum class State : uint8_t { Sleeping = 0, Waking = 1, Engaged = 2, Returning = 3, LyingDown = 4 };
enum class Sub : uint8_t { None = 0, Charging = 1, Keeping = 2, Attacking = 3 };
enum class Attack : uint8_t { None = 0, Bite = 1, Flame = 2, Leap = 3 };
// What the body plays. Move: the idle or a walk clip, by the steering's pick (move.hpp).
enum class Clip : uint8_t { Move = 0, Sleep = 1, SleepUp = 2, SleepDown = 3, Bite = 4, Flame = 5, LeapJump = 6, LeapLand = 7, Fly = 8, Hover = 9, Climb = 10, Glide = 11, Land = 12 };
constexpr int kClipKinds = 13;

inline const char* clip_name(Clip c) {
    static const char* const names[kClipKinds] = {"idle", "sleep", "sleep_up", "sleep_down", "bite", "flame", "leap_jump", "leap_land", "fly", "hover", "climb", "glide", "land"};
    return names[int(c) < kClipKinds ? int(c) : 0];
}
inline const char* state_name(State s) {
    static const char* const names[5] = {"sleeping", "waking", "engaged", "returning", "lying_down"};
    return names[int(s) < 5 ? int(s) : 0];
}

// The brain's numbers. Lengths in blocks, angles in degrees.
struct Params {
    // waking and leaving
    float wake_radius = 24.0f;
    float leash = 100.0f;           // from home: a player further out is no target
    float far_limit = 125.0f;       // from home: past it the dragon gives up at once
    // A den's dragon its room bounds the fight in place of the
    // leash. The room is an ellipse, centre room_cx, room_cy from home, half axes room_ax, room_ay along x and y (main.cpp, den.hpp's
    // room_bounds). Only a player within room_hold of it is a target or wakes it; the dragon's goals and the leap's landing stay within
    // room_keep (its body is about 24 blocks long, so it keeps off the walls), walked to with a turn on the spot rather than galloped on a wide
    // arc; past room_out itself it gives up at once.
    bool room = false;
    float room_cx = 0, room_cy = 0, room_ax = 0, room_ay = 0;
    float room_hold = 1.1f;         // the floor meets the wall at 0.95 of the radius, moved by up to 15% (den.hpp): 1.1 is all the floor
    float room_keep = 0.75f;
    float room_out = 1.35f;         // the dragon itself past this has left the room (up the cave: the walls stop it short of it elsewhere)
    int wake_players = 1;           // the black dragon needs more (Tuning::black_wake_players)
    float wake_hold_s = 1.0f;
    float disengage_s = 3.0f;       // with no target it heads home at a walk, and after this long it has given up
    float decide_s = 0.5f;          // the decision tick
    float dwell_s = 2.5f;           // a choice between charging and keeping distance lasts this long
    float home_reach = 2.5f;        // this near home it lies down
    float stuck_s = 5.0f;           // walking home and blocked this long, it lies down where it is
    float prox_rate = 1.0f;         // threat a second the nearest player gathers
    float prox_cap = 5.0f;
    // the clips' lengths and times, ms (main.cpp reads them from the clips)
    float sleep_up_ms = 5200.0f, sleep_down_ms = 5000.0f, bite_ms = 1700.0f, flame_ms = 6200.0f, leap_jump_ms = 2660.0f, leap_land_ms = 2010.0f;
    float attack_speed = 1.0f;      // the attack clips' rate (black: 1.3225)
    float windup_mul = 1.0f;        // attack_speed times this up to the bite's snap and the flame's fire (black: its windup is 25 % hastened)
    float takeoff_mul = 1.0f;       // attack_speed times this in the leap's take-off, leap_jump (black: not hastened)
    float haste = 1.0f;             // walking and turning, times this (black: 1.15)
    Attack only = Attack::None;     // for testing: the dragon uses this attack alone
    // bite: the jaws snap bite_reach ahead of the body's centre
    float bite_hit_ms = 700.0f;     // the clip's snap (its header)
    float bite_reach = 9.0f;        // measured on the rig by main.cpp
    float bite_slack = 3.0f;        // it bites a target within this of the reach
    float bite_angle = 38.0f;       // and this near straight ahead: the neck carries the jaws to the side
    float bite_cd_s = 1.6f;
    float bite_windup_rate = 1.35f; // the clip plays this much faster up to the snap
    float bite_turn = 80.0f;        // degrees a second it turns to the target up to the snap
    // flame: the fire is on between two times of the clip (the mouth opens and closes at these times;
    // the game's clip has no channel for it, the preview's has)
    float flame_on_ms = 1550.0f, flame_off_ms = 4750.0f;
    float flame_tick_s = 0.25f;
    float flame_min = 5.0f, flame_max = 19.0f;   // the target's distance for a start (main.cpp: what the cone reaches from the mouth)
    float flame_angle = 45.0f;      // the neck turns the fire further
    float flame_cd_s = 8.0f;
    float flame_turn = 30.0f;       // degrees a second it turns to the target while the fire is on
    // leap (the times are the clips' markers; the motion is the clips' headers)
    float leap_min = 20.0f, leap_max = 40.0f;
    float leap_cd_s = 16.0f;
    float leap_close_rate = 0.35f;  // a target nearer than leap_min can be leapt at too, but the leap's cooldown runs at this rate for a target at the
                                    // dragon's centre, rising to full at leap_min (the slam up close, coming more slowly)
    float leap_climb_ms = 1700.0f, leap_vanish_ms = 2622.0f, leap_strike_ms = 350.0f, leap_slam_ms = 490.0f;
    float leap_hang_s = 1.2f;       // out of sight between the vanish and the fall
    float leap_mark_s = 0.35f;      // the landing spot is fixed on the target and marked this long before the slam
    float leap_fall_rate = 1.6f;    // the landing clip plays this much faster up to the slam
    float leap_turn = 40.0f;        // degrees a second it turns to the target before the take-off
    // keeping distance
    float keep_min = 10.0f, keep_max = 16.0f;
    float front_angle = 60.0f;      // a target further round than this is turned to on the spot
    float gallop_past = 3.0f;       // charging, it gallops while the target is this far past the bite's reach, and walks nearer
    // the pace of a fight: the walk clips' speed and turn rate times these (move.hpp)
    float fight_walk = 1.7f, fight_walk_turn = 2.2f, fight_gallop = 1.1f, fight_gallop_turn = 1.6f, fight_back = 1.8f;
    float face_rate = 110.0f;       // degrees a second, turning on the spot
    float face_settle = 6.0f;       // a turn on the spot, once started, goes on until the target is this near straight ahead
    float face_start = 15.0f;       // in reach and waiting for the bite: it starts turning to a target this far off its line
    float back_margin = 1.5f;       // a step back, once started, goes this far past the distance that started it
    float close_margin = 2.0f;      // closing in to keep its distance, likewise
    float fire_wait_s = 0.75f;      // keeping its distance with the bite ready, it waits this long at most for the fire, then goes in
    float home_gallop_from = 12.0f; // walking home, it gallops from this far
    // weights
    float w_charge = 1.0f, w_keep = 1.0f, w_leap = 0.5f;
};

struct Player {
    int64_t id = 0;
    float x = 0, y = 0;   // blocks, the steering's frame
    float threat = 0;     // what the dragon's threat map holds for it
    bool pet = false;     // a player's pet (hostile type 5): a target by its threat, or when no player is in reach; it never wakes the dragon
};

struct In {
    float dt = 0.02f;                 // seconds
    float x = 0, y = 0, yaw = 0;      // the dragon, the steering's frame
    bool standing = true;             // it does not move (move.hpp's gait is Stand)
    bool blocked = false;             // the last step of the steering was blocked
    float hp_frac = 1.0f;
    float home_x = 0, home_y = 0;
    const Player* players = nullptr;  // the living players
    int count = 0;
};

struct Out {
    move::Order order;
    Clip clip = Clip::Sleep;
    uint32_t seq = 0;              // goes up each time a clip starts
    float clip_ms = 0;             // the clip's time
    float rate = 1.0f;             // the clip's rate (an attack's: attack_speed)
    State state = State::Sleeping;
    Sub sub = Sub::None;
    Attack attack = Attack::None;
    bool invulnerable = true;
    bool refill = false;           // not fighting (given up, going home, lying down, asleep): its hp goes back to full
    int64_t target = 0;            // the creature it looks at and attacks, 0 for none
    bool flame_on = false;
    // this step's moments
    bool bite_hit = false, flame_tick = false, slam = false, mark = false;
    // the leap
    bool air = false;              // the body is off its place: lift_vox up and back_vox back, voxels
    float lift_vox = 0, back_vox = 0;
    bool place = false;            // put the dragon at place_x, place_y facing place_yaw (the fall starts)
    float place_x = 0, place_y = 0, place_yaw = 0;
    bool marked = false;           // land_x, land_y is the marked landing spot (from the mark to the slam)
    float land_x = 0, land_y = 0;
    // an attack's wind-up: the body turns toward face_x, face_y at face_rate degrees a second (move::face_step)
    bool face = false;
    float face_x = 0, face_y = 0, face_rate = 0;
};

// How high the take-off's clip is lifted `s` seconds after its climb marker, voxels (leap_jump's header: 260 voxels a second,
// reached evenly over 0.23 s, then 560 more each second).
inline float leap_lift(float s) {
    if (s <= 0.0f) return 0.0f;
    if (s < 0.23f) return 0.5f * 260.0f / 0.23f * s * s;
    const float t = s - 0.23f;
    return 0.5f * 260.0f * 0.23f + 260.0f * t + 0.5f * 560.0f * t * t;
}
// The fall (leap_land's header): until the strike the body is 300 x (1 - 0.6674 u - 0.3326 u^2) voxels higher and
// 160 x (1 - u)^1.6 voxels back, u from 0 at the clip's start to 1 at the strike.
inline void land_offsets(float u, float& up, float& back) {
    u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
    up = 300.0f * (1.0f - 0.6674f * u - 0.3326f * u * u);
    back = 160.0f * std::pow(1.0f - u, 1.6f);
}

struct Brain {
    State state = State::Sleeping;
    Sub sub = Sub::None;
    Attack attack = Attack::None;
    Clip clip = Clip::Sleep;
    uint32_t seq = 0;
    float clip_ms = 0;
    int64_t target = 0;
    float near_s = 0;                          // Sleeping: how long enough players have been near
    float no_target_s = 0, decide_left = 0, dwell_left = 0, kept_s = 0, idle_s = 0, stuck_for = 0, blocked_s = 0;
    bool turning = false, backing = false, closing = false, holding = false;   // what the last step's order was: each is held past the edge that started it
    bool aim_short = true;          // charging, it walks to the spot the jaws reach from; well off its line, at the target itself (that goal is outside its turn circle)
    bool charge_gallop = false;     // the charge's gait, held with a margin and a minimum time so a player circling it does not flip walk/gallop
    float charge_gait_hold = 0.0f;
    float since_bite = 1e9f;
    float cd_bite = 0, cd_flame = 0, cd_leap = 0;
    float leap_rate = 1.0f;                    // the rate of the leap's cooldown this tick: fight_step slows it for a close target
    float tick_left = 0;                       // flame
    int leap_phase = 0;                        // 0 take-off, 1 out of sight, 2 the fall
    float hang_s = 0, air_s = 0;
    float land_x = 0, land_y = 0, from_x = 0, from_y = 0;
    bool marked = false, slammed = false, bit = false;
    std::vector<std::pair<int64_t, float>> prox;   // the threat the brain gives for being near
    uint32_t rng = 0x2545F491u;

    float rand01() {
        rng = rng * 1664525u + 1013904223u;
        return float(rng >> 8) / 16777216.0f;
    }

    void play(Clip c) {
        clip = c;
        clip_ms = 0.0f;
        ++seq;
    }
    void enter(State s) {
        state = s;
        sub = Sub::None;
        attack = Attack::None;
        marked = false;
        turning = backing = closing = holding = false;
        if (s == State::Sleeping) play(Clip::Sleep);
        else if (s == State::Waking) play(Clip::SleepUp);
        else if (s == State::LyingDown) play(Clip::SleepDown);
        else if (clip != Clip::Move) play(Clip::Move);
        if (s == State::Engaged) {
            no_target_s = 0.0f;
            decide_left = 0.0f;
            dwell_left = 0.0f;
            kept_s = 0.0f;
            idle_s = 0.0f;
        }
        if (s == State::Returning) {
            stuck_for = 0.0f;
            target = 0;
        }
        if (s == State::Sleeping) {
            near_s = 0.0f;
            target = 0;
            prox.clear();
        }
    }

    static float dist(float ax, float ay, float bx, float by) { return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by)); }

    float& prox_of(int64_t id) {
        for (auto& p : prox)
            if (p.first == id) return p.second;
        prox.push_back({id, 0.0f});
        return prox.back().second;
    }

    // A den's room, in ellipse units: 1 on the room's own ellipse (Params::room).
    static float room_e(const Params& p, float x, float y) {
        const float u = (x - p.room_cx) / p.room_ax, v = (y - p.room_cy) / p.room_ay;
        return std::sqrt(u * u + v * v);
    }
    // Is a player at x, y in the fight: within the den's room, or within the leash of home for a dragon with no den.
    static bool in_fight(const In& in, const Params& p, float x, float y) {
        if (p.room) return room_e(p, x, y) <= p.room_hold;
        return dist(x, y, in.home_x, in.home_y) <= p.leash;
    }
    // Has the dragon itself gone too far: out of its room, or past the far limit of home.
    static bool too_far(const In& in, const Params& p) {
        if (p.room) return room_e(p, in.x, in.y) > p.room_out;
        return dist(in.x, in.y, in.home_x, in.home_y) > p.far_limit;
    }
    // A goal of the dragon's, moved toward the room's centre onto room_keep when it lies past it (a dragon with no den: unchanged).
    // True when it moved the goal.
    static bool keep_in(const Params& p, float& x, float& y) {
        if (!p.room) return false;
        const float e = room_e(p, x, y);
        if (e <= p.room_keep || e <= 0.0f) return false;
        x = p.room_cx + (x - p.room_cx) * p.room_keep / e;
        y = p.room_cy + (y - p.room_cy) * p.room_keep / e;
        return true;
    }

    // The target: the top of the threat among the players in the fight (in_fight), the nearest of them gathering a little
    // threat of its own each step. Null for none.
    // A pet is a candidate like a player, but only a player gathers the proximity threat while
    // one is within the leash: a pet becomes the target by the threat it earns in the dragon's map (the game feeds it with each hit),
    // and alone it is the nearest.
    const Player* pick_target(const In& in, const Params& p) {
        const Player* nearest = nullptr;
        float best_d = 1e9f;
        bool player_near = false;
        for (int i = 0; i < in.count; ++i)
            if (!in.players[i].pet && in_fight(in, p, in.players[i].x, in.players[i].y)) player_near = true;
        for (int i = 0; i < in.count; ++i) {
            const Player& pl = in.players[i];
            if (pl.pet && player_near) continue;
            if (!in_fight(in, p, pl.x, pl.y)) continue;
            const float d = dist(pl.x, pl.y, in.x, in.y);
            if (d < best_d) {
                best_d = d;
                nearest = &pl;
            }
        }
        for (auto& pr : prox) {
            if (nearest && pr.first == nearest->id) pr.second = std::fmin(p.prox_cap, pr.second + p.prox_rate * in.dt);
            else pr.second = std::fmax(0.0f, pr.second - 0.5f * p.prox_rate * in.dt);
        }
        if (nearest) (void)prox_of(nearest->id);
        const Player* top = nullptr;
        float top_score = -1.0f;
        for (int i = 0; i < in.count; ++i) {
            const Player& pl = in.players[i];
            if (!in_fight(in, p, pl.x, pl.y)) continue;
            const float score = std::fmax(0.0f, pl.threat) + prox_of(pl.id);
            if (score > top_score || (score == top_score && &pl == nearest)) {
                top_score = score;
                top = &pl;
            }
        }
        return top;
    }

    // The players within `radius` of the dragon; with `fight`, only those in the fight (in_fight). A den's dragon always counts only
    // those in its room: one up the cave does not wake it.
    int players_within(const In& in, const Params& p, float radius, bool fight) const {
        int n = 0;
        for (int i = 0; i < in.count; ++i)
            if (!in.players[i].pet && dist(in.players[i].x, in.players[i].y, in.x, in.y) <= radius &&
                (!(fight || p.room) || in_fight(in, p, in.players[i].x, in.players[i].y)))
                ++n;
        return n;
    }

    // The leap's landing spot: where the target stands now, kept within the far limit of home (a den's dragon: within room_keep).
    void aim_landing(const In& in, const Params& p, const Player* tg) {
        land_x = tg ? tg->x : in.x;
        land_y = tg ? tg->y : in.y;
        if (p.room) {
            keep_in(p, land_x, land_y);
            return;
        }
        const float dh = dist(land_x, land_y, in.home_x, in.home_y), most = p.far_limit - 5.0f;
        if (dh > most && dh > 0.0f) {
            land_x = in.home_x + (land_x - in.home_x) * most / dh;
            land_y = in.home_y + (land_y - in.home_y) * most / dh;
        }
    }

    // Seconds left to the leap's slam: the rest of the hang, then the landing clip's fall at its rate.
    float to_slam_s(const Params& p) const {
        const float fall = p.leap_slam_ms / 1000.0f / (p.attack_speed * p.leap_fall_rate);
        if (leap_phase == 1) return std::fmax(0.0f, p.leap_hang_s - hang_s) + fall;
        return std::fmax(0.0f, p.leap_slam_ms - clip_ms) / 1000.0f / (p.attack_speed * p.leap_fall_rate);
    }

    bool allowed(Attack a, const Params& p) const { return p.only == Attack::None || p.only == a; }

    // The rate the playing clip runs at: an attack's is attack_speed, and the bite's is faster still up to its snap. The windups of
    // the bite and the flame and the leap's take-off have their own factor on it.
    float rate_now(const Params& p) const {
        if (state != State::Engaged || sub != Sub::Attacking) return 1.0f;
        if (attack == Attack::Leap && leap_phase < 2) return p.attack_speed * p.takeoff_mul;
        if (attack == Attack::Leap && clip_ms < p.leap_slam_ms) return p.attack_speed * p.leap_fall_rate;
        if (attack == Attack::Bite && clip_ms < p.bite_hit_ms) return p.attack_speed * p.windup_mul * p.bite_windup_rate;
        if (attack == Attack::Flame && clip_ms < p.flame_on_ms) return p.attack_speed * p.windup_mul;
        return p.attack_speed;
    }

    // A walk order at the pace of a fight.
    static move::Order fight_goto(const Params& p, move::Gait g, float gx, float gy) {
        move::Order o;
        o.kind = move::Order::Kind::Goto;
        o.gait = g;
        o.gx = gx;
        o.gy = gy;
        o.speed_mul = g == move::Gait::Gallop ? p.fight_gallop : p.fight_walk;
        o.turn_mul = g == move::Gait::Gallop ? p.fight_gallop_turn : p.fight_walk_turn;
        return o;
    }
    static move::Order fight_face(const Params& p, float gx, float gy) {
        move::Order o;
        o.kind = move::Order::Kind::Face;
        o.gx = gx;
        o.gy = gy;
        o.face_rate = p.face_rate;
        return o;
    }
    static move::Order fight_back(const Params& p) {
        move::Order o;
        o.kind = move::Order::Kind::Back;
        o.speed_mul = p.fight_back;
        return o;
    }

    static void face_to(Out& o, const Player* tg, float rate) {
        o.face = true;
        o.face_x = tg->x;
        o.face_y = tg->y;
        o.face_rate = rate;
    }

    void start_attack(Attack a, const In& in) {
        sub = Sub::Attacking;
        attack = a;
        turning = backing = closing = holding = false;
        bit = false;
        slammed = false;
        marked = false;
        tick_left = 0.0f;
        leap_phase = 0;
        hang_s = 0.0f;
        air_s = 0.0f;
        from_x = in.x;
        from_y = in.y;
        play(a == Attack::Bite ? Clip::Bite : a == Attack::Flame ? Clip::Flame : Clip::LeapJump);
    }

    void end_attack(const Params& p) {
        if (attack == Attack::Bite) {
            cd_bite = p.bite_cd_s;
            since_bite = 0.0f;
        } else if (attack == Attack::Flame) {
            cd_flame = p.flame_cd_s;
        } else if (attack == Attack::Leap) {
            cd_leap = p.leap_cd_s;
        }
        attack = Attack::None;
        sub = Sub::None;
        marked = false;
        dwell_left = 0.0f;
        decide_left = 0.0f;
        play(Clip::Move);
    }

    // One attack's step: its moments into `o`. The clip's time has moved on already.
    void attack_step(const In& in, const Params& p, const Player* tg, float before_ms, Out& o) {
        if (attack == Attack::Bite) {
            if (!bit && before_ms < p.bite_hit_ms && clip_ms >= p.bite_hit_ms) {
                bit = true;
                o.bite_hit = true;
            }
            if (!bit && tg) face_to(o, tg, p.bite_turn);
            if (clip_ms >= p.bite_ms) end_attack(p);
        } else if (attack == Attack::Flame) {
            o.flame_on = clip_ms >= p.flame_on_ms && clip_ms < p.flame_off_ms;
            if (o.flame_on) {
                tick_left -= in.dt * p.attack_speed;
                if (tick_left <= 0.0f) {
                    tick_left += p.flame_tick_s;
                    o.flame_tick = true;
                }
            }
            if (tg && clip_ms < p.flame_off_ms) face_to(o, tg, p.flame_turn);
            if (clip_ms >= p.flame_ms) end_attack(p);
        } else if (attack == Attack::Leap) {
            if (leap_phase == 0) {
                air_s = (clip_ms - p.leap_climb_ms) / 1000.0f;
                if (tg && clip_ms < p.leap_climb_ms) face_to(o, tg, p.leap_turn);
                if (clip_ms >= p.leap_vanish_ms) {
                    aim_landing(in, p, tg);
                    leap_phase = 1;
                    hang_s = 0.0f;
                }
            } else if (leap_phase == 1) {
                hang_s += in.dt;
                air_s += in.dt;
                if (!marked && tg) aim_landing(in, p, tg);   // out of sight it follows the target: the spot is fixed only with the mark
                if (!marked && to_slam_s(p) <= p.leap_mark_s) {   // the spot is shown only just before the slam
                    marked = true;
                    o.mark = true;
                }
                if (hang_s >= p.leap_hang_s) {
                    leap_phase = 2;
                    o.place = true;
                    o.place_x = land_x;
                    o.place_y = land_y;
                    const float dx = land_x - from_x, dy = land_y - from_y;
                    o.place_yaw = dx * dx + dy * dy > 0.01f ? yaw_to(dx, dy) : in.yaw;
                    play(Clip::LeapLand);
                }
            } else {
                if (!marked && !slammed && to_slam_s(p) <= p.leap_mark_s) {
                    marked = true;
                    o.mark = true;
                }
                if (!slammed && clip_ms >= p.leap_slam_ms) {
                    slammed = true;
                    o.slam = true;
                    marked = false;
                }
                if (clip_ms >= p.leap_land_ms) end_attack(p);
            }
            if (attack == Attack::Leap) {
                if (leap_phase < 2) {
                    o.lift_vox = leap_lift(air_s);
                    o.air = o.lift_vox > 0.0f;
                } else if (clip_ms < p.leap_strike_ms) {
                    land_offsets(clip_ms / p.leap_strike_ms, o.lift_vox, o.back_vox);
                    o.air = true;
                }
            }
        }
    }

    // Engaged and not attacking: charge or keep distance, and start an attack when one is on.
    void fight_step(const In& in, const Params& p, const Player* tg, Out& o) {
        const float dx = tg->x - in.x, dy = tg->y - in.y;
        const float d = std::sqrt(dx * dx + dy * dy);
        const float a = d > 0.01f ? wrap180(yaw_to(dx, dy) - in.yaw) : 0.0f;
        const bool still_turning = turning && std::fabs(a) > p.face_settle;
        const bool front = std::fabs(a) <= p.front_angle && !still_turning;
        decide_left -= in.dt;
        dwell_left -= in.dt;
        leap_rate = d < p.leap_min ? p.leap_close_rate + (1.0f - p.leap_close_rate) * d / p.leap_min : 1.0f;
        blocked_s = in.blocked ? blocked_s + in.dt : 0.0f;
        if (decide_left <= 0.0f) {
            decide_left = p.decide_s;
            // the leap: at a far target, or when the way is blocked
            if (allowed(Attack::Leap, p) && cd_leap <= 0.0f && d <= p.leap_max &&
                (p.only == Attack::Leap || blocked_s > 1.5f || rand01() < p.w_leap / (p.w_leap + p.w_charge + p.w_keep))) {
                start_attack(Attack::Leap, in);
                return;
            }
            if (dwell_left <= 0.0f || sub == Sub::None) {
                float wc = p.w_charge, wk = p.w_keep;
                if (since_bite < 4.0f) wk *= 3.0f;                            // after a bite it backs off
                if (in.hp_frac < 0.5f) wk *= 1.5f;
                if (players_within(in, p, p.keep_min, false) >= 2) wk *= 2.0f;    // several players close
                if (kept_s > 6.0f) wc *= 3.0f;                                // it has kept its distance for a while
                if (cd_flame > 2.0f && cd_bite <= 0.5f) wc *= 2.0f;
                if (d > p.keep_max + 4.0f) wk = 0.0f;                         // a far target is charged (or leapt at)
                if (p.only == Attack::Bite) wk = 0.0f;
                if (p.only == Attack::Flame) wc = 0.0f;
                if (p.only == Attack::Leap) wc = d > p.leap_max ? 1.0f : 0.0f, wk = d > p.leap_max ? 0.0f : 1.0f;
                sub = rand01() * (wc + wk) < wc ? Sub::Charging : Sub::Keeping;
                dwell_left = p.dwell_s;
                if (sub == Sub::Charging) kept_s = 0.0f;
                idle_s = 0.0f;
            }
        }
        // keeping its distance with the fire still cooling and the bite ready: it goes in, it does not stand and wait for the fire
        if (sub == Sub::Keeping && allowed(Attack::Bite, p) && cd_bite <= 0.0f && cd_flame > p.fire_wait_s && !backing) {
            sub = Sub::Charging;
            dwell_left = p.dwell_s;
            kept_s = 0.0f;
            idle_s = 0.0f;
        }
        if (sub == Sub::Keeping) kept_s += in.dt;
        // the bite, from wherever the jaws reach the target: charging, or keeping its distance with no fire to breathe
        const bool in_reach = d <= p.bite_reach + p.bite_slack && d >= p.bite_reach - p.bite_slack;
        const bool fire_ready = allowed(Attack::Flame, p) && cd_flame <= 0.0f && d >= p.flame_min && d <= p.flame_max && std::fabs(a) <= p.flame_angle;
        // up close the fire comes before the bite whenever it is ready, so the bite fills its cooldown
        if (fire_ready && d <= p.bite_reach + p.bite_slack) {
            start_attack(Attack::Flame, in);
            return;
        }
        if (allowed(Attack::Bite, p) && cd_bite <= 0.0f && in_reach && std::fabs(a) <= p.bite_angle && !(sub == Sub::Keeping && fire_ready)) {
            start_attack(Attack::Bite, in);
            return;
        }
        if (sub == Sub::Charging) {
            const bool hold_reach = d >= p.bite_reach - p.bite_slack && d <= p.bite_reach + p.bite_slack + (holding ? p.back_margin : 0.0f);
            if (!front && d < p.bite_reach + p.bite_slack + p.gallop_past + (turning ? p.close_margin + 1.0f : 0.0f)) {   // beside or behind it: round on the spot
                o.order = fight_face(p, tg->x, tg->y);
            } else if (d < p.bite_reach - p.bite_slack + (backing ? p.back_margin : 0.0f) && front) {   // the target is under its chest: it steps back
                o.order = fight_back(p);
            } else if (hold_reach && front) {   // in reach, off the line or the bite not ready: it turns to it, it does not walk on
                if (still_turning || std::fabs(a) > p.face_start) o.order = fight_face(p, tg->x, tg->y);
            } else {   // to the spot the jaws reach the target from
                if (std::fabs(a) <= p.front_angle - 15.0f) aim_short = true;
                else if (std::fabs(a) > p.front_angle + 15.0f) aim_short = false;
                const float k = d > 0.01f && aim_short ? (d - p.bite_reach) / d : 1.0f;
                // enter the gallop at those thresholds, leave it only well inside them, and not within 0.7 s of the last change
                const float far_d = p.bite_reach + p.bite_slack + p.gallop_past;
                charge_gait_hold -= in.dt;
                if (charge_gait_hold <= 0.0f) {
                    const bool want = charge_gallop ? (d > far_d - 2.0f && std::fabs(a) < 75.0f) : (d > far_d && std::fabs(a) < 50.0f);
                    if (want != charge_gallop) { charge_gallop = want; charge_gait_hold = 0.7f; }
                }
                const bool gallop = charge_gallop;
                o.order = fight_goto(p, gallop ? move::Gait::Gallop : move::Gait::Walk, in.x + dx * k, in.y + dy * k);
            }
            // it stands over the target with the bite not ready: after a while it backs off instead
            idle_s = in.standing ? idle_s + in.dt : 0.0f;
            if (idle_s > 1.5f && p.only != Attack::Bite) {
                sub = Sub::Keeping;
                dwell_left = p.dwell_s;
                idle_s = 0.0f;
            }
        } else {
            if (fire_ready) {
                start_attack(Attack::Flame, in);
                return;
            }
            if (!front) {   // round to it on the spot
                o.order = fight_face(p, tg->x, tg->y);
            } else if (d < p.keep_min + (backing ? p.back_margin : 0.0f)) {
                o.order = fight_back(p);
            } else if (d > p.keep_max - (closing ? p.close_margin : 0.0f)) {
                const float k = (d - 0.5f * (p.keep_min + p.keep_max)) / d;
                o.order = fight_goto(p, move::Gait::Walk, in.x + dx * k, in.y + dy * k);
            } else if (std::fabs(a) > 0.5f * p.flame_angle) {   // at its distance: it keeps its front to the target
                o.order = fight_face(p, tg->x, tg->y);
            }
        }
        holding = sub == Sub::Charging && front && d >= p.bite_reach - p.bite_slack && d <= p.bite_reach + p.bite_slack + (holding ? p.back_margin : 0.0f);
        turning = o.order.kind == move::Order::Kind::Face;
        backing = o.order.kind == move::Order::Kind::Back;
        closing = sub == Sub::Keeping && o.order.kind == move::Order::Kind::Goto;
    }

    Out step(const In& in, const Params& p) {
        Out o;
        cd_bite = std::fmax(0.0f, cd_bite - in.dt);
        cd_flame = std::fmax(0.0f, cd_flame - in.dt);
        cd_leap = std::fmax(0.0f, cd_leap - in.dt * leap_rate);
        leap_rate = 1.0f;   // full outside a fight step; the next fight step sets it again
        since_bite += in.dt;
        const float before_ms = clip_ms;
        clip_ms += in.dt * 1000.0f * rate_now(p);

        if (state == State::Sleeping) {
            near_s = players_within(in, p, p.wake_radius, false) >= p.wake_players ? near_s + in.dt : 0.0f;
            if (near_s >= p.wake_hold_s) enter(State::Waking);
        } else if (state == State::Waking) {
            if (clip_ms >= p.sleep_up_ms) enter(State::Engaged);
        } else if (state == State::LyingDown) {
            if (clip_ms >= p.sleep_down_ms) enter(State::Sleeping);
        } else if (state == State::Returning) {
            const float dh = dist(in.x, in.y, in.home_x, in.home_y);
            if (players_within(in, p, p.wake_radius, true) >= 1) {   // no second wake-up (its hp is full again by now: refill)
                enter(State::Engaged);
            } else if (dh <= p.home_reach) {
                if (in.standing) enter(State::LyingDown);
            } else {
                o.order.kind = move::Order::Kind::Goto;
                o.order.gait = dh > p.home_gallop_from ? move::Gait::Gallop : move::Gait::Walk;
                o.order.gx = in.home_x;
                o.order.gy = in.home_y;
                stuck_for = in.blocked || in.standing ? stuck_for + in.dt : 0.0f;
                if (stuck_for >= p.stuck_s) enter(State::LyingDown);
            }
        }
        if (state == State::Engaged) {
            const Player* tg = pick_target(in, p);
            target = tg ? tg->id : 0;
            no_target_s = tg ? 0.0f : no_target_s + in.dt;
            if (sub == Sub::Attacking) {
                attack_step(in, p, tg, before_ms, o);
            } else if (no_target_s >= p.disengage_s || too_far(in, p)) {
                enter(State::Returning);
            } else if (tg) {
                fight_step(in, p, tg, o);
            } else if (dist(in.x, in.y, in.home_x, in.home_y) > p.home_reach) {   // nobody to fight: it heads home, it does not stand
                o.order.kind = move::Order::Kind::Goto;
                o.order.gait = move::Gait::Walk;
                o.order.gx = in.home_x;
                o.order.gy = in.home_y;
                sub = Sub::None;
            }
        }
        o.clip = clip;
        o.seq = seq;
        o.clip_ms = clip_ms;
        o.state = state;
        o.sub = sub;
        o.attack = attack;
        o.rate = rate_now(p);
        o.invulnerable = state != State::Engaged;
        // A den's dragon never walks out of its room: each goal is kept inside, and a step back toward the wall becomes a turn to
        // the target (or nothing) once it stands at room_keep.
        if (p.room && state == State::Engaged) {
            if (o.order.kind == move::Order::Kind::Goto && (keep_in(p, o.order.gx, o.order.gy) || room_e(p, in.x, in.y) > p.room_keep)) {
                o.order.gait = move::Gait::Walk;   // at the room's edge: no gallop, and a goal off its heading is turned to first
                o.order.speed_mul = p.fight_walk;
                o.order.turn_mul = p.fight_walk_turn;
                o.order.pivot = true;
            }
            if (o.order.kind == move::Order::Kind::Back && room_e(p, in.x, in.y) >= p.room_keep) {
                const float r = in.yaw * 0.017453292519943295f;   // the heading: yaw counter-clockwise from +y (move.hpp)
                const float bx = std::sin(r), by = -std::cos(r);  // a step back
                if (bx * (in.x - p.room_cx) / (p.room_ax * p.room_ax) + by * (in.y - p.room_cy) / (p.room_ay * p.room_ay) > 0.0f) {
                    if (target) {
                        for (int i = 0; i < in.count; ++i)
                            if (in.players[i].id == target) o.order = fight_face(p, in.players[i].x, in.players[i].y);
                    } else {
                        o.order = move::Order{};
                    }
                }
            }
        }
        // after the room's orders, so every walk and turn of this step is hastened once
        o.order.speed_mul *= p.haste;
        o.order.turn_mul *= p.haste;
        o.order.face_rate *= p.haste;
        o.face_rate *= p.haste;
        // its hp goes back to full as soon as it gives up the fight (else a dragon walking home hurt could be woken again and worn down
        // bit by bit), and stays full until it is fighting again
        o.refill = state != State::Engaged;
        o.target = state == State::Engaged ? target : 0;
        o.marked = marked;
        o.land_x = land_x;
        o.land_y = land_y;
        return o;
    }
};

}  // namespace dragon::brain
