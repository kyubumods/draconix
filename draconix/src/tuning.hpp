// draconix: the dragon's numbers and the wire format of the spawn request. No game access: plain structs, so the pieces that use
// them can be tested alone.
#pragma once
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

namespace dragon {

constexpr uint32_t kEntityTypeDragon = 101;   // cube::EntityType::DRAGON (mapping/types/creatures.toml)
constexpr float kRedHpMultiplier = 15.0f;      // the hp the game gives its level, times this
constexpr float kBlackHpMultiplier = 60.0f;    // 4 times the red's
constexpr float kBlackDamageMultiplier = 1.3f;
constexpr float kBlackHaste = 1.15f;           // the black dragon walks, turns and attacks this much faster
constexpr float kBlackAttackSpeed = 1.15f * kBlackHaste;   // its attack clips' rate: 15 % more, hastened
constexpr float kBlackWindupHaste = 1.25f;     // the bite's and the flame's windup, in place of kBlackHaste
// the take-off (leap_jump) is not hastened: it keeps the attack clips' 15 % alone
constexpr uint32_t kRollDodgeMs = 200;         // only the roll's first 0.2 s passes through a bite or a slam
constexpr uint32_t kBlackRollDodgeMs = 130;    // the black dragon's: 35 % less
constexpr float kBossScale = 0.126f;           // blocks a voxel of the boss's body: 24 blocks from nose to tail
constexpr float kPetScale = 0.0158f;           // the pet's, about 3 blocks long (a size tier's scale multiplies it, growth.hpp)
constexpr float kFadeMs = 300.0f;              // cross-fade between the sleep and idle clips

enum class Variant : uint8_t { Red = 0, Black = 1 };

// The name the health bar shows; the black one's is also written into the creature's own name, which the game's name plate shows
// above the race's ("Dragon").
inline const char* display_name(uint8_t variant) { return variant == uint8_t(Variant::Black) ? "Black Dragon" : "Dragon"; }

struct Tuning {
    float scale = kBossScale;        // blocks a voxel: 24 blocks from nose to tail
    float pet_scale = kPetScale;     // the pet dragon's
    int ride_level = 50;             // the level from which the pet can be ridden
    float ride_drop = 20.0f;         // voxels the rider sits lower than the game's seat (a mount's box height x 0.75); `dragon seat <voxels>` sets it
    float egg_chance = 0.20f;       // the share of dragon kills that drop an egg; `dragon egg <chance>` sets it
    int eggs_out_max = 1;            // the unbroken eggs one player may have in the world
    int egg_hits = 5;                // the hits that break a placed egg
    float egg_wobble_hz0 = 2.5f;     // the wobble's rate at the first hit ...
    float egg_wobble_k = 0.35f;      // ... and how much faster each further hit makes it
    float egg_wobble_deg = 12.0f;    // its angle at the start; it fades linearly to 0 over egg_wobble_s
    float egg_wobble_s = 0.8f;
    float wake_radius = 24.0f;       // blocks
    float leash = 400.0f;            // blocks from home (far_limit follows as leash + 25)
    int black_wake_players = 3;
    float spawn_distance = 30.0f;    // blocks in front of the player
    float damage = 1.0f;             // multiplies every attack's damage (attacks.hpp)
    float walk_speed = 1.0f;         // used by the procedural gait alone: the game takes each gait's
    float turn_rate = 40.0f;         // speed and turn rate from its baked clips (move.hpp)
};

// How much bigger than the boss a body of `scale` blocks a voxel is. Every length and speed of the boss's, in blocks, times this is
// the same length or speed on a body of that scale (one code path moves, poses and hits at both sizes).
inline float body_ratio(float scale) { return scale / kBossScale; }

// The client side's request to the server side: where to put the dragon. 32 bytes, little endian, no padding.
struct SpawnRequest {
    uint8_t variant;
    uint8_t wake_players;   // the players a black dragon needs to wake; 0: Tuning::black_wake_players (`wake <n>` lowers it)
    uint8_t reserved[2];
    int32_t level;
    int64_t pos[3];     // world units, 65,536 to a block
    float yaw;          // degrees counter-clockwise from north
};
static_assert(sizeof(SpawnRequest) == 40, "SpawnRequest layout");

// The server side's reply: the spawned creature's game id, and the hp it is at full (a client's copy of the dragon can be made again
// in the middle of a fight, and it must not take the hp it first sees for the full one: the health bar would read full).
struct SpawnReply {
    int64_t id;
    uint8_t variant;
    uint8_t ok;
    uint8_t reserved[2];
    float full_hp;
};
static_assert(sizeof(SpawnReply) == 16, "SpawnReply layout");

// The client side's order to the server side, from `dragon walk|gallop dx dy`, `dragon back [blocks]` and `dragon stop` (for testing:
// an order turns the brain off and every dragon obeys), `dragon brain on|off` (reserved[0]: 1 on) and `dragon only bite|flame|leap|all`
// (reserved[0]: the brain::Attack, 0 for all), `dragon hurt [percent]` (back: the share of its full hp every awake dragon loses to a
// hit of the first player's), `dragon egg [chance]` (back: the egg chance, 0 to 1). 24 bytes.
struct WalkRequest {
    enum What : uint8_t { Walk = 0, Stop = 1, Back = 2, Gallop = 3, Brain = 4, Only = 5, Hurt = 6, EggChance = 7 };
    double goal[2];     // Walk, Gallop: absolute blocks
    uint8_t what;
    uint8_t reserved[3];
    float back;         // Back: blocks to back off
};
static_assert(sizeof(WalkRequest) == 24, "WalkRequest layout");

// A `dragon spawn [red|black] [level]` line: false (and `why`) when it is not one. Level 0 means "the player's".
// `spawn [red|black] [level] [wake <n>]`: wake is the black dragon's count of players to wake it (1 to 255; 0 when not given).
inline bool parse_spawn(const std::string& args, Variant& v, int& level, std::string& why, int* wake = nullptr) {
    v = Variant::Red;
    level = 0;
    if (wake) *wake = 0;
    size_t i = 0;
    auto word = [&]() {
        while (i < args.size() && args[i] == ' ') ++i;
        const size_t b = i;
        while (i < args.size() && args[i] != ' ') ++i;
        return args.substr(b, i - b);
    };
    if (word() != "spawn") { why = "usage: dragon spawn [red|black] [level] [wake <n>] | walk|gallop <dx> <dy> | back [blocks] | stop | brain on|off | only bite|flame|leap|all | hurt [percent] | tp <dx> <dy>"; return false; }
    for (std::string w = word(); !w.empty(); w = word()) {
        if (w == "red") v = Variant::Red;
        else if (w == "black") v = Variant::Black;
        else if (w.find_first_not_of("0123456789") == std::string::npos && w.size() <= 5) level = std::atoi(w.c_str());
        else if (w == "wake") {
            const std::string n = word();
            if (n.empty() || n.find_first_not_of("0123456789") != std::string::npos || n.size() > 3 || std::atoi(n.c_str()) < 1 ||
                std::atoi(n.c_str()) > 255) { why = "wake takes a count of players, 1 to 255"; return false; }
            if (wake) *wake = std::atoi(n.c_str());
        }
        else { why = "unknown word '" + w + "': usage: dragon spawn [red|black] [level] [wake <n>]"; return false; }
    }
    if (level > 32767) { why = "level above 32767"; return false; }
    return true;
}

// Where the dragon goes: `distance` blocks ahead of a player at `pos` facing `yaw` (a creature faces (-sin yaw, cos yaw)).
inline void spawn_point(const int64_t pos[3], float yaw, float distance, int64_t out[3]) {
    const double r = double(yaw) * 3.14159265358979323846 / 180.0;
    out[0] = pos[0] + int64_t(-std::sin(r) * distance * 65536.0);
    out[1] = pos[1] + int64_t(std::cos(r) * distance * 65536.0);
    out[2] = pos[2];
}

}  // namespace dragon
