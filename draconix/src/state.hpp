// draconix: what the server side tells the clients about a dragon on `draconix:state`, and what a client
// plays for it. The game's own creature updates carry the position, the yaw and the hp; this carries the rest: the brain's state,
// the clip and its time, the walk clip's pick (move.hpp), the look target and the leap's landing spot. Sent on every change and four
// times a second. No game access.
#pragma once
#include <cstdint>
#include <cstring>

#include "brain.hpp"
#include "move.hpp"

namespace dragon::state {

constexpr const char* kChannel = "draconix:state";
constexpr float kResendS = 0.25f;   // 4 Hz

enum Flags : uint8_t { kFlameOn = 1, kMarked = 2, kInvulnerable = 4 };

// 64 bytes, little endian, no padding.
struct StateMsg {
    int64_t id;          // the dragon's game id
    int64_t target;      // the creature it looks at, 0 for none
    int64_t land[3];     // the leap's landing spot, world units (with kMarked, and through the fall)
    float clip_ms;       // the clip's time when this was sent
    uint32_t seq;        // goes up each time the server side starts a clip
    uint8_t state;       // brain::State
    uint8_t sub;         // brain::Sub
    uint8_t clip;        // brain::Clip
    uint8_t gait;        // move::Gait, for Clip::Move
    int8_t variant;      // the walk clip's turn, for Clip::Move
    uint8_t color;       // dragon::Variant
    uint8_t flags;       // Flags
    uint8_t attack;      // brain::Attack
    float rate;          // the clip's rate
    uint32_t bites;      // the bites that have landed on a player so far (a client plays the chomp on each new one)
};
static_assert(sizeof(StateMsg) == 64, "StateMsg layout");

inline bool valid(const StateMsg& s) { return s.state <= 4 && s.sub <= 3 && s.clip < brain::kClipKinds && s.gait <= 3 && s.attack <= 3; }

// Whether a change from `a` to `b` is told at once (the clip's time alone is not a change).
inline bool changed(const StateMsg& a, const StateMsg& b) {
    return a.seq != b.seq || a.target != b.target || a.state != b.state || a.sub != b.sub || a.clip != b.clip || a.gait != b.gait ||
           a.variant != b.variant || a.flags != b.flags || a.rate != b.rate || a.bites != b.bites;
}

inline move::Pick pick_of(const StateMsg& s) { return {move::Gait(s.gait), s.variant}; }

struct Start {
    bool play = false;
    const char* clip = "";
    float start_ms = 0.0f;
    float fade_ms = 0.0f;
    bool loop = false;
};

constexpr float kAttackFadeMs = 150.0f;   // into and out of an attack clip
constexpr float kSleepFadeMs = 300.0f;
constexpr float kFlyFadeMs = 350.0f;     // into and out of the pet's flight
constexpr float kTakeoffFadeMs = 180.0f; // into `climb`: the ridden take-off has no windup

inline bool flight_clip_name(const char* n) {
    return std::strcmp(n, "fly") == 0 || std::strcmp(n, "hover") == 0 || std::strcmp(n, "climb") == 0 || std::strcmp(n, "glide") == 0;
}

// What a client starts for the state `s` while its body plays `cur_clip` at `cur_ms`; `seen_seq` is the last seq it acted on
// (pass a value no message has, such as 0xFFFFFFFF, for a dragon it has not played anything for). A clip the server side started
// is started once, at the time the server side has reached; the walk clips follow the pick (move::switch_clip).
inline Start playback(const StateMsg& s, uint32_t& seen_seq, const char* cur_clip, float cur_ms, bool pet = false) {
    Start out;
    const brain::Clip c = brain::Clip(s.clip);
    const bool fresh = s.seq != seen_seq;
    seen_seq = s.seq;
    if (c != brain::Clip::Move) {
        const char* want = brain::clip_name(c);
        if (!fresh && std::strcmp(want, cur_clip) == 0) return out;
        out.play = true;
        out.clip = want;
        out.start_ms = s.clip_ms;
        const bool flight = c == brain::Clip::Fly || c == brain::Clip::Hover || c == brain::Clip::Climb || c == brain::Clip::Glide;
        out.loop = c == brain::Clip::Sleep || flight;
        out.fade_ms = c == brain::Clip::Climb ? kTakeoffFadeMs
                      : flight ? kFlyFadeMs
                      : c == brain::Clip::LeapLand ? 0.0f   // the dragon was out of sight: no blend from the take-off
                      : c == brain::Clip::Sleep || c == brain::Clip::SleepUp || c == brain::Clip::SleepDown ? kSleepFadeMs : kAttackFadeMs;
        if (std::strcmp(cur_clip, "sleep_down") == 0 && c == brain::Clip::Sleep) out.fade_ms = 0.0f;   // sleep_down ends in sleep's pose
        return out;
    }
    const move::Pick pick = pick_of(s);
    const char* want = move::clip_of(pick, pet);
    if (std::strcmp(want, cur_clip) == 0) return out;
    const bool cur_moves = move::gait_of_clip(cur_clip) != move::Gait::Stand || std::strcmp(cur_clip, "idle") == 0;
    out.loop = true;
    if (!cur_moves) {   // out of a clip the brain played
        out.play = true;
        out.clip = want;
        out.fade_ms = flight_clip_name(cur_clip) ? kFlyFadeMs
                      : std::strncmp(cur_clip, "sleep", 5) == 0 ? kSleepFadeMs : kAttackFadeMs;
        return out;
    }
    const move::Play pl = move::switch_clip(pick, cur_clip, cur_ms, pet);
    out.play = pl.play;
    out.clip = pl.clip;
    out.start_ms = pl.start_ms;
    out.fade_ms = pl.fade_ms;
    return out;
}

}  // namespace dragon::state
