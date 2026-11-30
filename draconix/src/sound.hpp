// draconix: the dragon's sounds. The cues are times of the clips, so the client side plays them as the clip's time passes them and
// the baked clips need no markers of their own. The files are the mod's assets/sounds/ (Kyubu serves them from data2.db by file
// name), but for the landing's boom, which is the game's own smash1.wav played lower.
//
// A sound has no place of its own: the volume falls with the dragon's distance from the local player (sound_play applies the
// game's sound option).
#pragma once
#include <cmath>
#include <cstring>

namespace dragon::sound {

struct Cue {
    const char* clip;
    float ms;            // the clip's time
    const char* file;
    float volume;        // 1: the file as it is, at the game's sound option
    float pitch;
};

inline constexpr Cue kCues[] = {
    {"sleep_up", 1840.0f, "db_wwhoosh.wav", 1.0f, 1.0f},   // the head whips up
    {"sleep_up", 2330.0f, "db_roar.wav", 1.0f, 1.0f},      // the wake-up roar
    {"bite", 507.0f, "db_lunge.wav", 1.0f, 1.0f},
    {"flame", 550.0f, "db_inhale.wav", 1.0f, 1.0f},
    {"flame", 1550.0f, "db_flame.wav", 1.0f, 1.0f},        // the fire is on from 1550 to 4750
    {"leap_jump", 105.0f, "db_unfold.wav", 1.0f, 1.0f},
    {"leap_jump", 850.0f, "db_raise.wav", 1.0f, 1.0f},
    {"leap_jump", 1330.0f, "db_flap1.wav", 1.0f, 1.0f},
    {"leap_jump", 1368.0f, "db_jump.wav", 1.0f, 1.0f},
    {"leap_jump", 1534.0f, "db_climb.wav", 1.0f, 1.0f},
    {"leap_jump", 2020.0f, "db_flap2.wav", 1.0f, 1.0f},
    {"fly", 1190.0f, "db_climb.wav", 1.0f, 1.0f},     // the pet's flight: its wing beats
    {"fly", 2590.0f, "db_climb.wav", 1.0f, 1.0f},
    {"hover", 1480.0f, "db_climb.wav", 1.0f, 1.0f},
    {"hover", 3080.0f, "db_climb.wav", 1.0f, 1.0f},
    {"climb", 755.0f, "db_climb.wav", 1.0f, 1.0f},    // the ridden dragon's climb: the hover's flap on each downstroke; none at the launch
    {"climb", 1855.0f, "db_climb.wav", 1.0f, 1.0f},
    {"leap_land", 0.0f, "db_lwhoosh.wav", 1.0f, 1.0f},     // the dive, ending on the strike (350 ms)
    {"leap_land", 333.0f, "smash1.wav", 1.6f, 0.8f},       // the game's own impact, lower and louder
};
constexpr const char* kHurt = "db_hurt.wav";
// The jaws shut on a player: played when a bite lands (the server side counts the landed bites, state.hpp), not on the clip's time,
// so a bite that is dodged, rolled through or finds no one in reach makes no chomp.
constexpr const char* kBiteLanded = "db_chomp.wav";
constexpr float kRange = 90.0f;        // blocks: silent from here on
constexpr float kHurtShare = 0.03f;    // a hit that takes this share of its full hp makes it groan
constexpr float kHurtEveryS = 2.0f;    // at most this often

// The share of a sound's volume heard `d` blocks away: 1 at the listener, falling in a straight line to 0 at kRange.
inline float fade(float d) {
    const float f = 1.0f - d / kRange;
    return f < 0.0f ? 0.0f : f;
}

// Calls fn(cue) for every cue of `clip` in the time (prev_ms, now_ms]. For a clip that has just started pass a prev_ms below its
// start (-1 for a clip started at 0), so a cue at the start is heard.
template <class Fn>
void passed(const char* clip, float prev_ms, float now_ms, Fn fn) {
    for (const Cue& c : kCues)
        if (c.ms > prev_ms && c.ms <= now_ms && std::strcmp(c.clip, clip) == 0) fn(c);
}

}  // namespace dragon::sound
